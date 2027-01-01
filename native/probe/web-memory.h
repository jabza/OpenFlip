#ifndef OPENFLIP_WEB_MEMORY_H
#define OPENFLIP_WEB_MEMORY_H

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef WEB_MEMORY_SLICE
#define WEB_MEMORY_SLICE "/sys/fs/cgroup/system.slice"
#endif
#ifndef WEB_MEMORY_INFO
#define WEB_MEMORY_INFO "/proc/meminfo"
#endif

// The socket permits one activation. During teardown two directories may
// briefly coexist. Never mix their counters or count a child cgroup twice.
static inline int web_memory_group(void)
{
    DIR *slice = opendir(WEB_MEMORY_SLICE);
    if (!slice) return -1;
    const char prefix[] = "openflip-web@", suffix[] = ".service";
    int group = -1;
    struct dirent *entry;
    while ((entry = readdir(slice))) {
        const char *name = entry->d_name;
        size_t length = strlen(name);
        if (length <= sizeof prefix + sizeof suffix - 2 ||
            strncmp(name, prefix, sizeof prefix - 1) ||
            strcmp(name + length - (sizeof suffix - 1), suffix)) continue;
        int fd = openat(dirfd(slice), name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) continue;
        if (group >= 0) {
            close(group);
            close(fd);
            group = -1;
            break;
        }
        group = fd;
    }
    closedir(slice);
    return group;
}

static inline void web_memory_read(int dir, const char *name, char *data, size_t size)
{
    int fd = openat(dir, name, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
    ssize_t n = fd < 0 ? -1 : read(fd, data, size - 1);
    if (fd >= 0) close(fd);
    data[n > 0 && !memchr(data, 0, n) ? n : 0] = 0;
}

static inline long long web_memory_value(const char *data, const char *field, const char *unit)
{
    size_t length = strlen(field);
    for (const char *row = data, *end; (end = strchr(row, '\n')); row = end + 1) {
        if (strncmp(row, field, length)) continue;
        const char *p = row + length;
        if (length && *p != ' ' && *p != '\t') continue;
        p += strspn(p, " \t");
        if (*p < '0' || *p > '9') return -1;
        char *tail;
        errno = 0;
        long long value = strtoll(p, &tail, 10);
        if (errno || (size_t)(end - tail) != strlen(unit) || strncmp(tail, unit, strlen(unit))) return -1;
        return value;
    }
    return -1;
}

static inline long long web_memory_kib(int group, const char *name)
{
    char data[64];
    web_memory_read(group, name, data, sizeof data);
    long long bytes = web_memory_value(data, "", "");
    return bytes < 0 ? -1 : bytes / 1024;
}

// Called at the shell's normal report interval. No waiting for service startup.
static inline void web_memory_report(char line[128])
{
    long long current = -1, peak = -1, high = -1, kills = -1;
    char data[4096];
    int group = web_memory_group();
    if (group >= 0) {
        current = web_memory_kib(group, "memory.current");
        peak = web_memory_kib(group, "memory.peak");
        web_memory_read(group, "memory.events", data, sizeof data);
        high = web_memory_value(data, "high", "");
        kills = web_memory_value(data, "oom_kill", "");
        close(group);
    }
    web_memory_read(AT_FDCWD, WEB_MEMORY_INFO, data, sizeof data);
    long long available = web_memory_value(data, "MemAvailable:", " kB");
    snprintf(line, 128, "OPENFLIP_MEMORY %lld %lld %lld %lld %lld\n",
             current, peak, available, high, kills);
}

#endif
