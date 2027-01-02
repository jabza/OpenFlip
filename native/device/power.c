/* When the phone sleeps, what wakes it, and how it is turned off. Nothing
 * else in the system may write to /sys/power.
 *
 * Going to sleep:
 *   1. Nothing keeps the phone awake. Read /sys/power/wakeup_count.
 *   2. Wait GRACE_MS. Whoever was just woken up can take an inhibitor.
 *   3. Still nothing. Write the number back. The kernel refuses it if any
 *      wake event came in since step 1, and we start over.
 *   4. Write "mem". The kernel still gives up if an event comes in now.
 * A call that arrives at any point is therefore seen by step 2, 3 or 4. */
#define _GNU_SOURCE
#include "internal.h"
#include "client.h"
#include "../boot/early.h"
#include "../handset.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <systemd/sd-daemon.h>
#include <time.h>
#include <unistd.h>

enum {
    GRACE_MS = 3000,            /* ModemManager to openflip-phone to us, with room to spare */
    PACKET_MS = 1000,           /* a program that got a packet from Wi-Fi has nobody else to tell */
    BUSY_MS = 1000, WAIT_MAX_MS = 60000,
    BOOT_S = 120,               /* the shell may still be starting */
    HOLDS = 64, WAKES = 16
};

static struct hold { int fd; char why[40]; sd_event_source *source; } holds[HOLDS];
static unsigned hold_count;
static struct wake { char who[64]; int64_t when; } wakes[WAKES];
static unsigned wake_count;
static sd_event_source *sleep_timer, *wake_timer, *look_timer;
static char count[24];          /* of step 1, empty while the sources were busy */
static unsigned failures, grace = GRACE_MS;
static bool waiting, can_sleep, wake_works, going_down;

