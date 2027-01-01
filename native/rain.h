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


// Five columns in the low bits of seven rows, and seven columns in twelve.
static const uint8_t rain_marks[][7] = {
    {31,1,10,4,4,4,8}, {2,2,4,12,20,4,4}, {4,31,17,1,2,4,8}, {0,31,4,4,4,4,31}, {2,31,2,6,10,18,6},
    {8,31,9,9,9,17,2}, {4,4,31,4,31,4,4}, {4,7,9,17,2,4,8}, {8,15,18,2,2,4,8}, {14,17,19,21,25,17,14},
    {4,12,4,4,4,4,14}, {0,10,31,10,31,10,0}, {4,4,31,4,4,8,16}, {0,14,0,0,0,31,0}, {0,10,10,10,17,17,17},
    {18,18,18,18,2,4,8}, {16,16,16,17,18,20,24}, {0,31,1,1,1,31,0}, {31,1,1,15,1,1,31}, {10,31,10,10,2,4,8},
    {16,17,30,16,16,16,15}, {31,8,31,8,8,7,0}, {14,0,31,1,1,2,12}, {31,17,17,1,1,2,12}, {17,17,9,1,2,4,8},
    {21,21,21,1,1,2,12}, {14,0,31,4,4,4,8}, {8,8,8,12,10,8,8}, {8,31,9,10,8,4,4}, {0,31,17,17,17,31,0},
    {1,1,2,2,4,8,16}, {14,17,1,6,8,16,31}, {31,2,4,2,1,17,14}, {31,1,2,4,8,8,8},
};
static const uint8_t rain_digits[][12] = {
    {62,127,99,99,99,99,99,99,99,99,127,62},
    {12,28,60,12,12,12,12,12,12,12,63,63},
    {62,127,99,3,3,7,30,56,112,96,127,127},
    {62,127,99,3,3,30,30,3,3,99,127,62},
    {6,14,30,54,102,102,127,127,6,6,6,6},
    {127,127,96,96,126,127,3,3,3,99,127,62},
    {62,127,96,96,126,127,99,99,99,99,127,62},
    {127,127,3,6,6,12,12,24,24,24,24,24},
    {62,127,99,99,99,62,62,99,99,99,127,62},
    {62,127,99,99,99,127,63,3,3,3,127,62},
};

// Letters stand still and light runs down them, as in the film: a nearly white
// head, a bright neck and a long dim body, one strip close behind the other.
// A head that crosses the time charges its letters. They glow and dim. Piece by
// piece, all across the digits, they let go and run down as strips of their own.
enum { RAIN_MS = 66, COLS = 40, ROWS = 32, CELL_W = 6, CELL_H = 8, SIGNS = COUNT(rain_marks) };
enum { DIGIT_H = 12, TEARS = 12, ROW = 256, LIGHTS = 512, FOREVER = INT32_MAX };
enum { FULL = 256, HEAD = 333, FLASH = 410, TEAR = 320, BLOOM = 154 }; // Light. FULL is a bright letter.

static struct stream { int age, length, span, green, peak, period, due; } streams[COLS];
static struct cell {
    int rain, tear;             // Light of what runs through it
    int lit, leave;             // When a letter was charged, and when it lets go
    uint8_t sign, tear_sign;
    bool clock;
} cells[COLS][ROWS];
static struct tear { int y, speed; } tears[COLS][TEARS]; // In 1/256 rows, speed 0 is free
static uint16_t rain_light[2][LIGHTS]; // Of the rain, and of the time
static uint32_t seed = 0x2545F491, rain_at;
static char rain_time[6], rain_shown[6];
static bool raining;
static int rain_ms, next_cue, cue;

// How the time leaves: in short lines, in lines as tall as a digit, in lines
// and crumbs, or in rows across all digits.
enum { LINES, TALL, MIXED, ACROSS, NO_PART = -1 };
static int rain_way = LINES, rain_tint; // Green, gold or ice

static int random_below(int n)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return (int)((seed >> 8) % (uint32_t)n);
}

