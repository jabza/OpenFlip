// One local scan for the RAM setup screen. No scan data goes to files or logs.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef WIFI_SCAN_TIMEOUT_MS
#define WIFI_SCAN_TIMEOUT_MS 8000
#endif
enum { LIMIT = 12, MAX_BYTES = 512 * 1024 };

struct network {
    char name[33];
    int signal;
    bool confirmed;
};
struct scan {
    struct network best[LIMIT], current;
    int count;
    bool active, rejected, rsn, in_rsn, capability, wpa, psk;
};

static bool stronger(const struct network *a, const struct network *b)
{
    return a->confirmed != b->confirmed ? a->confirmed : a->signal > b->signal;
}

static void finish_bss(struct scan *s)
{
    struct network *entry = &s->current;
    if (!s->active || s->rejected || !entry->name[0]) return;
    // A full capabilities line without RSN describes an open or legacy AP.
    // Keep partial results behind known WPA2 PSK entries on sparse drivers.
    if (!s->rsn && (s->capability || s->wpa)) return;
    entry->confirmed = s->rsn && s->psk;
    int pos = 0;
    while (pos < s->count && strcmp(s->best[pos].name, entry->name)) ++pos;
    if (pos < s->count) {
        if (!stronger(entry, &s->best[pos])) return;
    } else if (pos < LIMIT) {
        ++s->count;
    } else if (!stronger(entry, &s->best[--pos])) return;
    while (pos && stronger(entry, &s->best[pos - 1])) {
        s->best[pos] = s->best[pos - 1];
        --pos;
    }
    s->best[pos] = *entry;
}

static bool token(const char *list, const char *wanted)
{
    size_t size = strlen(wanted);
    while (*list) {
        list += strspn(list, " \t");
        size_t length = strcspn(list, " \t");
        if (length == size && !memcmp(list, wanted, size)) return true;
        list += length;
    }
    return false;
}

static int strength(const char *str)
{
    char *end;
    long value = strtol(str, &end, 10);
    if (end == str || value < -127 || value > 100) return INT_MIN;
    if (value >= 0 && !strcmp(end, "/100")) return (int)(value - 100) * 100;
    if (value > 0) return INT_MIN;
    int fraction = 0;
    if (*end == '.' && strspn(end + 1, "0123456789") == 2) {
        fraction = (end[1] - '0') * 10 + end[2] - '0';
        end += 3;
    }
    return !strcmp(end, " dBm") ? (int)value * 100 - fraction : INT_MIN;
}

static void scan_line(struct scan *s, const char *line)
{
    if (!strncmp(line, "BSS ", 4)) {
        finish_bss(s);
        s->current = (struct network){.signal = INT_MIN};
        s->active = true;
        s->rejected = s->rsn = s->in_rsn = s->capability = s->wpa = s->psk = false;
        return;
    }
    if (!s->active || s->rejected) return;
    line += strspn(line, " \t");
    if (*line == '*') {
        if (!s->in_rsn) return;
        ++line;
        line += strspn(line, " \t");
        if (!strncmp(line, "Authentication suites:", 22)) {
            s->psk = token(line + 22, "PSK");
            if (!s->psk) s->rejected = true;
        } else if (!strncmp(line, "Group cipher:", 13) || !strncmp(line, "Pairwise ciphers:", 17)) {
            if (!token(strchr(line, ':') + 1, "CCMP")) s->rejected = true;
        }
        return;
    }
    s->in_rsn = false;
    if (!strncmp(line, "SSID:", 5)) {
        line += 5;
        if (*line == ' ') ++line;
        size_t n = strlen(line);
        // iw hex-escapes nonprintables, literal backslashes and edge spaces.
        // Do not offer their escaped spelling as the actual network name.
        if (!n || n > 32 || line[0] == ' ' || line[n - 1] == ' ' ||
            (s->current.name[0] && strcmp(s->current.name, line))) s->rejected = true;
        for (size_t i = 0; i < n; ++i)
            if (line[i] < ' ' || line[i] > '~' || line[i] == '\\') s->rejected = true;
        if (!s->rejected) memcpy(s->current.name, line, n + 1);
    } else if (!strncmp(line, "signal:", 7)) {
        s->current.signal = strength(line + 7);
    } else if (!strncmp(line, "capability:", 11)) {
        s->capability = true;
        if (token(line + 11, "IBSS") || !token(line + 11, "Privacy")) s->rejected = true;
    } else if (!strncmp(line, "RSN:", 4)) {
        s->rsn = s->in_rsn = true;
    } else if (!strncmp(line, "WPA:", 4)) {
        s->wpa = true;
    }
}

static int64_t milliseconds(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return -1;
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static bool receive_scan(int fd, int64_t deadline, struct scan *s)
{
    char block[2048], line[512];
    size_t total = 0, length = 0;
    struct pollfd p = {.fd = fd, .events = POLLIN};
    for (;;) {
        int64_t now = milliseconds();
        if (now < 0 || now >= deadline) return false;
        int ready = poll(&p, 1, (int)(deadline - now));
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0 || !(p.revents & (POLLIN | POLLHUP))) return false;
        ssize_t n = read(fd, block, sizeof block);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 || (total += n) > MAX_BYTES) return false;
        if (!n) {
            if (length) return false;
            finish_bss(s);
            return true;
        }
        for (ssize_t i = 0; i < n; i++) {
            if (!block[i]) return false;
            if (block[i] == '\n') {
                line[length] = 0;
                scan_line(s, line);
                length = 0;
            } else if (length < sizeof line - 1) {
                line[length++] = block[i];
            }
        }
    }
}

static void run_iw(int out)
{
    if (dup2(out, STDOUT_FILENO) < 0 || fcntl(STDOUT_FILENO, F_SETFD, 0)) _exit(1);
    int null = open("/dev/null", O_RDWR);
    if (null < 0 || dup2(null, STDIN_FILENO) < 0 || dup2(null, STDERR_FILENO) < 0 ||
        close_range(3, UINT_MAX, 0)) _exit(1);
    char *const args[] = {"iw", "dev", "wlan0", "scan", NULL};
    char *const env[] = {"LC_ALL=C", NULL};
    execve("/usr/bin/iw", args, env);
    _exit(1);
}

// Call from the setup worker. An error or an empty list permits manual entry.
int wifi_scan(char names[12][33])
{
    memset(names, 0, LIMIT * 33);
    int64_t start = milliseconds();
    int channel[2];
    if (start < 0 || pipe2(channel, O_CLOEXEC)) return -1;
    int64_t deadline = start + WIFI_SCAN_TIMEOUT_MS;
    pid_t child = fork();
    if (!child) run_iw(channel[1]);
    close(channel[1]);
    struct scan s = {0};
    bool ok = child > 0 && receive_scan(channel[0], deadline, &s);
    close(channel[0]);
    if (child < 0) return -1;
    while (ok) {
        int status;
        pid_t done = waitpid(child, &status, WNOHANG);
        if (done == child) {
            if (!WIFEXITED(status) || WEXITSTATUS(status)) return -1;
            for (int i = 0; i < s.count; ++i) memcpy(names[i], s.best[i].name, 33);
            return s.count;
        }
        if (done < 0 && errno != EINTR) return -1;
        int64_t now = milliseconds();
        if (now < 0 || now >= deadline) break;
        usleep(10000);
    }
    kill(child, SIGKILL);
    while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {}
    return -1;
}
