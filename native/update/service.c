// openflip-update: find, fetch and install signed releases.
//
// GitHub only says which version is newest and serves the bytes. RAUC decides
// whether a bundle is genuine and openflip-slot whether it is newer. curl runs
// without privileges. The service starts on request and leaves when idle.
#define _GNU_SOURCE
#include "../boot/slot-root.h"
#include "../boot/slot.h"
#include "../power.h"
#include "update.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <systemd/sd-bus.h>
#include <systemd/sd-event.h>
#include <unistd.h>

#define RAUC "de.pengutronix.rauc"
#define RAUC_API RAUC ".Installer"
#define STORE "/var/lib/openflip-update"       // root: a complete bundle, settings
#define CACHE STORE "/fetch"                   // the fetcher: everything from the network
#define INDEX CACHE "/index"
#define BUNDLE STORE "/update.raucb"
#define MANUAL STORE "/manual"
#define REJECTED STORE "/rejected"             // digest of the last bundle that was refused
#define NAME "openflip-nokia-beatles"
#ifndef RELEASES
#define RELEASES "https://github.com/jabza/OpenFlip/releases"
#endif

enum { SECOND = 1000000, IDLE_SECONDS = 60, FETCH_UID = 987, LOW_BATTERY = 30, LOOK_AGAIN = 20 * 3600 };
static const uint64_t largest = 500ull << 20, spare = 32ull << 20;

static struct {
    sd_bus *bus;
    sd_event *event;
    sd_event_source *timer, *child;
    enum update_state state;
    char current[24], available[24];
    const char *problem;
    unsigned progress;
    bool automatic, installing_alone;
    uint64_t release, highest, size, idle_since;
    char partial[128];
} u = {.problem = ""};

static uint64_t now_us(void)
{
    uint64_t now = 0;
    sd_event_now(u.event, CLOCK_MONOTONIC, &now);
    return now;
}

static int append_status(sd_bus_message *m)
{
    return sd_bus_message_append(m, UPDATE_STATUS, (unsigned)u.state, u.current, u.available,
                                 u.progress, u.problem, u.automatic);
}

static void announce(void)
{
    sd_bus_message *m = NULL;
    if (sd_bus_message_new_signal(u.bus, &m, UPDATE_PATH, UPDATE, "Changed") >= 0 && append_status(m) >= 0)
        sd_bus_send(u.bus, m, NULL);
    sd_bus_message_unref(m);
}

static void enter(enum update_state state, const char *problem)
{
    u.state = state;
    u.problem = problem;
    u.progress = 0;
    u.idle_since = now_us();
    announce();
}

static bool busy(void)
{
    return u.state == UPDATE_CHECKING || u.state == UPDATE_DOWNLOADING || u.state == UPDATE_INSTALLING;
}

static void version_text(uint64_t release, char text[24])
{
    unsigned candidate = release % 100;
    uint64_t v = release / 100;
    int n = snprintf(text, 24, "%u.%u.%u", (unsigned)(v / 1000000), (unsigned)(v / 1000 % 1000),
                     (unsigned)(v % 1000));
    if (candidate != 99) snprintf(text + n, 24 - n, "-rc.%u", candidate);
}

static bool field(const char *text, const char *key, char *out, size_t size)
{
    size_t k = strlen(key);
    for (const char *line = text; *line; line += strcspn(line, "\n"), line += *line == '\n') {
        size_t n = strcspn(line, "\n");
        if (n <= k || n - k >= size || strncmp(line, key, k)) continue;
        memcpy(out, line + k, n - k);
        out[n-k] = 0;
        return true;
    }
    return false;
}

static ssize_t slurp(const char *path, char *out, size_t size)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return -1;
    ssize_t n = read(fd, out, size - 1);
    close(fd);
    out[n > 0 ? n : 0] = 0;
    return n;
}

// Every number here comes from the boot records, never from the network.
static bool read_slots(void)
{
    char text[512] = "", value[24];
    FILE *p = popen("/usr/bin/openflip-slot status", "re");
    if (!p) return false;
    size_t n = fread(text, 1, sizeof text - 1, p);
    text[n] = 0;
    if (pclose(p)) return false;
    struct slot_boot boot;
    if (!slot_boot_read(&boot)) return false;
    u.release = boot.release;
    version_text(u.release, u.current);
    u.highest = field(text, "highest=", value, sizeof value) ? strtoull(value, NULL, 10) : 0;
    u.available[0] = 0;
    u.state = UPDATE_IDLE;
    if (!strstr(text, "\npending=-\n")) {
        u.state = strstr(text, "\ntrial=1\n") ? UPDATE_TRIAL : UPDATE_READY;
        version_text(u.highest, u.available);
    } else if (strstr(text, "\nrolled_back=1\n")) {
        u.state = UPDATE_ROLLED_BACK;
        version_text(u.highest, u.available);
    }
    return u.highest != 0;
}