static void mix_light(void)
{
    static const int keys[][9][4] = {
        {{0,0,0,0}, {18,0,24,6}, {51,6,66,16}, {102,24,112,26}, {141,48,146,38}, {192,84,198,68}, {256,150,255,124}, {333,222,255,206}, {LIGHTS,240,255,232}},
        {{0,0,0,0}, {18,16,24,0}, {51,46,62,4}, {102,92,112,10}, {141,134,150,20}, {192,186,200,36}, {256,238,244,92}, {333,255,252,190}, {LIGHTS,255,255,226}},
        {{0,0,0,0}, {18,0,24,18}, {51,2,64,50}, {102,10,112,90}, {141,22,150,124}, {192,52,204,174}, {256,132,255,228}, {333,214,255,246}, {LIGHTS,238,255,252}},
    };
    for (int of = 0; of < 2; ++of) {
        const int (*key)[4] = keys[of ? rain_tint : 0];
        for (int i = 0, k = 0; i < LIGHTS; ++i) {
            if (i > key[k+1][0]) ++k;
            int part[3], span = key[k+1][0] - key[k][0];
            for (int j = 0; j < 3; ++j)
                part[j] = key[k][j+1] + (key[k+1][j+1] - key[k][j+1]) * (i - key[k][0]) / span;
            rain_light[of][i] = (uint16_t)(part[0] >> 3 << 11 | part[1] >> 2 << 5 | part[2] >> 3);
        }
    }
}

// The character of rain_time that a column shows.
static int part_of(int col)
{
    static const int8_t first[] = {2, 10, 18, 22, 30}, wide[] = {7, 7, 2, 7, 7};
    for (int i = 0; i < 5; ++i)
        if (col >= first[i] && col < first[i] + wide[i]) return i;
    return NO_PART;
}

static bool in_clock(int col, int y)
{
    static const int8_t first[] = {2, 10, 18, 22, 30};
    int part = part_of(col);
    if (part < 0 || y < 0 || y >= DIGIT_H || !rain_time[0]) return false;
    if (part == 2) return y == 3 || y == 4 || y == 7 || y == 8;
    int digit = rain_time[part] - '0';
    return digit >= 0 && digit <= 9 && rain_digits[digit][y] & (64 >> (col - first[part]));
}

static void start_stream(struct stream *s)
{
    static const uint8_t gaps[] = {0,0,0,0,0,1,1,1,1,1,1,1,2,2,3,6};
    s->length = 16 + random_below(17);
    s->span = s->length + gaps[random_below(COUNT(gaps))];
    int green = 4 + random_below((random_below(4) ? 16 : s->length) - 3);
    s->green = green * 9/8;
    s->peak = 205 + random_below(4) * 17;
    s->age = 0;
}

static int feed(struct stream *s)
{
    static const int neck[] = {HEAD, 205, 159, 128, 108};
    if (s->age >= s->span) start_stream(s);
    int age = s->age++;
    if (age >= s->length) return 0;
    if (age < COUNT(neck)) return neck[age] * s->peak / FULL;
    int body = age - COUNT(neck) + 1;
    return body < s->green ? 87 - 74 * body / s->green : 8;
}

static void flow(int col, int top)
{
    struct stream *s = &streams[col];
    if (rain_ms < s->due) return;
    s->due += s->period;
    if (s->due < rain_ms) s->due = rain_ms + s->period;
    struct cell *c = cells[col];
    for (int row = ROWS - 1; row > 0; --row) c[row].rain = c[row-1].rain;
    c[0].rain = feed(s);
    if (s->age == 1) s->period = 57 + random_below(41);
    for (int row = 0; row < ROWS; ++row) {
        if (c[row].rain < FULL) continue;
        c[row].sign = (uint8_t)random_below(SIGNS);
        if (!in_clock(col, row - top) || c[row].tear > 77) continue;
        c[row].clock = true;
        c[row].lit = rain_ms;
        c[row].leave = FOREVER;
    }
    int other = random_below(ROWS * 5);
    if (other < ROWS && !c[other].clock) c[other].sign = (uint8_t)random_below(SIGNS);
}

// A new strip starts in this column, so that its part of the time is written
// again soon.
static void write_column(int col, int wait)
{
    streams[col].age = streams[col].span;
    streams[col].due = rain_ms + wait;
    streams[col].period = 62 + random_below(14);
}

static void loosen(int col, int row, int wait)
{
    struct cell *c = &cells[col][row];
    if (c->clock && c->leave > rain_ms + wait) c->leave = rain_ms + wait;
}

// The letter of the time whose light is oldest, out of a few. Its neighbours
// at the sides are still there, so that no stroke is lost as a whole.
static bool oldest_letter(int top, int *at, int *height)
{
    int oldest = -1;
    for (int i = 0; i < 32; ++i) {
        int col = random_below(COLS), row = top + random_below(DIGIT_H);
        const struct cell *c = &cells[col][row];
        if (!c->clock || c->leave != FOREVER || rain_ms - c->lit <= oldest) continue;
        bool alone = false;
        for (int side = -1; side <= 1; side += 2)
            if (in_clock(col + side, row - top) && (!c[side*ROWS].clock || c[side*ROWS].leave != FOREVER)) alone = true;
        if (alone) continue;
        oldest = rain_ms - c->lit;
        *at = col;
        *height = row;
    }
    return oldest >= 0;
}

