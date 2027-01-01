// SPDX-License-Identifier: GPL-3.0-only
// Original screensaver and glyph handling (c) 2026 Joeri Van Dooren ON6URE / Guru-RF.
// Adapted from OX62 src/display/rain.cpp and rain.hpp at 3b4d007a1bf6581cf9e73df77cc028ddcd6c09ac.
// OpenFlip has its own symbols and digits, a 30 x 26 grid, RGB565 output and
// the way the light moves.
// See simulator/GPL-3.0.txt.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// Each symbol and digit has five columns in the low bits of seven rows.
static const uint8_t rain_marks[][7] = {
    {31,1,10,4,4,4,8},
    {2,2,4,12,20,4,4},
    {4,31,17,1,2,4,8},
    {0,31,4,4,4,4,31},
    {2,31,2,6,10,18,6},
    {8,31,9,9,9,17,2},
    {4,4,31,4,31,4,4},
    {4,7,9,17,2,4,8},
    {8,15,18,2,2,4,8},
    {14,17,19,21,25,17,14},
    {4,12,4,4,4,4,14},
    {0,10,31,10,31,10,0},
};
static const uint8_t rain_digits[][7] = {
    {14,27,27,27,27,27,14},
    {6,14,6,6,6,6,15},
    {30,3,3,14,24,24,31},
    {30,3,3,14,3,3,30},
    {3,7,11,19,31,3,3},
    {31,24,24,30,3,3,30},
    {14,24,24,30,27,27,14},
    {31,3,6,6,12,12,12},
    {14,27,27,14,27,27,14},
    {14,27,27,15,3,3,14},
};

// Letters never move. Light falls through them, as in the film, and that is
// all the rain there is. A drop that crosses the time charges its letters.
// They glow, dim and then let go: a tear starts slowly, speeds up and takes
// the letter's light down with it, like any other strip.
enum { RAIN_MS = 66, COLS = 30, ROWS = 26, SIGNS = COUNT(rain_marks), LIGHTS = 64 };
enum { DROPS = 5, ROW = 256, FASTEST = 372 };     // Speeds are in 1/256 rows per step
enum { DROP_FADE = 1000, TEAR_FADE = 900, FLASH = 120, HOLD = 1300, HOLD_MORE = 700 }; // ms

static struct cell {
    int age, life;          // How long it has been lit, and how long it lasts
    uint8_t peak, sign;
    bool clock;             // Charged: stays until it lets go
} cells[COLS][ROWS];
static struct drop { bool on, tear; int y, speed; uint8_t peak; } drops[COLS][DROPS];
static int next_drop[COLS];
static uint16_t rain_light[LIGHTS];
static uint32_t seed = 0x2545F491, rain_at;
static char rain_time[6];
static bool raining;

static int random_below(int n)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return (int)((seed >> 8) % (uint32_t)n);
}

// One green from black to nearly white.
static void mix_light(void)
{
    static const int key[][4] = {{0,0,0,0}, {16,0,44,12}, {32,2,112,34}, {51,20,214,70}, {63,170,255,180}};
    for (int i = 0, k = 0; i < LIGHTS; ++i) {
        if (i > key[k+1][0]) ++k;
        int part[3], span = key[k+1][0] - key[k][0];
        for (int j = 0; j < 3; ++j)
            part[j] = key[k][j+1] + (key[k+1][j+1] - key[k][j+1]) * (i - key[k][0]) / span;
        rain_light[i] = (uint16_t)(part[0] >> 3 << 11 | part[1] >> 2 << 5 | part[2] >> 3);
    }
}

static int light(const struct cell *c)
{
    if (c->age >= c->life && !c->clock) return 0;
    if (c->clock) return c->age < FLASH ? 255 : 230 - 87 * (c->age < c->life ? c->age : c->life) / c->life;
    if (c->age < RAIN_MS) return c->peak < 205 ? c->peak + 50 : 255;
    int left = 256 - 256 * c->age / c->life;
    return c->peak * left / 256 * (179 + left * 77 / 256) / 256;
}

// Whether this letter is part of the time. Two columns hold the colon.
static bool in_clock(int col, int y)
{
    if (!rain_time[0] || y < 0 || y >= 7) return false;
    if (col == 14 || col == 15) return y == 2 || y == 4;
    static const int offsets[] = {2, 8, 0, 17, 23};
    int index = col < 8 ? 0 : col < 14 ? 1 : col < 23 ? 3 : 4;
    int x = col - offsets[index], digit = rain_time[index] - '0';
    return x >= 0 && x < 5 && digit >= 0 && digit <= 9 && rain_digits[digit][y] & (16 >> x);
}

