// Exercise the service boundary on the helper disk, independent of WebKit.
#define _GNU_SOURCE
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <systemd/sd-bus.h>
#include <systemd/sd-daemon.h>
#include <systemd/sd-login.h>
#include "../../native/web/client.h"

static uint16_t frame[WEB_PIXELS];

static bool send_frame(void)
{
    for (int top = 0; top < WEB_HEIGHT; top += WEB_PART_ROWS) {
        struct web_part part = { .last = top + WEB_PART_ROWS == WEB_HEIGHT, .top = (uint16_t)top };
        struct iovec data[] = { { &part, sizeof part }, { frame + top * WEB_WIDTH, sizeof frame / (WEB_HEIGHT / WEB_PART_ROWS) } };
        if (sendmsg(0, &(struct msghdr){ .msg_iov = data, .msg_iovlen = 2 }, MSG_NOSIGNAL) !=
            (ssize_t)(data[0].iov_len + data[1].iov_len)) return false;
    }
    return true;
}

static enum web_read_result next_packet(int fd)
{
    static char text[WEB_TEXT_MAX];
    size_t size;
    int rows, file;
    return web_receive(fd, frame, &rows, text, &size, &file);
}

static bool private_dir(const char *name)
{
    struct stat s;
    const char *path = getenv(name);
    return path && !stat(path, &s) && S_ISDIR(s.st_mode) &&
           s.st_uid == 988 && s.st_gid == 988 && (s.st_mode & 0777) == 0700 && !access(path, W_OK);
}

static int fixture(void)
{
    char id[32];
    int size = WEB_FRAME_BYTES;
    uint64_t watchdog;
    if (geteuid() != 988 || getegid() != 988 || prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) != 1 ||
        !private_dir("RUNTIME_DIRECTORY") || !private_dir("STATE_DIRECTORY") ||
        !private_dir("CACHE_DIRECTORY") ||
        sd_watchdog_enabled(0, &watchdog) != 1 || watchdog != 15000000 ||
        setsockopt(0, SOL_SOCKET, SO_SNDBUF, &size, sizeof size)) return 1;
    ssize_t n = recv(0, id, sizeof id, MSG_TRUNC);
    bool stall = n == 5 && !memcmp(id, "stall", 5);
    if (!stall && (n != 7 || memcmp(id, "offline", 7))) return 1;
    frame[0] = 0x1234;
    pid_t pid = getpid();
    memcpy(frame + 1, &pid, sizeof pid);
    frame[WEB_PIXELS - 1] = 0xabcd;
    if (!send_frame()) return 1;
    uint8_t key;
    if (recv(0, &key, sizeof key, MSG_TRUNC) != 1 || key != HS_DOWN) return 1;
    frame[0] = 0x2345;
    if (!send_frame()) return 1;
    // Only the helper stalls after the post-thaw key. No pings or self-exit.
    if (stall) for (;;) pause();
    return 0;
}

static bool check_frame(int fd, uint16_t first)
{
    struct pollfd p = { .fd = fd, .events = POLLIN };
    enum web_read_result part = WEB_WAIT;
    while (part == WEB_WAIT && poll(&p, 1, 10000) == 1) part = next_packet(fd);
    return part == WEB_PICTURE && frame[0] == first && frame[WEB_PIXELS - 1] == 0xabcd;
}

static bool closed_by_peer(int fd, int timeout)
{
    struct pollfd p = { .fd = fd, .events = POLLIN };
    if (poll(&p, 1, timeout) != 1 || !(p.revents & (POLLHUP | POLLERR))) return false;
    enum web_read_result r = next_packet(fd);
    return r == WEB_EOF || r == WEB_ERROR;
}

static bool setting(const char *group, const char *file, const char *expected)
{
    char path[PATH_MAX], value[64] = "";
    int n = snprintf(path, sizeof path, "/sys/fs/cgroup%s/%s", group, file);
    if (n < 0 || (size_t)n >= sizeof path) return false;
    FILE *f = fopen(path, "r");
    if (f) {
        while (fgets(value, sizeof value, f)) {
            value[strcspn(value, "\n")] = 0;
            if (!strcmp(value, expected)) break;
        }
        fclose(f);
    }
    if (!strcmp(value, expected)) return true;
    fprintf(stderr, "OPENFLIP_WEB_CGROUP_FAIL %s expected=%s actual=%s\n",
            file, expected, *value ? value : "unavailable");
    return false;
}

#define MANAGER "org.freedesktop.systemd1"
#define SOCKET_UNIT "/org/freedesktop/systemd1/unit/openflip_2dweb_2esocket"

static bool freezer(sd_bus *bus, const char *name, const char *method)
{
    sd_bus_error error = SD_BUS_ERROR_NULL;
    int r = sd_bus_call_method(bus, MANAGER, "/org/freedesktop/systemd1", MANAGER ".Manager",
                               method, &error, NULL, "s", name);
    if (r < 0) fprintf(stderr, "OPENFLIP_WEB_FREEZE_FAIL %s: %s\n",
                       method, error.message ? error.message : strerror(-r));
    sd_bus_error_free(&error);
    return r >= 0;
}

