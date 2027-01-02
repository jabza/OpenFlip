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
// The time is made of the same letters. A head that reaches one of its places
// charges the letter there, which glows and fades until the next head comes.
// Every strip starts at the very top, whatever its length and speed.
enum { RAIN_MS = 66, COLS = 40, ROWS = 32, CELL_W = 6, CELL_H = 8, SIGNS = COUNT(rain_marks) };
enum { DIGIT_H = 12, STRIPS = 4, LIGHTS = 512, FOREVER = INT32_MAX };
enum { FULL = 256, HEAD = 333, FLASH = 410, BLOOM = 154 }; // Light. FULL is a bright letter.

static struct cell { int light, lit; uint8_t sign; bool clock; } cells[COLS][ROWS];
static struct strip { int head, length, green, peak, period, due; bool writes; } strips[COLS][STRIPS];
// When the next strip comes, and when one last wrote a part of the time.
static struct column { int next, lit; } columns[COLS];
static uint16_t rain_light[LIGHTS];
static uint32_t seed = 0x2545F491, rain_at;
static char rain_time[6], rain_shown[6];
static bool raining;
static int rain_ms, next_shower;

enum { NO_PART = -1, STEP = 92, DIM = 205, LIT = 230 };
// A letter is as dim as the rain after LIFE_MS. A shower takes 3 to 7 columns of
// the time, those that were written the longest ago.
enum { LIFE_MS = 3600, GHOST = 60, EVERY_MS = 800, NARROW = 3, WIDE = 7 };

static int random_below(int n)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return (int)((seed >> 8) % (uint32_t)n);
}

