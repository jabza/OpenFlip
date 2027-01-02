/* Where the phone is, only while somebody with permission wants to know.
 *
 * Satellites: the receiver is in the modem, ModemManager offers it. And the
 * last known place, kept in one small file. Nobody else is asked, the owner
 * doesn't want that. No coordinate ever reaches the journal. */
#define _GNU_SOURCE
#include "internal.h"
#include "client.h"
#include "radio.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MM "org.freedesktop.ModemManager1"
#define LOCATION MM ".Modem.Location"

enum { GPS_RAW = 2, GPS_NMEA = 4, UNSET = -1 }; /* MMModemLocationSource */
enum { TICK_MS = 1000, FRESH_S = 60, RETRY_S = 30, KEEP_S = 300,
       DAY_S = 86400, FORECAST_MAX = 200 * 1024 };

static struct {
    struct device *d;
    sd_bus_track *callers;
    bool paused, ready;             /* ready: the receiver took the last request */
    int sources;                    /* what the modem was last asked for */
    char modem[96], clock[16];
    sd_bus_slot *setup, *reading, *servers;
    sd_event_source *timer;
    struct device_position last;
    int64_t fixed, saved, failed, forecast; /* when, in seconds since the start of the phone */
    char url[256];                  /* of the forecast */
    bool plain;                     /* https did not work there */
} here;

/* ---- curl, as a child, so that a slow server holds up nothing ---- */

static struct {
    pid_t pid;
    int fd;
    sd_event_source *source;
    char *data;
    size_t size, max;
    void (*done)(char *data, size_t size);  /* size 0: failed */
} load;

static void load_end(bool good)
{
    int status = 1;
    load.source = sd_event_source_disable_unref(load.source);
    close(load.fd);
    if (!good) kill(load.pid, SIGKILL);
    waitpid(load.pid, &status, 0);
    load.pid = 0;
    char *data = load.data;
    load.data = NULL;
    load.done(data, good && !status ? load.size : 0);
    free(data);
}

static void dropped(char *data, size_t size) { (void)data; (void)size; }

static void load_cancel(void)
{
    if (!load.pid) return;
    load.done = dropped;
    load_end(false);
}

static int load_read(sd_event_source *s, int fd, uint32_t events, void *data)
{
    (void)s; (void)events; (void)data;
    ssize_t n = read(fd, load.data + load.size, load.max - load.size + 1);
    if (n < 0) return 0;
    load.size += (size_t)n;
    if (!n || load.size > load.max) load_end(!n);
    return 0;
}

static void load_start(const char *url, size_t max, void (*done)(char *, size_t))
{
    int out[2];
    if (load.pid || !(load.data = malloc(max + 1))) return;
    if (pipe2(out, O_CLOEXEC)) {
        free(load.data);
        return;
    }
    load.size = 0;
    load.max = max;
    load.done = done;
    load.fd = out[0];
    load.pid = fork();
    if (!load.pid) {
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        dup2(out[1], 1);
        execlp("curl", "curl", "-qsfg", "--proto", "=https,http", "--max-time", "30", "--max-filesize", "204800",
               "-A", "OpenFlip/1.0", "--url", url, (char *)NULL);
        _exit(127);
    }
    close(out[1]);
    fcntl(load.fd, F_SETFL, O_NONBLOCK);
    if (load.pid < 0) {
        load.pid = 0;
        close(load.fd);
        free(load.data);
    } else if (sd_event_add_io(here.d->event, &load.source, load.fd, EPOLLIN, load_read, NULL) < 0) load_end(false);
}

/* ---- places ---- */

static int64_t uptime(void)
{
    struct timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);
    return t.tv_sec * hurry + t.tv_nsec * (int64_t)hurry / 1000000000;
}