static void add_drop(int col, struct drop drop)
{
    for (int i = 0; i < DROPS; ++i)
        if (!drops[col][i].on) {
            drops[col][i] = drop;
            return;
        }
}

static void fall(struct drop *d, int col, int top)
{
    int from = d->y >> 8;
    if (d->tear && (d->speed += 22) > FASTEST) d->speed = FASTEST;
    d->y += d->speed;
    int to = d->y >> 8;
    for (int row = from + 1; row <= to && row < ROWS; ++row) {
        if (row < 0) continue;
        struct cell *c = &cells[col][row];
        bool charged = !d->tear && in_clock(col, row - top);
        int sign = d->tear && c->clock ? c->sign : random_below(SIGNS);
        *c = (struct cell){ .age = (to - row) * ROW * RAIN_MS / d->speed, .peak = d->peak, .sign = (uint8_t)sign,
                            .clock = charged, .life = charged ? HOLD + random_below(HOLD_MORE) : d->tear ? TEAR_FADE : DROP_FADE };
    }
    d->on = to < ROWS;
}

// At most one letter of a column lets go in a step: the lowest that is due.
static void let_go(int col)
{
    for (int row = ROWS - 1; row >= 0; --row) {
        struct cell *c = &cells[col][row];
        if (!c->clock || c->age < c->life || (row < ROWS - 1 && c[1].clock)) continue;
        *c = (struct cell){ .life = TEAR_FADE, .peak = 224, .sign = c->sign };
        add_drop(col, (struct drop){ .on = true, .tear = true, .y = row * ROW, .speed = 42, .peak = 224 });
        // The letter above follows it, so that a stroke leaves as one strip.
        if (row && c[-1].clock) {
            int soon = c[-1].age + RAIN_MS + random_below(RAIN_MS);
            if (c[-1].life > soon) c[-1].life = soon;
        }
        return;
    }
}

static void rain_step(int top)
{
    for (int col = 0; col < COLS; ++col) {
        if ((next_drop[col] -= RAIN_MS) < 0) {
            add_drop(col, (struct drop){ .on = true, .y = -ROW - random_below(3*ROW), .speed = 220 + random_below(152),
                                         .peak = random_below(5) ? 107 : 153 });
            next_drop[col] = 2900 + random_below(1500);
            // Columns beside the digits have nothing else to show.
            if (col < 2 || col == 7 || col == 13 || col == 16 || col == 22 || col > 27) next_drop[col] = next_drop[col] * 7/10;
        }
        for (int i = 0; i < DROPS; ++i)
            if (drops[col][i].on) fall(&drops[col][i], col, top);
        for (int row = 0; row < ROWS; ++row) {
            struct cell *c = &cells[col][row];
            c->age += RAIN_MS;
            // Some letters change while they fade. Those of the time never do.
            if (!c->clock && !random_below(50)) c->sign = (uint8_t)random_below(SIGNS);
        }
        let_go(col);
    }
}

static void rain(uint16_t *frame, uint32_t now, bool cover)
{
    int rows = cover ? 24 : ROWS, y0 = cover ? 0 : 28, top = cover ? 8 : 9;
    if (!raining) {
        mix_light();
        seed = (seed ^ now) | 1;
        memset(cells, 0, sizeof cells);
        memset(drops, 0, sizeof drops);
        // Begin in the middle of a shower that is about to cross the time.
        for (int col = 0; col < COLS; ++col) next_drop[col] = random_below(1400);
        for (int i = 0; i < 12; ++i) rain_step(top);
        rain_at = now;
        raining = true;
    }
    int steps = (int)(now - rain_at + RAIN_MS/2) / RAIN_MS;
    rain_at += (uint32_t)steps * RAIN_MS;
    for (int i = steps < 64 ? steps : 64; i > 0; --i) rain_step(top);

    memset(frame + y0*240, 0, (size_t)rows*10*240*sizeof *frame);
    for (int col = 0; col < COLS; ++col)
        for (int row = 0; row < rows; ++row) {
            const struct cell *c = &cells[col][row];
            uint16_t colour = rain_light[light(c) / 4];
            if (!colour) continue;
            uint16_t *to = frame + (y0 + row*10 + 1)*240 + col*8 + 1;
            for (int y = 0; y < 7; ++y, to += 240) {
                unsigned bits = rain_marks[c->sign][y] << 1;
                if (c->clock) bits |= bits >> 1; // Bold, inside the same cell
                for (int x = 0; x < 6; ++x)
                    if (bits & (32 >> x)) to[x] = colour;
            }
        }
}