static uint64_t clock_ms(clockid_t id)
{
    struct timespec t;
    clock_gettime(id, &t);
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* ---- inhibitors ---- */

static int released(sd_event_source *source, int fd, uint32_t events, void *data)
{
    (void)source; (void)events;
    for (unsigned i = 0; i < hold_count; ++i) {
        if (holds[i].fd != fd) continue;
        sd_event_source_disable_unref(holds[i].source);
        close(fd);
        holds[i] = holds[--hold_count];
        break;
    }
    power_check(data);
    return 0;
}

/* Takes over the reading end of a pipe. It reports a hangup when the last
 * copy of the other end closes, also when its owner crashes. */
static int adopt(struct device *d, int fd, const char *why)
{
    if (hold_count == HOLDS) return -EMFILE;
    struct hold *h = holds + hold_count;
    *h = (struct hold){.fd = fd};
    for (unsigned i = 0; why[i] && i < sizeof h->why - 1; ++i)
        h->why[i] = isalnum((unsigned char)why[i]) || strchr("-_ ", why[i]) ? why[i] : '_';
    int rc = sd_event_add_io(d->event, &h->source, fd, EPOLLHUP, released, d);
    if (rc >= 0) ++hold_count;
    return rc;
}

bool power_held(void) { return hold_count > 0; }

int power_inhibit(struct device *d, const char *why)
{
    int ends[2];
    if (pipe2(ends, O_CLOEXEC | O_NONBLOCK)) return -errno;
    int rc = adopt(d, ends[0], *why ? why : "unnamed");
    if (rc < 0) {
        close(ends[0]);
        close(ends[1]);
        return rc;
    }
    /* systemd keeps a copy, so a restart of this service in the middle of a
     * call does not let the phone fall asleep. It drops it on hangup. */
    char state[80];
    snprintf(state, sizeof state, "FDSTORE=1\nFDNAME=%s", holds[hold_count - 1].why);
    sd_pid_notify_with_fds(0, 0, state, &ends[0], 1);
    power_check(d);
    return ends[1];
}

/* ---- wake times ----
 * The kernel's alarm clock timers carry a wake time over to the RTC at each
 * sleep, relative to the RTC's own idea of the time. So it doesn't matter
 * that this RTC cannot be set. */

static int wake_due(sd_event_source *source, uint64_t now, void *data);

static int wake_arm(struct device *d)
{
    int64_t first = 0, now = (int64_t)time(NULL);
    for (unsigned i = 0; i < wake_count;) {
        if (wakes[i].when <= now) {     /* passed, or set in the past */
            wakes[i] = wakes[--wake_count];
            continue;
        }
        if (!first || wakes[i].when < first) first = wakes[i].when;
        ++i;
    }
    if (!first) {
        timer_stop(wake_timer);
        return 0;
    }
    uint64_t at = (uint64_t)first * 1000000;
    int rc = 0;
    if (!wake_timer) {
        rc = sd_event_add_time(d->event, &wake_timer, CLOCK_REALTIME_ALARM, at, 1, wake_due, d);
        wake_works = rc >= 0;
        if (rc < 0) {   /* no such clock or no right to it: awake it still works */
            note("wake time: %s", strerror(-rc));
            rc = sd_event_add_time(d->event, &wake_timer, CLOCK_REALTIME, at, 1, wake_due, d);
        }
    } else
        rc = sd_event_source_set_time(wake_timer, at);
    if (rc >= 0) rc = sd_event_source_set_enabled(wake_timer, SD_EVENT_ONESHOT);
    return rc;
}

static int wake_due(sd_event_source *source, uint64_t now, void *data)
{
    (void)source; (void)now;
    note("wake time reached");
    wake_arm(data);
    power_check(data);
    return 0;
}

int power_wake_at(struct device *d, int64_t when)
{
    /* One time for each connection. It stays when the connection goes, or a
     * crashed shell would cost its owner the morning alarm. */
    sd_bus_message *m = sd_bus_get_current_message(d->bus);
    const char *who = m ? sd_bus_message_get_sender(m) : NULL;
    if (!who) who = "openflip-device";
    if (when < 0 || when > INT64_MAX / 1000000 || strlen(who) >= sizeof wakes->who) return -EINVAL;
    unsigned i = 0;
    while (i < wake_count && strcmp(wakes[i].who, who)) ++i;
    if (i == WAKES)     /* leftovers of dead connections: give up the last to come */
        for (unsigned j = i = 0; j < WAKES; ++j)
            if (wakes[j].when > wakes[i].when) i = j;
    if (i == wake_count) ++wake_count;
    strcpy(wakes[i].who, who);
    wakes[i].when = when;       /* 0 is in the past and goes at once */
    int rc = wake_arm(d);
    power_check(d);
    return rc < 0 ? rc : 0;
}

/* ---- sleep ---- */

static int any_alarm(struct device *d, const char *path, const char *name, void *data)
{
    (void)name; (void)data;
    char file[600], text[32];
    /* The file exists only on a clock that can wake the phone. */
    snprintf(file, sizeof file, "%s/wakealarm", path);
    return attr_read(d, file, text, sizeof text) >= 0;
}

static int configured(struct device *d, const char *path, const char *name, void *data)
{
    (void)name; (void)data;
    char file[600], text[32];
    /* The state stays as it was when the phone's own side is taken off a cable. */
    snprintf(file, sizeof file, "%s/function", path);
    if (!attr_read(d, file, text, sizeof text) && !*text) return 0;
    snprintf(file, sizeof file, "%s/state", path);
    return !attr_read(d, file, text, sizeof text) && !strcmp(text, "configured");
}

/* NULL when the phone may sleep. */
static const char *why_awake(struct device *d)
{
    static char text[64];
    if (!can_sleep) return "no suspend";
    if (going_down) return "turning off";
    if (hold_count) {
        snprintf(text, sizeof text, "held: %s", holds[0].why);
        return text;
    }
    if (!lights_dark(d)) return "screen";
    if (state_get(d, "call_audio") == 1) return "call";
    if (lights_busy()) return "torch or vibrator";
    if (state_get(d, "battery_empty") == 1) return "battery empty";
    if (state_get(d, "cable") != 0 && class_each(d, "class/udc", configured, NULL)) return "USB data";
    if (wake_count && !(wake_works && class_each(d, "class/rtc", any_alarm, NULL))) return "wake time";
    if (clock_ms(CLOCK_BOOTTIME) * hurry < BOOT_S * 1000) return "starting";
    return NULL;
}

/* wakeup_count blocks while a driver is handling an event: 0.2 s after each
 * message from the modem, others as long as they like. The signal ends the
 * read, and then we ask later. */
static void interrupt(int signal) { (void)signal; }

static void read_count(struct device *d)
{
    struct itimerval limit = {{0, 50000}, {0, 50000}}, off = {0};
    setitimer(ITIMER_REAL, &limit, NULL);
    if (attr_read(d, "power/wakeup_count", count, sizeof count) < 0) *count = 0;
    setitimer(ITIMER_REAL, &off, NULL);
}

static int fall_asleep(sd_event_source *source, uint64_t now, void *data);

static void wait_grace(struct device *d)
{
    bool busy = !*count;
    read_count(d);
    if (busy && *count) failures = 0;   /* the source came to rest */
    /* One that never does must not make this a busy loop. */
    unsigned ms = (*count ? grace : BUSY_MS) << (failures < 3 ? 0 : failures < 9 ? failures - 2 : 6);
    waiting = timer_arm(d, &sleep_timer, ms < WAIT_MAX_MS ? ms : WAIT_MAX_MS, fall_asleep) >= 0;
    /* Requests that are already in the socket are heard first. */
    if (waiting) sd_event_source_set_priority(sleep_timer, SD_EVENT_PRIORITY_NORMAL + 20);
}

void power_check(struct device *d)
{
    lights_screen(d);
    const char *why = why_awake(d);
    state_string(d, "awake_for", why ? why : "");
    /* The modem reports each satellite reading, which would wake the phone. */
    location_pause(d, !why);
    if (why) {
        timer_stop(sleep_timer);
        waiting = false;
        failures = 0;
        grace = GRACE_MS;
    } else if (!waiting) wait_grace(d);
}

struct culprit { uint64_t since, last; char name[64]; };

static int newest(struct device *d, const char *path, const char *name, void *data)
{
    (void)name;
    struct culprit *c = data;
    char file[600], text[32];
    snprintf(file, sizeof file, "%s/last_change_ms", path);
    if (attr_read(d, file, text, sizeof text) < 0) return 0;
    uint64_t last = strtoull(text, NULL, 10);
    if (last < c->since || last < c->last) return 0;
    c->last = last;
    snprintf(file, sizeof file, "%s/name", path);
    attr_read(d, file, c->name, sizeof c->name);
    return 0;
}

/* The interrupt that ended the sleep, else the wakeup source that stirred last. */
static void wake_source(struct device *d, uint64_t since, char *out, size_t size)
{
    char path[64], text[64];
    int irq = attr_int(d, "power/pm_wakeup_irq", DEVICE_UNKNOWN);
    if (irq >= 0) {
        snprintf(path, sizeof path, "kernel/irq/%d/actions", irq);
        attr_read(d, path, text, sizeof text);
        snprintf(out, size, "irq %d %s", irq, *text ? text : "?");
        return;
    }
    struct culprit c = {.since = since};
    class_each(d, "class/wakeup", newest, &c);
    snprintf(out, size, "%s", *c.name ? c.name : "unknown");
}

/* ---- keypad ----
 * With the lid closed nobody can reach the keypad, but in a pocket the lid may
 * press on it. The End key has an interrupt of its own and always wakes, should
 * the lid's switch ever be wrong. */

static int find_lid(struct device *d, const char *path, const char *name, void *data)
{
    char file[600], text[128];
    if (strncmp(name, "event", 5)) return 0;
    snprintf(file, sizeof file, "%s/device/capabilities/sw", path);
    if (attr_read(d, file, text, sizeof text) < 0 || !(strtoul(text, NULL, 16) & 1UL << SW_LID)) return 0;
    snprintf(data, 32, "%.31s", name);
    return 1;
}

static int keypad_wakes(struct device *d, const char *path, const char *name, void *data)
{
    char file[600];
    (void)name;
    snprintf(file, sizeof file, "%s/power/wakeup", path);
    attr_write(d, file, data);      /* the driver's own files have no such thing */
    return 0;
}

static void keypad_check(struct device *d)
{
    char name[32] = "", path[300];
    unsigned long switches = 0;
    if (class_each(d, "class/input", find_lid, name)) {
        snprintf(path, sizeof path, "%s/input/%s", d->dev, name);
        int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0 || ioctl(fd, EVIOCGSW(sizeof switches), &switches) < 0) switches = 0;
        if (fd >= 0) close(fd);
    }
    class_each(d, "bus/platform/drivers/matrix-keypad", keypad_wakes,
               switches & HANDSET_LID_MASK ? "disabled" : "enabled");
}