/* No more digits than were measured. */
static void keep_place(void)
{
    char path[512], text[128];
    const struct device_position *p = &here.last;
    int digits = p->accuracy < 20 ? 5 : p->accuracy < 200 ? 4 : p->accuracy < 2000 ? 3 : 2;
    int n = snprintf(text, sizeof text, "%.*f %.*f %.0f %lld\n", digits, p->latitude, digits, p->longitude,
                     p->accuracy, (long long)p->time);
    kept_path(here.d, "location", path);
    int rc = file_write(path, text, (size_t)n, 0, false);
    if (rc < 0) note("location: not kept: %s", strerror(-rc));
    here.saved = uptime();
}

static bool sane(const struct device_position *p)
{
    return isfinite(p->latitude) && isfinite(p->longitude) && isfinite(p->accuracy) &&
           fabs(p->latitude) <= 90 && fabs(p->longitude) <= 180 && p->accuracy > 0 && p->accuracy <= 100000;
}

static void found(double latitude, double longitude, double accuracy)
{
    struct device_position p = {latitude, longitude, accuracy, time(NULL)};
    if (!sane(&p)) return;
    here.last = p;
    here.fixed = uptime();
    if (!here.saved || here.fixed - here.saved >= KEEP_S) keep_place();
    emit_changed(here.d, "PositionChanged");
}

static bool fresh(void) { return here.fixed && uptime() - here.fixed < FRESH_S; }

/* ---- satellites ---- */

static int ask(sd_bus_slot **slot, const char *method, sd_bus_message_handler_t done, const char *types, ...)
{
    va_list args;
    va_start(args, types);
    int rc = sd_bus_call_method_asyncv(here.d->bus, slot, MM, here.modem, LOCATION, method, done, NULL, types, args);
    va_end(args);
    return rc;
}

/* The forecast of the satellites' orbits saves the receiver minutes. */
static void inject(void)
{
    char path[512], *data = malloc(FORECAST_MAX + 1);
    struct stat s;
    sd_bus_message *m = NULL;
    kept_path(here.d, "satellites", path);
    ssize_t n = data && !stat(path, &s) && time(NULL) - s.st_mtime < 7 * DAY_S ?
                file_read(path, data, FORECAST_MAX + 1) : 0;
    if (n > 0 && sd_bus_message_new_method_call(here.d->bus, &m, MM, here.modem, LOCATION,
                                                "InjectAssistanceData") >= 0 &&
        sd_bus_message_append_array(m, 'y', data, (size_t)n) >= 0) sd_bus_call_async(here.d->bus, NULL, m, NULL, NULL, 0);
    sd_bus_message_unref(m);
    free(data);
}

static void forecast_loaded(char *data, size_t size)
{
    char path[512];
    if (!size) {
        /* Some of these servers have no https. Once more without. */
        if (!here.plain) here.forecast = 0;
        here.plain = true;
        return;
    }
    kept_path(here.d, "satellites", path);
    int rc = file_write(path, data, size, 0, false);
    if (rc < 0) note("location: satellite forecast: %s", strerror(-rc));
    else if (here.ready) inject();
}

static int servers_read(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *url;
    here.servers = sd_bus_slot_unref(here.servers);
    memset(here.url, 0, sizeof here.url);
    if (sd_bus_message_is_method_error(m, NULL) || sd_bus_message_enter_container(m, 'v', "as") < 0 ||
        sd_bus_message_enter_container(m, 'a', "s") < 0) return 0;
    while (sd_bus_message_read(m, "s", &url) > 0) {
        bool secure = !strncmp(url, "https://", 8);
        size_t n = strlen(url);
        for (const char *c = url; *c; c++) if (*c <= ' ' || *c > '~') n = 0;
        if (n && n < sizeof here.url && (secure || (!here.url[0] && !strncmp(url, "http://", 7)))) strcpy(here.url, url);
        if (secure && here.url[0]) break;
    }
    /* Try https first, even where the modem names no such address. */
    char safe[sizeof here.url + 1] = "https";
    bool plain = !strncmp(here.url, "http://", 7);
    strcat(safe, here.url + strcspn(here.url, ":"));
    if (here.url[0]) load_start(plain && here.plain ? here.url : safe, FORECAST_MAX, forecast_loaded);
    return 0;
}