// The lowest letter goes first and the others follow it.
static void drop_line(int col, int from, int to, int top, int pace)
{
    if (col < 0 || col >= COLS) return;
    for (int row = to; row >= from; --row)
        if (row >= top && row < top + DIGIT_H) loosen(col, row, (to - row) * pace);
    write_column(col, 500 + random_below(400));
}

static void drop_crumb(int col, int row, int top)
{
    for (int side = -1; side <= 1; ++side) {
        int reach = side ? random_below(2) : 1 + random_below(2);
        drop_line(col + side, row - reach, row + reach, top, 50);
    }
}

static void drop_row(int row)
{
    for (int col = 0; col < COLS; ++col) {
        if (part_of(col) == NO_PART) continue;
        loosen(col, row, col * 11 + random_below(60));
        if (random_below(2)) write_column(col, 300 + random_below(500));
    }
}

static void let_go(int col)
{
    struct cell *c = cells[col];
    for (int row = ROWS - 1; row >= 0; --row) {
        c[row].tear = c[row].tear * (c[row].tear > 154 ? 205 : 222) / 256;
        if (!c[row].clock || rain_ms < c[row].leave) continue;
        c[row].clock = false;
        c[row].tear = TEAR;
        c[row].tear_sign = c[row].sign;
        for (int i = 0; i < TEARS; ++i)
            if (!tears[col][i].speed) {
                tears[col][i] = (struct tear){ .y = row * ROW, .speed = 42 };
                break;
            }
    }
}

static void run_down(int col, int top)
{
    for (int i = 0; i < TEARS; ++i) {
        struct tear *t = &tears[col][i];
        if (!t->speed) continue;
        int from = t->y / ROW;
        t->speed = t->speed < 376 ? t->speed + 29 : 405;
        t->y += t->speed;
        for (int row = from + 1; row <= t->y / ROW && row < ROWS; ++row) {
            struct cell *c = &cells[col][row];
            if (c->clock && in_clock(col, row - top)) c->lit = rain_ms; // Charged once more
            else if (c->clock) c->leave = 0;
            else {
                c->tear = TEAR;
                c->tear_sign = (uint8_t)random_below(SIGNS);
            }
        }
        if (t->y >= ROWS * ROW) t->speed = 0;
    }
}

static void rain_step(int top)
{
    rain_ms += RAIN_MS;
    if (strcmp(rain_shown, rain_time)) {
        // The old minute runs away, and rain writes the new one.
        for (int col = 0; col < COLS; ++col) {
            int part = part_of(col);
            if (part == NO_PART || rain_shown[part] == rain_time[part]) continue;
            for (int row = 0; row < ROWS; ++row)
                if (!in_clock(col, row - top)) loosen(col, row, random_below(200));
            write_column(col, random_below(300));
        }
        memcpy(rain_shown, rain_time, sizeof rain_shown);
    }
    if (rain_ms >= next_cue) {
        static const int every[] = {130, 260, 130, 790};
        next_cue = rain_ms + every[rain_way];
        int col, row, kind = random_below(4);
        if (rain_way == ACROSS) drop_row(top + DIGIT_H - 1 - cue*5 % DIGIT_H);
        else if (!oldest_letter(top, &col, &row)) kind = 0;
        else if (rain_way == TALL) drop_line(col, top, top + DIGIT_H - 1, top, 66);
        else if (rain_way == LINES || kind > 1) drop_line(col, row - 1 - random_below(2), row + 1 + random_below(2), top, 50);
        else if (kind) drop_crumb(col, row, top);
        else drop_line(col, row, row, top, 0);
        ++cue;
    }
    for (int col = 0; col < COLS; ++col) {
        flow(col, top);
        let_go(col);
        run_down(col, top);
    }
}

static void begin_rain(int top)
{
    mix_light();
    memset(cells, 0, sizeof cells);
    memset(tears, 0, sizeof tears);
    rain_ms = cue = 0;
    next_cue = FOREVER;
    // It has rained for a while, and a shower is about to write the time.
    char time[sizeof rain_time];
    memcpy(time, rain_time, sizeof time);
    memset(rain_time, 0, sizeof rain_time);
    memset(rain_shown, 0, sizeof rain_shown);
    for (int col = 0; col < COLS; ++col) {
        struct stream *s = &streams[col];
        start_stream(s);
        s->age = random_below(s->span);
        s->period = 57 + random_below(41);
        s->due = random_below(s->period);
        for (int row = ROWS - 1; row >= 0; --row) cells[col][row] = (struct cell){ .rain = feed(s), .sign = (uint8_t)random_below(SIGNS) };
    }
    memcpy(rain_time, time, sizeof time);
    for (int i = 0; i < 6; ++i) rain_step(top);
    next_cue = rain_ms + 2600;
    raining = true;
}