// Read the live host's kernel-enforced limits, not the unit file or the
// separate test client's cgroup. Missing controllers fail this guest lane.
static bool inspect_host(sd_bus *bus, int fd, pid_t pid, char **unit)
{
    char *name = NULL, *group = NULL;
    bool ok = sd_pid_get_unit(pid, &name) >= 0 && !strncmp(name, "openflip-web@", 13) &&
              sd_bus_path_encode("/org/freedesktop/systemd1/unit", name, unit) >= 0 &&
              sd_pid_get_cgroup(pid, &group) >= 0 &&
              setting(group, "cpu.weight", "75") &&
              setting(group, "memory.high", "201326592") &&
              setting(group, "memory.max", "268435456") &&
              setting(group, "memory.swap.max", "0") &&
              setting(group, "memory.oom.group", "1") &&
              setting(group, "pids.max", "512");
    if (ok) {
        puts("OPENFLIP_WEB_CGROUP_OK");
        // systemd replies when the freezer transition finishes. Queue a key
        // while frozen, then thaw even if the intermediate check failed.
        ok = freezer(bus, name, "FreezeUnit") && setting(group, "cgroup.events", "frozen 1") &&
             web_send_key(fd, HS_DOWN) && next_packet(fd) == WEB_WAIT;
        bool thawed = freezer(bus, name, "ThawUnit");
        ok = ok && thawed && setting(group, "cgroup.events", "frozen 0") &&
             check_frame(fd, 0x2345) && !memcmp(frame + 1, &pid, sizeof pid);
    }
    free(name);
    free(group);
    return ok;
}

static bool count(sd_bus *bus, const char *property, uint32_t expected)
{
    uint32_t value;
    return sd_bus_get_property_trivial(bus, MANAGER, SOCKET_UNIT, MANAGER ".Socket",
                                       property, NULL, 'u', &value) >= 0 && value == expected;
}

static bool killed_by_watchdog(sd_bus *bus, const char *unit)
{
    char *result = NULL;
    int32_t status;
    bool ok = sd_bus_get_property_string(bus, MANAGER, unit, MANAGER ".Service",
                                         "Result", NULL, &result) >= 0 &&
              !strcmp(result, "watchdog") &&
              sd_bus_get_property_trivial(bus, MANAGER, unit, MANAGER ".Service",
                                          "ExecMainStatus", NULL, 'i', &status) >= 0 &&
              status == SIGKILL;
    free(result);
    return ok;
}

int main(void)
{
    if (geteuid()) return fixture();
    // Never address a system manager outside the disposable ARM helper guest.
    char compatible[128];
    FILE *tree = fopen("/proc/device-tree/compatible", "rb");
    if (!tree) return 1;
    size_t n = fread(compatible, 1, sizeof compatible, tree);
    fclose(tree);
    if (!memmem(compatible, n, "linux,dummy-virt", sizeof "linux,dummy-virt")) return 1;
    sd_bus *bus = NULL;
    struct stat s;
    if (lstat(WEB_SOCKET_PATH, &s) || !S_ISSOCK(s.st_mode) || s.st_uid ||
        (s.st_mode & 0777) != 0600 || sd_bus_open_system(&bus) < 0 ||
        sd_bus_set_method_call_timeout(bus, 2000000) < 0) return 1;
    int fd = web_connect(WEB_SOCKET_PATH, "stall");
    if (fd < 0 || !check_frame(fd, 0x1234)) return 1;
    pid_t first;
    memcpy(&first, frame + 1, sizeof first);
    char *unit = NULL;
    if (first <= 1 || !inspect_host(bus, fd, first, &unit)) return 1;
    puts("OPENFLIP_WEB_FREEZE_OK");

    // connect() can succeed before systemd accepts and drops the second
    // connection. Require a real refusal while the first host still runs.
    int second = web_connect(WEB_SOCKET_PATH, "offline");
    if (second >= 0) {
        if (!closed_by_peer(second, 5000)) return 1;
        close(second);
    }
    if (!count(bus, "NConnections", 1) || !count(bus, "NAccepted", 1) ||
        !count(bus, "NRefused", 1)) return 1;
    puts("OPENFLIP_WEB_EXCLUSIVE_OK");
    if (!closed_by_peer(fd, 35000) || !count(bus, "NConnections", 0) ||
        !killed_by_watchdog(bus, unit)) return 1;
    close(fd);
    free(unit);
    puts("OPENFLIP_WEB_WATCHDOG_OK");

    fd = web_connect(WEB_SOCKET_PATH, "offline");
    if (fd < 0 || !check_frame(fd, 0x1234) || !web_send_key(fd, HS_DOWN) ||
        !check_frame(fd, 0x2345)) return 1;
    pid_t fresh;
    memcpy(&fresh, frame + 1, sizeof fresh);
    if (fresh <= 1 || fresh == first || !count(bus, "NAccepted", 2) ||
        !closed_by_peer(fd, 10000)) return 1;
    close(fd);
    sd_bus_unref(bus);
    puts("OPENFLIP_WEB_RECONNECT_OK");
    puts("OPENFLIP_WEB_SOCKET_OK");
    return 0;
}
