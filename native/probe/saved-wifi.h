#ifndef OPENFLIP_SAVED_WIFI_H
#define OPENFLIP_SAVED_WIFI_H

// Only for RAM test images. The computer may hold the owner's test network, so
// that nobody has to type it for each run. It answers this question with the
// record that openflip-wifi-connect reads, or with "OPENFLIP_JOIN -". The record
// stays in memory and never goes into a report.
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

enum { SAVED_WIFI_LINE = sizeof "OPENFLIP_JOIN " + 64 + 1 + 126 + 1, SAVED_WIFI_MS = 2000 };

// The length of the record with its line end, or 0. The port is in raw mode, so
// it echoes nothing.
static inline size_t saved_wifi_ask(int port, char line[static SAVED_WIFI_LINE])
{
    static const char start[] = "OPENFLIP_JOIN ";
    size_t used = 0;
    struct timespec from, now;
    if (clock_gettime(CLOCK_MONOTONIC, &from) || dprintf(port, "OPENFLIP_WIFI_SAVED\n") < 0) return 0;
    for (;;) {
        clock_gettime(CLOCK_MONOTONIC, &now);
        long left = SAVED_WIFI_MS - (now.tv_sec - from.tv_sec) * 1000 - (now.tv_nsec - from.tv_nsec) / 1000000;
        struct pollfd peer = { .fd = port, .events = POLLIN };
        if (left <= 0 || poll(&peer, 1, (int)left) <= 0) break;
        ssize_t n = read(port, line + used, SAVED_WIFI_LINE - used);
        if (n <= 0) break;
        used += (size_t)n;
        if (line[used - 1] == '\n') {
            if (used > sizeof start + 1 && !memcmp(line, start, sizeof start - 1)) return used;
            break;
        }
        if (used == SAVED_WIFI_LINE) break;
    }
    explicit_bzero(line, SAVED_WIFI_LINE);
    tcflush(port, TCIFLUSH);
    return 0;
}

#endif
