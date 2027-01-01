// Exercise the exact socket and 240x320 frame path of the handset Wikipedia tool.
#define _GNU_SOURCE
#include "../../native/web/portal.h"
#include <poll.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

static uint16_t pixels[WEB_PIXELS];

int main(void)
{
    int fd = web_connect(WEB_SOCKET_PATH, "wikipedia");
    if (fd < 0) return 1;
    struct pollfd p = { .fd = fd, .events = POLLIN };
    for (int i = 0; i < 120; ++i) {
        int n = poll(&p, 1, 500);
        if (n < 0 || (n && !(p.revents & POLLIN))) break;
        if (!n) continue;
        if (web_receive(fd, pixels) != WEB_FRAME) break;
        if (portal_painted(pixels)) {
            close(fd);
            puts("OPENFLIP_WIKIPEDIA_SNAPSHOT_OK");
            // Give the single-slot client time to exit before the Wasm test.
            sleep(1);
            return 0;
        }
    }
    close(fd);
    fputs("OPENFLIP_WIKIPEDIA_SNAPSHOT_FAIL\n", stderr);
    return 1;
}