static void mix_light(void)
{
    static const int key[][4] = {
        {0,0,0,0}, {18,0,24,6}, {51,6,66,16}, {102,24,112,26}, {141,48,146,38},
        {192,84,198,68}, {256,150,255,124}, {333,222,255,206}, {LIGHTS,240,255,232}
    };
    for (int i = 0, k = 0; i < LIGHTS; ++i) {
        if (i > key[k+1][0]) ++k;
        int part[3], span = key[k+1][0] - key[k][0];
        for (int j = 0; j < 3; ++j) part[j] = key[k][j+1] + (key[k+1][j+1] - key[k][j+1]) * (i - key[k][0]) / span;
        rain_light[i] = (uint16_t)(part[0] >> 3 << 11 | part[1] >> 2 << 5 | part[2] >> 3);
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

static struct strip *start_strip(int col)
{
    for (int i = 0; i < STRIPS; ++i) {
        struct strip *s = &strips[col][i];
        if (s->length) continue;
        int length = 16 + random_below(17);
        *s = (struct strip){ .head = -1, .length = length, .green = 4 + random_below((random_below(4) ? 16 : length) - 3),
                             .peak = 205 + random_below(4) * 17, .period = STEP + random_below(50) };
        s->due = rain_ms + s->period;
        return s;
    }
    return NULL;
}

// Of a strip, this far behind its head.
static int light_at(int behind, int peak, int green)
{
    static const int neck[] = {HEAD, 205, 159, 128, 108};
    if (behind < COUNT(neck)) return neck[behind] * peak / FULL;
    int body = behind - COUNT(neck) + 1;
    return body < green ? 87 - 74 * body / green : 8;
}

static int shade(const struct cell *c)
{
    static const int key[][2] = { {0,300}, {300,236}, {700,150}, {1000,80}, {1200,GHOST} };
    int age = rain_ms - c->lit;
    if (age < 2*RAIN_MS) return FLASH;
    int at = age * 1000 / LIFE_MS, k = 0;
    while (k < COUNT(key) - 2 && at > key[k+1][0]) ++k;
    if (at > 1200) at = 1200;
    return key[k][1] + (key[k+1][1] - key[k][1]) * (at - key[k][0]) / (key[k+1][0] - key[k][0]) + c->sign * 5 % 24 - 12;
}

static void run_down(int col, int top)
{
    struct cell *c = cells[col];
    for (int row = 0; row < ROWS; ++row) c[row].light = 0;
    for (int i = 0; i < STRIPS; ++i) {
        struct strip *s = &strips[col][i];
        if (!s->length) continue;
        if (rain_ms >= s->due) {
            s->due += s->period;
            if (++s->head < ROWS) {
                struct cell *at = &c[s->head];
                at->sign = (uint8_t)random_below(SIGNS);
                at->clock = s->writes && in_clock(col, s->head - top);
                at->lit = rain_ms;
            }
        }
        for (int behind = 0; behind < s->length; ++behind) {
            int row = s->head - behind;
            if (row < 0 || row >= ROWS) continue;
            int light = light_at(behind, s->peak, s->green);
            if (c[row].light < light) c[row].light = light;
        }
        if (s->head - s->length >= ROWS) s->length = 0;
    }
    int other = random_below(ROWS * 8);
    if (other < ROWS && !c[other].clock) c[other].sign = (uint8_t)random_below(SIGNS);
}

// Rain over the part of the time that has stood the longest writes it again.
static void shower(void)
{
    int from = 0, to = 0, oldest = -1;
    for (int i = 0; i < 40; ++i) {
        int w = NARROW + random_below(WIDE - NARROW + 1), x = 2 + random_below(36 - w), n = 0, sum = 0;
        for (int col = x; col < x + w; ++col) {
            if (part_of(col) == NO_PART) continue;
            ++n;
            sum += rain_ms - columns[col].lit;
        }
        if (n < 3 || sum / n <= oldest) continue;
        oldest = sum / n;
        from = x;
        to = x + w;
    }
    for (int col = from; col < to; ++col) {
        if (part_of(col) == NO_PART) continue;
        columns[col].next = rain_ms + random_below(800);
        columns[col].lit = rain_ms + 1600; // When it gets there
    }
    next_shower = rain_ms + EVERY_MS * 3/4 + random_below(EVERY_MS / 2);
}

static void rain_step(int top)
{
    rain_ms += RAIN_MS;
    if (strcmp(rain_shown, rain_time)) {
        // Rain writes the new minute over the old one.
        for (int col = 0; col < COLS; ++col) {
            int part = part_of(col);
            if (part == NO_PART || rain_shown[part] == rain_time[part]) continue;
            columns[col].next = rain_ms + random_below(700);
            columns[col].lit = rain_ms + 1600 - random_below(2500);
        }
        memcpy(rain_shown, rain_time, sizeof rain_shown);
    }
    if (rain_ms >= next_shower) shower();
    for (int col = 0; col < COLS; ++col) {
        struct column *k = &columns[col];
        struct strip *s = rain_ms >= k->next ? start_strip(col) : NULL;
        if (s && part_of(col) != NO_PART && *rain_time) {
            s->writes = true;
            s->length = s->green = 9 + random_below(9);
            s->period = RAIN_MS + random_below(12);
            k->next = FOREVER;
        } else if (s) k->next = rain_ms + 2500 + random_below(15000);
        run_down(col, top);
    }
}

static void begin_rain(int top)
{
    mix_light();
    memset(cells, 0, sizeof cells);
    memset(strips, 0, sizeof strips);
    memset(rain_shown, 0, sizeof rain_shown);
    rain_ms = 0;
    for (int col = 0; col < COLS; ++col) {
        columns[col] = (struct column){ .next = random_below(part_of(col) == NO_PART ? 9000 : 500), .lit = -random_below(4000) };
        for (int row = 0; row < ROWS; ++row) cells[col][row].sign = (uint8_t)random_below(SIGNS);
    }
    next_shower = 2400;
    memcpy(rain_shown, rain_time, sizeof rain_shown);
    for (int i = 0; i < 120; ++i) rain_step(top); // It has rained for a while
    raining = true;
}

// What a cell shows, and how much of it glows around the letter.
static int shine(int col, int row, int top, int *glow)
{
    const struct cell *c = &cells[col][row];
    int light = c->light * (c->light >= FULL ? LIT : DIM) / 256;
    *glow = c->light >= FULL ? LIT : 0;
    // The rain steps back beside the time.
    if (!c->clock && row >= top - 1 && row <= top + DIGIT_H && c->light < FULL) light = light * (light < 128 ? 6 : 8) / 13;
    int own = c->clock ? shade(c) : 0;
    return own > light ? *glow = own : light;
}

static void draw_rain(uint16_t *frame, int y0, int rows, int top)
{
    static uint8_t sign[COLS][ROWS];
    static int16_t light[COLS][ROWS], lamp[COLS+2][ROWS+2], glow[COLS+2][ROWS+2];
    for (int col = 0; col < COLS; ++col)
        for (int row = 0; row < rows; ++row) {
            int g;
            light[col][row] = (int16_t)shine(col, row, top, &g);
            sign[col][row] = cells[col][row].sign;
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
                if (bits & (16U >> x)) i += light[col][row];
                to[x] = rain_light[i < LIGHTS ? i : LIGHTS - 1];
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