// The index is unsigned. It may only name a newer version of this file.
static bool read_index(void)
{
    char text[512], version[24], size[24], sha[72], *end;
    if (slurp(INDEX, text, sizeof text) <= 0 || !field(text, "version=", version, sizeof version) ||
        !field(text, "size=", size, sizeof size) || !field(text, "sha256=", sha, sizeof sha) ||
        strlen(sha) != 64 || strspn(sha, "0123456789abcdef") != 64)
        return false;
    uint64_t release = slot_release(version);
    u.size = strtoull(size, &end, 10);
    if (!release || *end || u.size < 4096 || u.size > largest) return false;
    if (release > u.release && release > u.highest) {
        strcpy(u.available, version);
        u.state = UPDATE_AVAILABLE;
        // Named by digest, so a resumed file never mixes two bundles.
        snprintf(u.partial, sizeof u.partial, CACHE "/%s", sha);
    }
    return true;
}

static bool on_wifi(void)
{
    if (getenv("OPENFLIP_UPDATE_ANYWHERE")) return true;   // emulator test unit only
    char name[32], path[96], line[256];
    unsigned destination, gateway, flags;
    bool wifi = false;
    FILE *routes = fopen("/proc/net/route", "re");
    while (routes && fgets(line, sizeof line, routes))
        if (sscanf(line, "%31s %x %x %x", name, &destination, &gateway, &flags) == 4 && !destination &&
            (flags & 1)) {
            snprintf(path, sizeof path, "/sys/class/net/%s/phy80211", name);
            wifi = !access(path, F_OK);
            if (!wifi) break;   // a mobile default route may carry the traffic
        }
    if (routes) fclose(routes);
    return wifi;
}

static bool enough_power(bool alone)
{
    struct power_snapshot p = power_read();
    if (p.usb_online == 1 || getenv("OPENFLIP_UPDATE_ANYWHERE")) return true;
    if (alone) return false;
    return p.capacity == POWER_UNKNOWN ? p.voltage_uv == POWER_UNKNOWN || p.voltage_uv >= 3700000
                                       : p.capacity >= LOW_BATTERY;
}

static int fetched(sd_event_source *source, const siginfo_t *info, void *data);

static bool fetch(const char *url, const char *file, uint64_t limit, bool resume)
{
    char most[24];
    snprintf(most, sizeof most, "%llu", (unsigned long long)limit);
    pid_t parent = getpid(), pid = fork();
    if (pid < 0) return false;
    if (!pid) {
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        umask(022);
        if (getppid() != parent || setgroups(0, NULL) || setgid(FETCH_UID) || setuid(FETCH_UID) ||
            prctl(PR_SET_PDEATHSIG, SIGKILL) || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0))
            _exit(126);
        execl("/usr/bin/curl", "curl", "--disable", "--silent", "--show-error", "--fail", "--location",
              "--proto", "=https", "--proto-redir", "=https", "--max-redirs", "5", "--connect-timeout", "20",
              "--speed-limit", "1024", "--speed-time", "60", "--user-agent", "OpenFlip", "--max-filesize", most,
              "--output", file, url, resume ? "--continue-at" : NULL, "-", NULL);
        _exit(127);
    }
    u.child = sd_event_source_unref(u.child);
    if (sd_event_add_child(u.event, &u.child, pid, WEXITED, fetched, NULL) < 0) {
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
        return false;
    }
    return true;
}

static void install(void);

static void check(void)
{
    if (!on_wifi()) {
        enter(u.state, "wifi");
        return;
    }
    unlink(INDEX);
    // An interrupted check must not leave a state that nothing ends.
    if (fetch(RELEASES "/latest/download/" NAME ".txt", INDEX, 4096, false)) enter(UPDATE_CHECKING, "");
    else enter(u.state, "download");
}

