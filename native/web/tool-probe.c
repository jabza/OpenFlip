// Exercise the installed offline form through the same socket as the shell.
#define _GNU_SOURCE
#include "client.h"
#include <poll.h>
#include <stdio.h>
#include <time.h>

#ifndef OPENFLIP_TOOL_PROBE_TIMEOUT_MS
#define OPENFLIP_TOOL_PROBE_TIMEOUT_MS 60000
#endif

static uint16_t frame[WEB_PIXELS];

static int64_t milliseconds(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) return -1;
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static bool painted(uint16_t colour)
{
    // The lower margin of tests/web/host-form.html is clear of controls.
    for (int y = 280; y < 300; ++y)
        for (int x = 20; x < 220; ++x)
            if (frame[y * WEB_WIDTH + x] != colour) return false;
    return true;
}

static const char *exercise(int fd)
{
    // Highlight the number field, open it, type 19, go to the button and press it.
    // All at once: the host holds each key until the page is done with the last.
    static const enum handset_key keys[] = { HS_DOWN, HS_OK, HS_DIGIT_1, HS_DIGIT_9, HS_DOWN, HS_OK };
    static char text[WEB_TEXT_MAX];
    size_t size;
    int rows = 0, file;
    struct pollfd peer = { .fd = fd, .events = POLLIN };
    int64_t start = milliseconds();
    if (start < 0) return "clock";
    const int64_t deadline = start + OPENFLIP_TOOL_PROBE_TIMEOUT_MS;
    bool sent = false;

    for (;;) {
        int64_t now = milliseconds();
        if (now < 0) return "clock";
        if (now >= deadline) return sent ? "answer-timeout" : "initial-timeout";
        int rc = poll(&peer, 1, (int)(deadline - now));
        if (!rc || (rc < 0 && errno == EINTR)) continue;
        if (rc < 0 || !(peer.revents & POLLIN)) return "socket";
        enum web_read_result result = web_receive(fd, frame, &rows, text, &size, &file);
        if (result == WEB_WAIT) continue;
        if (result != WEB_PICTURE || rows != WEB_HEIGHT) return "frame";
        // Only the form's WebAssembly result 19 + 23 = 42 paints #008040.
        if (painted(0x0408)) return sent ? NULL : "early-answer";
        if (sent || !painted(0x1082)) continue;     // #101010
        for (size_t i = 0; i < sizeof keys / sizeof *keys; ++i)
            if (!web_send_key(fd, keys[i])) return "key";
        sent = true;
    }
}

int main(int argc, char **argv)
{
    if (argc > 2 || (argc == 2 && argv[1][0] != '/')) {
        fputs("usage: openflip-tool-probe [/absolute/socket/path]\n", stderr);
        return 2;
    }
    int fd = web_connect(argc == 2 ? argv[1] : WEB_SOCKET_PATH, "offline");
    const char *error = fd < 0 ? "connect" : exercise(fd);
    if (fd >= 0) close(fd);
    if (error) {
        fprintf(stderr, "OPENFLIP_WEB_TOOL_FAIL %s\n", error);
        return 1;
    }
    puts("OPENFLIP_WEB_TOOL_OK");
    return 0;
}