static void forecast(void)
{
    char path[512];
    struct stat s;
    if (load.pid || here.servers || (here.forecast && uptime() - here.forecast < 3600)) return;
    here.forecast = uptime();
    kept_path(here.d, "satellites", path);
    if (!stat(path, &s) && time(NULL) - s.st_mtime < DAY_S && time(NULL) >= s.st_mtime) return;
    sd_bus_call_method_async(here.d->bus, &here.servers, MM, here.modem, "org.freedesktop.DBus.Properties", "Get",
                             servers_read, NULL, "ss", LOCATION, "AssistanceDataServers");
}

static int set_up(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    here.setup = sd_bus_slot_unref(here.setup);
    here.ready = !sd_bus_message_is_method_error(m, NULL) && here.sources > 0;
    if (sd_bus_message_is_method_error(m, NULL)) here.failed = uptime();
    else if (here.ready) inject();
    location_check(here.d);
    return 0;
}

/* How sharp the fix is: HDOP of the last $GPGGA, times what such a receiver
 * reaches under an open sky. */
static double sharpness(const char *nmea)
{
    const char *at = nmea ? strstr(nmea, "GGA,") : NULL;
    for (int comma = 0; at && comma < 8; comma++) {
        at = strpbrk(at, ",\r\n");
        at = at && *at == ',' ? at + 1 : NULL;
    }
    double hdop = at ? strtod(at, NULL) : 0;
    return hdop >= 0.5 && hdop < 50 ? hdop * 5 : 50;
}

