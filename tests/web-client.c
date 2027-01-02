/* The shell's side of the browser, for the emulator: opens the host's own form
 * page through the socket and waits for a picture of it. tests/handset-image.py
 * puts it into an image that has a browser. */
#include "web/client.h"
#include "web/link.h"
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

int main(void)
{
    static uint16_t picture[240 * WEB_PAGE_H];
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    time_t begun = now.tv_sec;
    int fd = web_connect("/run/openflip-web.sock", "offline"), pictures = 0;
    if (fd < 0) { puts("TEST web=no socket"); return 1; }
    for (;;) {
        clock_gettime(CLOCK_MONOTONIC, &now);
        struct pollfd p = {.fd = fd, .events = POLLIN};
        if (now.tv_sec - begun > 150 || poll(&p, 1, 1000) < 0) break;
        if (!p.revents) continue;
        ssize_t n = recv(fd, picture, sizeof picture, 0);
        if (n <= 0) { printf("TEST web=ended after %d pictures, %d s\n", pictures, (int)(now.tv_sec - begun)); return 1; }
        if (n < 480 * 200) continue;               /* text */
        ++pictures;
        unsigned other = 0;
        for (ssize_t i = 1; i < n / 2; i++) other += picture[i] != picture[0];
        if (other < 500) continue;              /* still one colour */
        printf("TEST web=page after %d s\n", (int)(now.tv_sec - begun));
        fflush(stdout);
        sleep(3);
        system("echo \"TEST web_programs=$(ps | grep -cE '[b]wrap|[W]PE(Web|Network)Process')\";"
               "echo \"TEST web_memory=$(cat /sys/fs/cgroup/system.slice/openflip-web@*/memory.current)\"");
        return 0;
    }
    printf("TEST web=nothing, %d pictures\n", pictures);
    return 1;
}