static uint64_t file_size(const char *path)
{
    struct stat st;
    return !lstat(path, &st) && S_ISREG(st.st_mode) ? (uint64_t)st.st_size : 0;
}

static void keep_only(const char *partial)
{
    DIR *dir = opendir(CACHE);
    struct dirent *item;
    while (dir && (item = readdir(dir)))
        if (item->d_type == DT_REG && strcmp(item->d_name, "index") &&
            strcmp(item->d_name, partial + sizeof CACHE))
            unlinkat(dirfd(dir), item->d_name, 0);
    if (dir) closedir(dir);
}

static void download(void)
{
    struct statvfs disk;
    uint64_t have = file_size(u.partial);
    if (!on_wifi()) {
        enter(UPDATE_AVAILABLE, "wifi");
        return;
    }
    if (!enough_power(u.installing_alone)) {
        enter(UPDATE_AVAILABLE, "power");
        return;
    }
    keep_only(u.partial);
    if (have > u.size) {
        unlink(u.partial);
        have = 0;
    }
    if (have == u.size) {
        install();
        return;
    }
    if (statvfs(CACHE, &disk) || (uint64_t)disk.f_bavail * disk.f_frsize < u.size - have + spare) {
        enter(UPDATE_AVAILABLE, "space");
        return;
    }
    char url[256];
    snprintf(url, sizeof url, RELEASES "/download/v%s/" NAME "-%s.raucb", u.available, u.available);
    if (fetch(url, u.partial, u.size - have, true)) enter(UPDATE_DOWNLOADING, "");
    else enter(UPDATE_AVAILABLE, "download");
}

static void remember_refused(void)
{
    int fd = open(REJECTED, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return;
    dprintf(fd, "%s", u.partial + sizeof CACHE);
    close(fd);
}

static void download_alone(void)
{
    char refused[72] = "";
    slurp(REJECTED, refused, sizeof refused);
    // The owner may try a refused bundle again. The phone by itself doesn't.
    if (u.automatic && strcmp(refused, u.partial + sizeof CACHE)) download();
}

static void check_alone(void)
{
    struct stat st;
    time_t now = time(NULL);
    if (!on_wifi() || !enough_power(true)) return;
    u.installing_alone = true;
    if (stat(INDEX, &st) || st.st_mtime > now || now - st.st_mtime > LOOK_AGAIN) check();
    else if (u.state == UPDATE_AVAILABLE) download_alone();   // interrupted earlier
}

static int fetched(sd_event_source *source, const siginfo_t *info, void *data)
{
    (void)source, (void)data;
    bool ok = info->si_code == CLD_EXITED && !info->si_status;
    bool alone = u.installing_alone;
    u.child = sd_event_source_disable_unref(u.child);
    if (u.state == UPDATE_DOWNLOADING) {
        // Keep a partial file. The next attempt continues it.
        if (ok && file_size(u.partial) == u.size) {
            install();
            return 0;
        }
        if (ok) {   // complete, but not what the index says
            unlink(u.partial);
            remember_refused();
        }
        enter(UPDATE_AVAILABLE, "download");
        return 0;
    }
    if (!read_slots()) enter(UPDATE_IDLE, "download");
    else if (!ok || !read_index()) enter(u.state, "download");
    else {
        enter(u.state, "");
        if (alone && u.state == UPDATE_AVAILABLE) download_alone();
    }
    return 0;
}

static void rejected(const char *reason)
{
    fprintf(stderr, "openflip-update: not installed: %s\n", reason);
    unlink(BUNDLE);
    remember_refused();
    read_slots();
    read_index();
    enter(u.state, "bundle");
}

static int install_reply(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    if (sd_bus_message_is_method_error(m, NULL) > 0 && u.state == UPDATE_INSTALLING)
        rejected(sd_bus_message_get_error(m)->message);
    return 0;
}

static void install(void)
{
    // If this service was restarted, RAUC may have finished the same update
    // since. Installing it again would only cancel it.
    if (!read_slots() || u.state == UPDATE_READY || !read_index() || u.state != UPDATE_AVAILABLE) {
        enter(u.state, u.state == UPDATE_READY ? "" : "bundle");
        return;
    }
    enter(UPDATE_INSTALLING, "");
    // Take the file from the fetcher. RAUC refuses one that others could write.
    sd_bus_message *m = NULL;
    struct stat st;
    int fd = rename(u.partial, BUNDLE) ? -1 : open(BUNDLE, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    bool owned = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 &&
                 !fchown(fd, 0, 0) && !fchmod(fd, 0400);
    if (fd >= 0) close(fd);
    if (!owned ||
        sd_bus_message_new_method_call(u.bus, &m, RAUC, "/", RAUC_API, "InstallBundle") < 0 ||
        sd_bus_message_append(m, "sa{sv}", BUNDLE, 0) < 0 ||
        sd_bus_call_async(u.bus, NULL, m, install_reply, NULL, 60 * (uint64_t)SECOND) < 0)
        rejected(owned ? "no answer from RAUC" : "the file changed hands");
    sd_bus_message_unref(m);
}

static int completed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    int result = 1;
    if (u.state != UPDATE_INSTALLING || sd_bus_message_read(m, "i", &result) < 0) return 0;
    if (result) {
        rejected("RAUC refused the bundle");
        return 0;
    }
    unlink(BUNDLE);
    unlink(INDEX);
    // Ready only if the boot records agree.
    if (!read_slots() || u.state != UPDATE_READY) enter(UPDATE_IDLE, "bundle");
    else enter(UPDATE_READY, "");
    return 0;
}

static int rauc_changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *name;
    if (u.state != UPDATE_INSTALLING || sd_bus_message_skip(m, "s") < 0 ||
        sd_bus_message_enter_container(m, 'a', "{sv}") < 0)
        return 0;
    while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
        int percent;
        if (sd_bus_message_read(m, "s", &name) < 0) return 0;
        if (!strcmp(name, "Progress")) {
            if (sd_bus_message_read(m, "v", "(isi)", &percent, NULL, NULL) < 0) return 0;
            if (percent >= 0 && percent <= 100 && (unsigned)percent != u.progress) {
                u.progress = (unsigned)percent;
                announce();
            }
        } else if (sd_bus_message_skip(m, "v") < 0) return 0;
        sd_bus_message_exit_container(m);
    }
    return 0;
}

