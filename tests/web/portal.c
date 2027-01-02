// Open the saved Wikipedia page as the shell opens a web tool, over the same socket.
#define _GNU_SOURCE
#include "../../native/web/portal.h"
#include <poll.h>
#include <stdio.h>
#include <unistd.h>

static uint16_t pixels[WEB_PIXELS];
static char text[WEB_TEXT_MAX];

static bool say(int fd, const char *command)
{
    return send(fd, command, strlen(command), MSG_NOSIGNAL) == (ssize_t)strlen(command);
}

int main(int argc, char **argv)
{
    int fd = web_connect(argc > 1 ? argv[1] : WEB_SOCKET_PATH, "saved");
    if (fd < 0) return 1;
    struct pollfd p = { .fd = fd, .events = POLLIN };
    for (int i = 0; i < 120; ++i) {
        int n = poll(&p, 1, 500), rows, file;
        size_t size;
        if (n < 0 || (n && !(p.revents & POLLIN))) break;
        if (!n) continue;
        enum web_read_result result = web_receive(fd, pixels, &rows, text, &size, &file);
        if (result == WEB_TEXT && *text == 'r') {
            if (!say(fd, "v" WEB_PAGE_SIZE) || !say(fd, "ohttps://www.wikipedia.org/")) break;
        } else if (result == WEB_PICTURE && rows == WEB_PAGE_H && portal_painted(pixels, rows)) {
            close(fd);
            puts("OPENFLIP_WIKIPEDIA_SNAPSHOT_OK");
            // Give the single-slot client time to exit before the Wasm test.
            sleep(1);
            return 0;
        } else if (result != WEB_TEXT && result != WEB_PICTURE) break;
    }
    close(fd);
    fputs("OPENFLIP_WIKIPEDIA_SNAPSHOT_FAIL\n", stderr);
    return 1;
}