static int look(sd_event_source *source, uint64_t now, void *data)
{
    (void)source; (void)now;
    battery_refresh(data);
    return 0;
}

static void look_later(struct device *d)
{
    uint64_t seconds = battery_next_look(), at = (clock_ms(CLOCK_BOOTTIME) + seconds * 1000 / hurry) * 1000;
    if (!seconds) timer_stop(look_timer);
    else if (!look_timer) {
        /* Without a right to wake the phone it's due at the next wake. */
        if (sd_event_add_time(d->event, &look_timer, CLOCK_BOOTTIME_ALARM, at, 1000000, look, d) < 0)
            sd_event_add_time(d->event, &look_timer, CLOCK_BOOTTIME, at, 1000000, look, d);
    } else if (sd_event_source_set_time(look_timer, at) >= 0) sd_event_source_set_enabled(look_timer, SD_EVENT_ONESHOT);
}

static int fall_asleep(sd_event_source *source, uint64_t now, void *data)
{
    (void)source; (void)now;
    struct device *d = data;
    waiting = false;
    /* Conditions without an event of their own, such as USB, are read again. */
    const char *why = why_awake(d);
    if (why) {
        power_check(d);
        return 0;
    }
    settings_flush(d);
    keypad_check(d);
    look_later(d);
    int rc = *count ? attr_write(d, "power/wakeup_count", count) : -EBUSY;
    if (rc < 0) {
        if (++failures == 8) note("sleep: wake events keep coming");
        grace = GRACE_MS;
        wait_grace(d);
        return 0;
    }
    /* Sources are stamped in monotonic time, which may stop during sleep. */
    uint64_t since = clock_ms(CLOCK_MONOTONIC), began = clock_ms(CLOCK_BOOTTIME);
    rc = attr_write(d, "power/state", "mem");
    uint64_t slept = clock_ms(CLOCK_BOOTTIME) - began;
    if (rc < 0) {
        ++failures;
        grace = GRACE_MS;
        note("sleep: %s", strerror(-rc));
    } else {
        char name[96];
        failures = 0;
        wake_source(d, since, name, sizeof name);
        note("slept %llu s, woken by %s", (unsigned long long)slept / 1000, name);
        state_string(d, "wake_source", name);
        /* Somebody in the same network may send often, and mostly to no effect. */
        grace = strstr(name, "wcn36xx_rx") ? PACKET_MS : GRACE_MS;
        battery_refresh(d);
    }
    power_check(d);
    return 0;
}