// What a cell shows, and how much of it glows around the letter.
static int shine(int col, int row, int top, int *sign, int *glow, bool *time)
{
    const struct cell *c = &cells[col][row];
    int light = c->rain;
    *sign = c->sign;
    *glow = light > FULL ? 218 : 0;
    *time = c->clock;
    // The rain steps back beside the time.
    if (row >= top - 1 && row <= top + DIGIT_H && light < FULL) light = light * (light < 128 ? 5 : 8) / 13;
    if (c->tear > light) {
        light = c->tear;
        *sign = c->tear_sign;
        *glow = light > 179 ? 205 : 0;
        *time = true;
    }
    if (c->clock) {
        int age = rain_ms - c->lit;
        light = age < 2*RAIN_MS ? FLASH : 282 - 100 * (age < 5000 ? age : 5000) / 5000;
        *sign = c->sign;
        *glow = light;
    }
    return light;
}

static void draw_rain(uint16_t *frame, int y0, int rows, int top)
{
    static uint8_t sign[COLS][ROWS];
    static bool time[COLS][ROWS];
    static int16_t light[COLS][ROWS], lamp[COLS+2][ROWS+2], glow[COLS+2][ROWS+2];
    for (int col = 0; col < COLS; ++col)
        for (int row = 0; row < rows; ++row) {
            int s, g;
            light[col][row] = (int16_t)shine(col, row, top, &s, &g, &time[col][row]);
            sign[col][row] = (uint8_t)s;
            lamp[col+1][row+1] = (int16_t)(g > BLOOM ? g - BLOOM : 0);
        }
    for (int row = rows; row <= ROWS; ++row)
        for (int col = 0; col < COLS + 2; ++col) lamp[col][row+1] = glow[col][row+1] = 0;
    for (int col = 1; col <= COLS; ++col)
        for (int row = 1; row <= rows; ++row) {
            int near = lamp[col-1][row] + lamp[col+1][row] + lamp[col][row-1] + lamp[col][row+1];
            int far = lamp[col-1][row-1] + lamp[col+1][row-1] + lamp[col-1][row+1] + lamp[col+1][row+1];
            glow[col][row] = (int16_t)((lamp[col][row]*49 + near*17 + far*9) / 256);
        }
    for (int y = 0; y < rows * CELL_H; ++y) {
        uint16_t *to = frame + (y0 + y) * 240;
        int row = y / CELL_H, line = y % CELL_H;
        // Between the middles of four cells, so that the glow has no edges.
        int v = 2*line + 1 - CELL_H, other = v < 0 ? row : row + 2, far = v < 0 ? -v : v;
        int soft[COLS+2];
        for (int col = 0; col < COLS + 2; ++col)
            soft[col] = glow[col][row+1] * (2*CELL_H - far) + glow[col][other] * far;
        for (int col = 0; col < COLS; ++col, to += CELL_W) {
            unsigned bits = line < 7 && light[col][row] ? rain_marks[sign[col][row]][line] : 0;
            int here = soft[col+1], left = soft[col], right = soft[col+2];
            if (!(bits | (unsigned)here | (unsigned)left | (unsigned)right)) {
                memset(to, 0, CELL_W * sizeof *to);
                continue;
            }
            for (int x = 0; x < CELL_W; ++x) {
                int u = 2*x + 1 - CELL_W, away = u < 0 ? -u : u;
                int i = (here * (2*CELL_W - away) + (u < 0 ? left : right) * away) / (4*CELL_W*CELL_H);
                bool ink = bits & (16U >> x);
                if (ink) i += light[col][row];
                to[x] = rain_light[!ink || time[col][row]][i < LIGHTS ? i : LIGHTS - 1];
            }
        }
    }
}

static void rain(uint16_t *frame, uint32_t now, bool cover)
{
    int rows = cover ? 30 : ROWS, top = cover ? 9 : 10;
    if (!raining) {
        seed = (seed ^ now) | 1;
        begin_rain(top);
        rain_at = now;
    }
    int steps = (int)(now - rain_at + RAIN_MS/2) / RAIN_MS;
    rain_at += (uint32_t)steps * RAIN_MS;
    for (int i = steps < 64 ? steps : 64; i > 0; --i) rain_step(top);
    draw_rain(frame, cover ? 0 : 30, rows, top);
}
