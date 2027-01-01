// SPDX-License-Identifier: GPL-3.0-only
// Original screensaver and glyph handling (c) 2026 Joeri Van Dooren ON6URE / Guru-RF.
// Adapted from OX62 src/display/rain.cpp and rain.hpp at 3b4d007a1bf6581cf9e73df77cc028ddcd6c09ac.
// OpenFlip uses a 30 x 26 grid, a time mask, the original OpenFlip symbols and direct RGB565 output.
// See simulator/GPL-3.0.txt.
#ifndef OPENFLIP_RAIN_H
#define OPENFLIP_RAIN_H
#include <stdbool.h>
#include <stdint.h>

enum { RAIN_MS = 66, COLS = 30, ROWS = 26, SIGNS = COUNT(rain_marks) };

struct drop {
    int head, length, span;
    uint32_t period, due;
    uint8_t letter[ROWS];
};

static struct drop drops[COLS];
static uint32_t seed = 0x2545F491;
static char rain_time[6];
static bool raining;
static bool falling;

static uint32_t random_below(uint32_t n)
{
    if (!seed) seed = 0x1D872B41;
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}

// Each column is a train of letters and gaps already in flight at wake.
// The head is a phase, so going off screen never empties the entire grid.
static void begin_rain(uint32_t now)
{
    seed ^= now;
    for (int i = 0; i < COLS; i++) {
        struct drop *d = &drops[i];
        d->length = 16 + random_below(3);
        d->span = d->length + 2 + random_below(3);
        d->head = random_below(d->span);
        d->period = 103 + random_below(52);
        d->due = now + random_below(d->period);
        for (int j = 0; j < ROWS; j++) d->letter[j] = random_below(SIGNS);
    }
    raining = true;
}

static void advance_drop(struct drop *d, uint32_t now)
{
    if ((int32_t)(now - d->due) < 0) return;
    // Both motions use the same random draws, regardless of the test keys.
    d->head = (d->head + 1) % d->span;
    uint8_t next = random_below(SIGNS);
    if (falling) {
        memmove(d->letter + 1, d->letter, ROWS - 1);
        d->letter[0] = next;
    } else {
        for (int row = d->head; row < ROWS; row += d->span) d->letter[row] = next;
    }
    // Occasionally turn one sign midstream. Keep the head easy to follow.
    if (!random_below(6)) {
        int row = (d->head + d->span - 2 - (int)random_below(d->length-3)) % d->span;
        d->letter[row] = (d->letter[row] + 1 + random_below(SIGNS-1)) % SIGNS;
    }
    // Never fast-forward through a stall.
    d->due += d->period;
    if ((int32_t)(now - d->due) >= 0) d->due = now + d->period;
}

// Each bit only chooses a colour. It cannot create, move or widen any glyph.
static bool time_highlight(int col, int y)
{
    if (!rain_time[0] || y < 0 || y >= 7) return false;
    if (col == 14 || col == 15) return y == 2 || y == 4;
    int index = col < 8 ? 0 : col < 14 ? 1 : col < 23 ? 3 : 4;
    int x = col - (index == 0 ? 2 : index == 1 ? 8 : index == 3 ? 17 : 23);
    int digit = rain_time[index] - '0';
    return x >= 0 && x < 5 && digit >= 0 && digit <= 9 && (rain_digits[digit][y] & (16 >> x));
}

static void rain(uint16_t *frame, uint32_t now, bool cover)
{
    if (!raining) begin_rain(now);
    int rows = cover ? 20 : ROWS;
    int y0 = cover ? 30 : 28;
    int date_y = y0 + (cover ? rows - 3 : rows)*10;
    for (int y = y0; y < y0 + rows*10; y++) {
        if (y < date_y || y >= date_y + 30) memset(frame+y*240, 0, 240*sizeof(*frame));
        else {
            memset(frame+y*240, 0, 64*sizeof(*frame));
            memset(frame+y*240+176, 0, 64*sizeof(*frame));
        }
    }
    for (int col = 0; col < COLS; col++) {
        struct drop *d = &drops[col];
        advance_drop(d, now);
        // Leave most of each ordinary trail in deep green. The highlight
        // gets the whole trail, and the same real gap at the end.
        int green = d->length - 4 - col%5;
        for (int row = 0; row < rows; row++) {
            if (cover && row >= rows - 3 && col >= 8 && col < 22) continue;
            int behind = (d->head + 2*d->span - row) % d->span;
            if (behind >= d->length) continue;
            int kind = behind ? 1 + 5*(behind-1)/green : 0;
            if (kind > 5) kind = 5;
            // A highlighted letter ages only when its own column moves.
            // The gap above the tail is empty, even in a clock stroke.
            if (time_highlight(col, row - (cover ? 6 : 9)))
                kind = 6 + behind*(COUNT(rain_ink)-7)/(d->length-1);
            const uint8_t *mark = rain_marks[d->letter[row]];
            for (int v = 0; v < 7; v++) {
                uint16_t *dst = frame + (y0 + row*10 + 1 + v)*240 + col*8+1;
                for (int u = 0; u < 5; u++)
                    if (mark[v] & (16 >> u)) dst[u] = rain_ink[kind];
            }
        }
    }
}
#endif