static int rauc_owner(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *name, *before, *after;
    if (sd_bus_message_read(m, "sss", &name, &before, &after) >= 0 && *before && !*after &&
        u.state == UPDATE_INSTALLING)
        rejected("RAUC stopped");   // the running system is untouched
    return 0;
}

static int method(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data;
    const char *name = sd_bus_message_get_member(m);
    u.idle_since = now_us();
    if (u.state == UPDATE_TRIAL) read_slots();   // confirmed in the meantime?
    if (!strcmp(name, "Check") || !strcmp(name, "CheckAlone")) {
        if (!busy() && u.state != UPDATE_TRIAL && u.state != UPDATE_READY) {
            u.installing_alone = false;
            if (name[5]) check_alone();
            else check();
        }
    } else if (!strcmp(name, "Install")) {
        u.installing_alone = false;
        if (u.state == UPDATE_AVAILABLE) download();
    } else if (!strcmp(name, "SetAutomatic")) {
        int on;
        int rc = sd_bus_message_read(m, "b", &on);
        if (rc < 0) return rc;
        int fd = on ? -1 : open(MANUAL, O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
        if (fd >= 0) close(fd);
        if (on ? unlink(MANUAL) && errno != ENOENT : fd < 0)
            return sd_bus_error_set_errno(error, errno);
        u.automatic = on;
        announce();
    } else if (!strcmp(name, "Restart")) {
        if (u.state != UPDATE_READY)
            return sd_bus_error_set(error, SD_BUS_ERROR_FAILED, "No update is ready");
        int rc = sd_bus_call_method_async(u.bus, NULL, "org.freedesktop.systemd1", "/org/freedesktop/systemd1",
                                          "org.freedesktop.systemd1.Manager", "StartUnit", NULL, NULL, "ss",
                                          "reboot.target", "replace-irreversibly");
        if (rc < 0) return rc;
    }
    sd_bus_message *answer = NULL;
    int rc = sd_bus_message_new_method_return(m, &answer);
    if (rc >= 0) rc = append_status(answer);
    if (rc >= 0) rc = sd_bus_send(u.bus, answer, NULL);
    sd_bus_message_unref(answer);
    return rc < 0 ? rc : 1;
}

static const sd_bus_vtable table[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("GetStatus", "", UPDATE_STATUS, method, 0),
    SD_BUS_METHOD("Check", "", UPDATE_STATUS, method, 0),
    SD_BUS_METHOD("CheckAlone", "", UPDATE_STATUS, method, 0),   // the timer
    SD_BUS_METHOD("Install", "", UPDATE_STATUS, method, 0),
    SD_BUS_METHOD("Restart", "", UPDATE_STATUS, method, 0),
    SD_BUS_METHOD("SetAutomatic", "b", UPDATE_STATUS, method, 0),
    SD_BUS_SIGNAL("Changed", UPDATE_STATUS, 0),
    SD_BUS_VTABLE_END
};

static int tick(sd_event_source *source, uint64_t when, void *data)
{
    (void)data;
    static unsigned ticks;
    if (u.state == UPDATE_TRIAL) {
        // Whoever asked wants to hear when it ends.
        if (++ticks % 5 == 0 && read_slots() && u.state != UPDATE_TRIAL) enter(u.state, "");
        u.idle_since = when;
    }
    if (u.state == UPDATE_DOWNLOADING && u.size) {
        unsigned percent = (unsigned)(file_size(u.partial) * 100 / u.size);
        if (percent != u.progress && percent <= 100) {
            u.progress = percent;
            announce();
        }
    }
    if (!busy() && when > u.idle_since + IDLE_SECONDS * (uint64_t)SECOND) {
        sd_bus_flush(u.bus);
        return sd_event_exit(u.event, 0);
    }
    sd_event_source_set_time(source, when + SECOND);
    return sd_event_source_set_enabled(source, SD_EVENT_ONESHOT);
}

static int ask(const char *name)
{
    sd_bus *bus = NULL;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    int rc = sd_bus_open_system(&bus);
    if (rc >= 0) rc = sd_bus_call_method(bus, UPDATE, UPDATE_PATH, UPDATE, name, &error, NULL, "");
    if (rc < 0) fprintf(stderr, "openflip-update: %s\n", error.message ? error.message : strerror(-rc));
    sd_bus_error_free(&error);
    sd_bus_unref(bus);
    return rc < 0;
}

int main(int argc, char **argv)
{
    // Don't even start the service if it would do nothing.
    if (argc == 2 && !strcmp(argv[1], "--check-alone"))
        return on_wifi() && enough_power(true) ? ask("CheckAlone") : 0;
    if (argc != 1) return 2;
    sigset_t children;
    sigemptyset(&children);
    sigaddset(&children, SIGCHLD);
    if (sigprocmask(SIG_BLOCK, &children, NULL) || sd_event_default(&u.event) < 0) return 1;
    u.automatic = access(MANUAL, F_OK);
    if ((mkdir(CACHE, 0755) && errno != EEXIST) || chown(CACHE, FETCH_UID, FETCH_UID)) return 1;
    // A file left by a crash was never installed, or is already in its slot.
    unlink(BUNDLE);
    if (!read_slots()) {
        fputs("openflip-update: not running from a slot\n", stderr);
        return 1;
    }
    if (u.state == UPDATE_IDLE || u.state == UPDATE_ROLLED_BACK) read_index();
    int rc = sd_bus_open_system(&u.bus);
    if (rc >= 0) rc = sd_bus_add_object_vtable(u.bus, NULL, UPDATE_PATH, UPDATE, table, NULL);
    if (rc >= 0) rc = sd_bus_match_signal(u.bus, NULL, RAUC, "/", RAUC_API, "Completed", completed, NULL);
    if (rc >= 0) rc = sd_bus_match_signal(u.bus, NULL, RAUC, "/", "org.freedesktop.DBus.Properties",
                                          "PropertiesChanged", rauc_changed, NULL);
    if (rc >= 0) rc = sd_bus_add_match(u.bus, NULL, "type='signal',sender='org.freedesktop.DBus',"
                                       "member='NameOwnerChanged',arg0='" RAUC "'", rauc_owner, NULL);
    if (rc >= 0) rc = sd_bus_attach_event(u.bus, u.event, 0);
    if (rc >= 0) rc = sd_event_add_time_relative(u.event, &u.timer, CLOCK_MONOTONIC, SECOND, 0, tick, NULL);
    sd_event_now(u.event, CLOCK_MONOTONIC, &u.idle_since);
    if (rc >= 0) rc = sd_bus_request_name(u.bus, UPDATE, 0);
    if (rc >= 0) rc = sd_event_loop(u.event);
    if (rc < 0) fprintf(stderr, "openflip-update: %s\n", strerror(-rc));
    return rc < 0;
}