/* ---- off ---- */

static void reset_marker(struct device *d, char *path, size_t size)
{
    snprintf(path, size, "%s/../factory-reset", d->state_dir);
}

static int mark_reset(struct device *d)
{
    /* /var is in memory because the data can't be mounted. The early start
     * then makes a new file system. Otherwise openflip-erase.service acts. */
    if (!access(DATA_FAILED, F_OK)) {
        int rc = data_reset_mark(DATA_DEVICE, 1);
        return rc < 0 ? rc : 0;
    }
    char path[512];
    reset_marker(d, path, sizeof path);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return -errno;
    int rc = write(fd, "1\n", 2) != 2 || fsync(fd) ? -EIO : 0;
    close(fd);
    *strrchr(path, '/') = 0;
    int dir = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0 || fsync(dir)) rc = -EIO;
    if (dir >= 0) close(dir);
    return rc;
}

static int stopping(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct device *d = data;
    if (sd_bus_message_is_method_error(m, NULL) <= 0) return 0;
    note("systemd refused: %s", sd_bus_message_get_error(m)->message);
    /* Or the next ordinary restart would erase the phone. */
    if (!access(DATA_FAILED, F_OK)) data_reset_mark(DATA_DEVICE, 0);
    char path[512];
    reset_marker(d, path, sizeof path);
    unlink(path);
    going_down = false;
    power_check(d);
    return 0;
}

int power_down(struct device *d, const char *how)
{
    bool reset = !strcmp(how, "factory-reset"), off = !strcmp(how, "poweroff");
    if (!reset && !off && strcmp(how, "reboot")) return -EINVAL;
    if (going_down) return -EALREADY;
    settings_flush(d);
    int rc = reset ? mark_reset(d) : 0;
    /* The same request as `systemctl poweroff`: services stop in order. */
    if (rc >= 0)
        rc = sd_bus_call_method_async(d->bus, NULL, "org.freedesktop.systemd1", "/org/freedesktop/systemd1",
                                      "org.freedesktop.systemd1.Manager", "StartUnit", stopping, d, "ss",
                                      off ? "poweroff.target" : "reboot.target", "replace-irreversibly");
    if (rc < 0) return rc;
    note("%s", how);
    going_down = true;
    power_check(d);
    return 0;
}

int power_start(struct device *d)
{
    char text[64], **names = NULL;
    struct sigaction quiet = {.sa_handler = interrupt};    /* no SA_RESTART */
    sigaction(SIGALRM, &quiet, NULL);
    char counter[300];
    snprintf(counter, sizeof counter, "%s/power/wakeup_count", d->sysfs);
    can_sleep = !attr_read(d, "power/state", text, sizeof text) && strstr(text, "mem") &&
                !access(counter, R_OK | W_OK);
    /* Inhibitors from before a restart of this service. */
    int fds = sd_listen_fds_with_names(1, &names);
    for (int i = 0; i < fds; ++i) {
        int fd = SD_LISTEN_FDS_START + i;
        if (adopt(d, fd, names && names[i] ? names[i] : "kept") < 0) close(fd);
    }
    for (int i = 0; names && i < fds; ++i) free(names[i]);
    free(names);
    power_check(d);
    return 0;
}
