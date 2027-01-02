// The phone's files, clock and random numbers. The screens only see platform.h.
#define _GNU_SOURCE
#include "platform.h"
#include "files.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/timex.h>
#include <time.h>
#include <unistd.h>

// --- Files ---

// systemd makes this folder for the shell alone. Without it, or while it can't be
// written to, files last until the phone is turned off.
static int folder(void)
{
    static int fd = -2;
    const char *path = getenv("STATE_DIRECTORY");
    if (fd == -2) fd = path ? open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC) : -1;
    return fd;
}

static bool writable(void) { return folder() >= 0 && !faccessat(folder(), ".", W_OK, 0); }

static bool read_all(int fd, char *data, off_t size)
{
    while (size > 0) {
        ssize_t n = read(fd, data, (size_t)size);
        if (n == 0 || (n < 0 && errno != EINTR)) return false;
        if (n > 0) data += n, size -= n;
    }
    return true;
}

static bool write_all(int fd, const char *data, off_t size)
{
    while (size > 0) {
        ssize_t n = write(fd, data, (size_t)size);
        if (n < 0 && errno != EINTR) return false;
        if (n > 0) data += n, size -= n;
    }
    return true;
}

int store_load(const char *name, void *data, int size)
{
    if (!file_named(name)) return -1;
    int n = writable() ? -1 : files_load(name, data, size);
    if (n >= 0 || folder() < 0) return n;
    int fd = openat(folder(), name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;
    struct stat info;
    if (!fstat(fd, &info) && S_ISREG(info.st_mode) && info.st_size <= size && read_all(fd, data, info.st_size))
        n = (int)info.st_size;
    close(fd);
    return n;
}

// The new file gets its name only once it's whole and on the flash.
bool store_save(const char *name, const void *data, int size)
{
    if (!file_named(name)) return false;
    if (!writable()) return files_save(name, data, size);
    char fresh[FILE_NAME + 1];
    snprintf(fresh, sizeof fresh, ".%s", name);
    int fd = openat(folder(), fresh, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    bool whole = write_all(fd, data, size) && !fsync(fd);
    whole &= !close(fd);
    if (!whole || renameat(folder(), fresh, folder(), name)) {
        unlinkat(folder(), fresh, 0);
        return false;
    }
    return !fsync(folder());
}

// --- Memory card ---

#ifndef CARD
#define CARD "/media/card"
#endif

static int by_name(const void *a, const void *b) { return strcmp(a, b); }

int card_find(const char *ending, char names[][CARD_NAME], int max)
{
    DIR *dir = opendir(CARD);
    size_t tail = strlen(ending);
    int count = 0;
    // A full card mustn't hold up the keys.
    for (int seen = 0; dir && count < max && seen < 5000; ++seen) {
        const struct dirent *file = readdir(dir);
        if (!file) break;
        size_t n = strlen(file->d_name);
        if (*file->d_name == '.' || n <= tail || n >= CARD_NAME || strcasecmp(file->d_name + n - tail, ending)) continue;
        memcpy(names[count++], file->d_name, n + 1);
    }
    if (dir) closedir(dir);
    qsort(names, (size_t)count, CARD_NAME, by_name);
    return count;
}

int card_load(const char *name, char *text, int size)
{
    char path[sizeof CARD + CARD_NAME];
    if (strchr(name, '/') || snprintf(path, sizeof path, CARD "/%s", name) >= (int)sizeof path) return -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK), n = -1;
    struct stat info;
    if (fd < 0) return -1;
    if (!fstat(fd, &info) && S_ISREG(info.st_mode) && info.st_size < size && read_all(fd, text, info.st_size))
        text[n = (int)info.st_size] = 0;
    close(fd);
    return n;
}

// --- Clock ---

static const int64_t FIRST = 1767225600000; // 2026. Earlier means it was never set.
static int64_t shown; // What clock_show() gave, as the distance to monotonic time.

static int64_t read_clock(clockid_t id)
{
    struct timespec t;
    clock_gettime(id, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int64_t wall_clock(int64_t now)
{
    int64_t wall = now + (shown ? shown : read_clock(CLOCK_REALTIME) - read_clock(CLOCK_MONOTONIC));
    return wall < FIRST ? 0 : wall;
}

void clock_show(int64_t now, int64_t wall_ms) { shown = wall_ms ? wall_ms - now : 0; }

enum clock_state clock_state(void)
{
    struct timex t = {0};
    if (adjtimex(&t) >= 0 && !(t.status & STA_UNSYNC)) return CLOCK_EXACT;
    return read_clock(CLOCK_REALTIME) < FIRST ? CLOCK_UNSET : CLOCK_SET;
}

// The unit leaves root this one capability, CAP_SYS_TIME.
bool clock_set(int64_t wall_ms)
{
    struct timespec t = {.tv_sec = wall_ms / 1000, .tv_nsec = wall_ms % 1000 * 1000000};
    if (clock_settime(CLOCK_REALTIME, &t)) return false;
    shown = 0;
    return true;
}

// For this process only. The first call comes before any thread starts, which
// setenv needs. Later ones replace a value that's already there.
void zone_set(const char *rule, const char *name)
{
    (void)name;
    setenv("TZ", rule, 1);
    tzset();
}

// --- Random numbers ---

// Waits for the kernel if it has too little chance collected after the start. A
// kernel that can't at all would make every key a known one, so that's the end.
void random_bytes(void *out, int size)
{
    char *p = out;
    while (size > 0) {
        ssize_t n = getrandom(p, (size_t)size, 0);
        if (n < 0 && errno != EINTR) abort();
        if (n > 0) p += n, size -= (int)n;
    }
}
