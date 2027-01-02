/* Only for RAM test images. systemd runs this after each browser host, while the
 * group of its processes still exists, and the computer's log gets the reason:
 * OPENFLIP_WEB_END result code status peak_kib limit_hits oom_kills */
#define _POSIX_C_SOURCE 200809L
#include "web-memory.h"

static const char *word(const char *name)
{
    const char *value = getenv(name);
    if (!value || !*value || strlen(value) > 16) return "-";
    for (const char *p = value; *p; p++)
        if (!(*p == '-' || (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')))
            return "-";
    return value;
}

int main(void)
{
    char own[512] = "", path[600], events[1024] = "";
    web_memory_read(AT_FDCWD, "/proc/self/cgroup", own, sizeof own);
    long long peak = -1;
    if (!strncmp(own, "0::/", 4)) {
        own[strcspn(own, "\n")] = 0;
        snprintf(path, sizeof path, "/sys/fs/cgroup%s", own + 3);
        int group = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (group >= 0) {
            peak = web_memory_kib(group, "memory.peak");
            web_memory_read(group, "memory.events", events, sizeof events);
            close(group);
        }
    }
    int out = open("/dev/ttyGS0", O_WRONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (out < 0) out = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (out < 0) return 0;
    dprintf(out, "OPENFLIP_WEB_END %s %s %s %lld %lld %lld\n", word("SERVICE_RESULT"), word("EXIT_CODE"),
            word("EXIT_STATUS"), peak, web_memory_value(events, "max", ""), web_memory_value(events, "oom_kill", ""));
    close(out);
    return 0;
}
