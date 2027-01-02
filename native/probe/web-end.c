/* Only for RAM test images. systemd starts this once a browser host is gone, so
 * that it can't hold up the next one. The computer's log gets the reason:
 * OPENFLIP_WEB_END result code status */
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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
    int out = open("/dev/ttyGS0", O_WRONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (out < 0) out = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (out < 0) return 0;
    dprintf(out, "OPENFLIP_WEB_END %s %s %s\n", word("MONITOR_SERVICE_RESULT"), word("MONITOR_EXIT_CODE"),
            word("MONITOR_EXIT_STATUS"));
    close(out);
    return 0;
}
