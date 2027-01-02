#ifndef OPENFLIP_SCREEN_COPY_H
#define OPENFLIP_SCREEN_COPY_H

// Only for RAM test images. The computer may ask for the picture that is on the
// screen, so that the tester sees it too. It accepts no other request.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

enum {
    COPY_WIDTH = 240, COPY_HEIGHT = 320,
    COPY_BYTES = COPY_WIDTH * 2,
    COPY_ROWS = 6,              // in one write, which has to fit the USB queue of 8 KiB
    COPY_LINE = COPY_BYTES / 3 * 4 + 24,
    COPY_MS = 2000              // a computer that stops reading gets no more
};
enum copy_state { COPY_LIT, COPY_DARK, COPY_COVER, COPY_CLOSED };

struct screen_copy {
    uint16_t sent[COPY_HEIGHT][COPY_WIDTH]; // what the computer has
    bool changed[COPY_HEIGHT], busy, broken;
    enum copy_state state;
    int next, rows;
    int64_t until;
};

static inline uint32_t screen_copy_sum(const struct screen_copy *c) // Adler-32
{
    const uint8_t *p = (const uint8_t *)c->sent;
    uint32_t a = 1, b = 0;
    for (size_t left = sizeof c->sent; left;) {
        size_t part = left < 5552 ? left : 5552;
        left -= part;
        while (part--) b += a += *p++;
        a %= 65521;
        b %= 65521;
    }
    return b << 16 | a;
}

// "OPENFLIP_SCREEN 0" asks for the rows that changed since the last picture,
// "OPENFLIP_SCREEN 1" for all of them. A dark screen has no new rows.
static inline bool screen_copy_ask(struct screen_copy *c, const char *line, const uint16_t *pixels,
                                   enum copy_state state, int64_t now)
{
    bool all = !strcmp(line, "OPENFLIP_SCREEN 1");
    if (c->busy || (!all && strcmp(line, "OPENFLIP_SCREEN 0"))) return false;
    all |= c->broken;
    bool lit = state == COPY_LIT || state == COPY_COVER;
    c->rows = c->next = 0;
    for (int y = 0; y < COPY_HEIGHT; y++) {
        const uint16_t *row = pixels + y * COPY_WIDTH;
        c->changed[y] = all || (lit && memcmp(c->sent[y], row, COPY_BYTES));
        if (!c->changed[y]) continue;
        if (lit) memcpy(c->sent[y], row, COPY_BYTES);
        c->rows++;
    }
    c->state = state;
    c->until = now + COPY_MS;
    c->busy = true;
    c->broken = false;
    return true;
}

static inline int screen_copy_row(char *out, int y, const uint16_t *row)
{
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const uint8_t *p = (const uint8_t *)row;
    int n = sprintf(out, "OPENFLIP_ROW %d ", y);
    for (int i = 0; i < COPY_BYTES; i += 3) {
        uint32_t three = (uint32_t)p[i] << 16 | (uint32_t)p[i + 1] << 8 | p[i + 2];
        for (int shift = 18; shift >= 0; shift -= 6) out[n++] = digits[three >> shift & 63];
    }
    out[n++] = '\n';
    return n;
}

// Sends the next rows once the queue is empty. Never waits. True while more follows.
static inline bool screen_copy_step(struct screen_copy *c, int fd, int64_t now)
{
    if (!c->busy) return false;
    int queued = 0;
    if (now >= c->until || ioctl(fd, TIOCOUTQ, &queued)) {
        c->busy = false;
        c->broken = true;
        return false;
    }
    if (queued) return true;
    char out[COPY_ROWS * COPY_LINE + 64];
    int n = 0;
    for (int i = 0; i < COPY_ROWS && c->next < COPY_HEIGHT; c->next++) {
        if (!c->changed[c->next]) continue;
        n += screen_copy_row(out + n, c->next, c->sent[c->next]);
        i++;
    }
    if (c->next == COPY_HEIGHT) {
        n += sprintf(out + n, "OPENFLIP_SCREEN %d %d %u\n", c->state, c->rows, (unsigned)screen_copy_sum(c));
        c->busy = false;
    }
    if (write(fd, out, n) != n) {
        c->busy = false;
        c->broken = true;
    }
    return c->busy;
}

#endif