static int raw_read(sd_bus_message *m, double *latitude, double *longitude, const char **clock)
{
    const char *key;
    int rc = sd_bus_message_enter_container(m, 'v', "a{sv}");
    if (rc >= 0) rc = sd_bus_message_enter_container(m, 'a', "{sv}");
    while (rc >= 0 && (rc = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        rc = sd_bus_message_read(m, "s", &key);
        if (rc >= 0) rc = !strcmp(key, "latitude") ? sd_bus_message_read(m, "v", "d", latitude) :
                          !strcmp(key, "longitude") ? sd_bus_message_read(m, "v", "d", longitude) :
                          !strcmp(key, "utc-time") ? sd_bus_message_read(m, "v", "s", clock) :
                          sd_bus_message_skip(m, "v");
        if (rc >= 0) rc = sd_bus_message_exit_container(m);
    }
    if (rc >= 0) rc = sd_bus_message_exit_container(m);
    return rc < 0 ? rc : sd_bus_message_exit_container(m);
}

static int location_read(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    double latitude = NAN, longitude = NAN;
    const char *clock = "", *nmea = NULL;
    uint32_t source;
    here.reading = sd_bus_slot_unref(here.reading);
    if (sd_bus_message_is_method_error(m, NULL) || sd_bus_message_enter_container(m, 'a', "{uv}") < 0) return 0;
    while (sd_bus_message_enter_container(m, 'e', "uv") > 0) {
        int rc = sd_bus_message_read(m, "u", &source);
        if (rc >= 0) rc = source == GPS_RAW ? raw_read(m, &latitude, &longitude, &clock) :
                          source == GPS_NMEA ? sd_bus_message_read(m, "v", "s", &nmea) : sd_bus_message_skip(m, "v");
        if (rc < 0 || sd_bus_message_exit_container(m) < 0) return 0;
    }
    /* ModemManager repeats the last fix for ever. Its clock tells. */
    if (isnan(latitude) || isnan(longitude) || !strncmp(clock, here.clock, sizeof here.clock - 1)) return 0;
    snprintf(here.clock, sizeof here.clock, "%s", clock);
    found(latitude, longitude, sharpness(nmea));
    return 0;
}

/* ---- who wants what ---- */

static bool wanted(void) { return here.callers && sd_bus_track_count(here.callers) > 0; }

static int tick(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now;
    struct device *d = data;
    here.timer = sd_event_source_disable_unref(here.timer);
    location_check(d);
    if (!here.timer) return 0;
    if (here.ready && !here.reading) ask(&here.reading, "GetLocation", location_read, NULL);
    if (here.ready && radio_network(d)) forecast();
    state_int(d, "location", fresh() ? DEVICE_ONLINE :
                             here.ready || here.setup || state_get(d, "cellular") == DEVICE_STARTING ?
                             DEVICE_STARTING : DEVICE_FAILED);
    return 0;
}

void location_check(struct device *d)
{
    bool want = wanted() && !here.paused;
    const char *modem = radio_modem();
    if (!modem || strcmp(modem, here.modem)) {  /* a new one knows nothing of the old one's requests */
        here.setup = sd_bus_slot_unref(here.setup);
        here.reading = sd_bus_slot_unref(here.reading);
        here.ready = false;
        here.failed = here.clock[0] = 0;
        here.sources = UNSET;
        snprintf(here.modem, sizeof here.modem, "%s", modem ? modem : "");
    }
    int sources = want ? GPS_RAW | GPS_NMEA : 0;
    if (modem && !here.setup && (sources != here.sources ||
                                 (here.failed && sources && uptime() - here.failed >= RETRY_S))) {
        here.sources = sources;
        here.failed = 0;
        here.ready = false;
        if (ask(&here.setup, "Setup", set_up, "ub", (uint32_t)sources, 0) < 0) here.failed = uptime();
    }
    if (want && !here.timer) timer_arm(d, &here.timer, TICK_MS, tick);
    if (!want) {
        here.timer = sd_event_source_disable_unref(here.timer);
        load_cancel();
    }
    if (!wanted()) state_int(d, "location", DEVICE_OFF);
    else if (state_get(d, "location") <= DEVICE_OFF) state_int(d, "location", DEVICE_STARTING);
}

/* A track without names calls its handler again and again, so it goes too. */
static void nobody(void)
{
    here.callers = sd_bus_track_unref(here.callers);
    if (here.fixed > here.saved) keep_place();
    here.fixed = 0;
    location_check(here.d);
}

static int callers_gone(sd_bus_track *track, void *data)
{
    (void)track; (void)data;
    nobody();
    return 0;
}

int location_want(struct device *d, sd_bus_message *caller, bool on)
{
    int rc = on && !here.callers ? sd_bus_track_new(d->bus, &here.callers, callers_gone, NULL) : 0;
    if (rc >= 0 && here.callers)
        rc = on ? sd_bus_track_add_sender(here.callers, caller) : sd_bus_track_remove_sender(here.callers, caller);
    if (here.callers && !wanted()) nobody();
    location_check(d);
    return rc < 0 ? rc : 0;
}

int location_position(struct device *d, sd_bus_message *caller, sd_bus_message *reply)
{
    (void)d;
    struct device_position none = {0}, *p = &here.last;
    /* Only for those who switched it on, so that the owner was asked. */
    bool valid = p->time && here.callers && sd_bus_track_contains(here.callers, sd_bus_message_get_sender(caller));
    if (!valid) p = &none;
    return sd_bus_message_append(reply, "bdddx", (int)valid, p->latitude, p->longitude, p->accuracy, p->time);
}

void location_pause(struct device *d, bool pause)
{
    if (here.paused == pause) return;
    here.paused = pause;
    location_check(d);
}

void location_stop(struct device *d)
{
    if (here.fixed > here.saved) keep_place();
    here.callers = sd_bus_track_unref(here.callers);
    here.setup = sd_bus_slot_unref(here.setup); /* this one can't wait for an answer */
    location_check(d);
}

int location_start(struct device *d)
{
    char path[512], text[128];
    long long when;
    int n = 0;
    struct device_position p;
    here.d = d;
    here.sources = UNSET;
    kept_path(d, "location", path);
    if (file_read(path, text, sizeof text) > 0 &&
        sscanf(text, "%lf %lf %lf %lld%n", &p.latitude, &p.longitude, &p.accuracy, &when, &n) == 4 &&
        text[n] == '\n' && when > 0 && sane(&p)) {
        p.time = when;
        here.last = p;
    }
    state_int(d, "location", DEVICE_OFF);
    return 0;
}
