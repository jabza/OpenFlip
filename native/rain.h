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
// A head that reaches a dark place of the time writes its letters there. They
// fade. The block that has stood the longest decays, and then each of its
// columns runs away as a strip of its own. Its place stays dark for a while.
enum { RAIN_MS = 66, COLS = 40, ROWS = 32, CELL_W = 6, CELL_H = 8, SIGNS = COUNT(rain_marks) };
enum { DIGIT_H = 12, FALLS = 3, LIGHTS = 512, FOREVER = INT32_MAX };
enum { FULL = 256, HEAD = 333, FLASH = 410, BLOOM = 154 }; // Light. FULL is a bright letter.

static struct stream { int age, length, span, green, peak, period, due; } streams[COLS];
static struct cell {
    int rain, fall;             // Light of what runs through it
    int lit, older;             // When a letter was written, and how much older it looks
    int dying;                  // Since when it decays, or 0
    uint8_t sign;
    bool clock, dark;           // Dark: no head charges it yet
} cells[COLS][ROWS];
// The strips that the time turns into. The first row is where its letters began.
static struct fall { int head, steps, first, length, green, peak, period, due; } falls[COLS][FALLS];
// What a column of the time does next, and between which rows of the digit.
static struct plan { int fall, from, to, refill; } plans[COLS];
static uint16_t rain_light[LIGHTS];
static uint32_t seed = 0x2545F491, rain_at;
static char rain_time[6], rain_shown[6];
static bool raining;
static int rain_ms, next_fall;

enum { NO_PART = -1, GAP = 190, STEP = 92, DIM = 205, LIT = 230 };
// The time is new, fades, decays, is dark and comes back.
enum { NEW_MS = 2500, FADE_MS = 14000, DECAY_MS = 3000, LAST_LIGHT = 62, DARK_MS = 1700, EVERY_MS = 4300 };
static int patch[7][3];         // At first, parts of the time look older than others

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

static void start_stream(struct stream *s)
{
    s->length = 16 + random_below(17);
    s->span = s->length + random_below(GAP);
    int green = 4 + random_below((random_below(4) ? 16 : s->length) - 3);
    s->green = green * 9/8;
    s->peak = 205 + random_below(4) * 17;
    s->age = 0;
}

// Of a strip, this far behind its head.
static int light_at(int behind, int peak, int green)
{
    static const int neck[] = {HEAD, 205, 159, 128, 108};
    if (behind < COUNT(neck)) return neck[behind] * peak / FULL;
    int body = behind - COUNT(neck) + 1;
    return body < green ? 87 - 74 * body / green : 8;
}

static int feed(struct stream *s)
{
    if (s->age >= s->span) start_stream(s);
    int age = s->age++;
    return age < s->length ? light_at(age, s->peak, s->green) : 0;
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
    if (s->age == 1) s->period = STEP + random_below(50);
    for (int row = 0; row < ROWS; ++row) {
        if (c[row].rain < FULL) continue;
        if (!c[row].clock) c[row].sign = (uint8_t)random_below(SIGNS);
        if (!in_clock(col, row - top) || c[row].dark || c[row].clock) continue;
        c[row].clock = true;
        c[row].lit = rain_ms;
        c[row].older = rain_ms < 3000 ? patch[col / 6][(row - top) / 4] : 0;
        c[row].dying = 0;
    }
    int other = random_below(ROWS * 8);
    if (other < ROWS && !c[other].clock) c[other].sign = (uint8_t)random_below(SIGNS);
}

// A short new strip starts in this column and writes its part of the time again.
static void write_column(int col)
{
    struct stream *s = &streams[col];
    start_stream(s);
    s->length = s->green = 9 + random_below(7);
    s->span = s->length + random_below(GAP);
    s->due = rain_ms;
    s->period = 60 + random_below(8);
    for (int row = 0; row < ROWS; ++row) cells[col][row].dark = false;
}

static int age_of(const struct cell *c) { return rain_ms - c->lit + c->older; }

static int shade(const struct cell *c)
{
    if (rain_ms - c->lit < 2*RAIN_MS) return FLASH;
    // No two neighbours are quite alike.
    int age = age_of(c), light = 300 - 190 * (age < FADE_MS ? age : FADE_MS) / FADE_MS + c->sign * 5 % 32 - 16;
    if (!c->dying) return light;
    int spent = rain_ms - c->dying;
    return light + (LAST_LIGHT - light) * (spent < DECAY_MS ? spent : DECAY_MS) / DECAY_MS;
}

// The lowest letter lights up as the head of a strip, which takes the others
// along. Without all, only what the minute has no use for.
static void let_go(int col, int from, int to, int top, bool all)
{
    struct cell *c = cells[col];
    int low = -1, high = 0;
    for (int row = to; row >= from; --row) {
        if (!c[row].clock || (!all && in_clock(col, row - top))) continue;
        if (low < 0) low = row;
        high = row;
        c[row].clock = false;
    }
    for (int row = from; row <= to; ++row) if (!c[row].clock) c[row].dark = true;
    if (low < 0) return;
    for (int i = 0; i < FALLS; ++i) {
        struct fall *f = &falls[col][i];
        if (f->length) continue;
        *f = (struct fall){ .head = low, .first = high, .length = 14 + random_below(9), .green = 12 + random_below(8),
                            .peak = 222 + random_below(3) * 17, .period = STEP + random_below(50) };
        f->due = rain_ms + f->period;
        break;
    }
}

// The block whose letters have stood the longest, out of many. False if all of
// them are too new or something else already happens there.
static bool plan_fall(int top)
{
    int wide = 0, left = 0, from = 0, to = 0, oldest = NEW_MS;
    for (int i = 0; i < 48; ++i) {
        int w = 8 + random_below(4), x = 1 + random_below(COLS - w), a = random_below(5), b = a + 6 + random_below(5);
        if (b > DIGIT_H) b = DIGIT_H;
        int count = 0, sum = 0;
        for (int col = x; col < x + w; ++col) {
            if (part_of(col) == NO_PART) continue;
            if (plans[col].fall != FOREVER || plans[col].refill != FOREVER) count = -1000;
            for (int y = a; y < b; ++y)
                if (cells[col][top + y].clock) {
                    int age = age_of(&cells[col][top + y]);
                    count += age < NEW_MS ? -1000 : 1; // A new letter never falls
                    sum += age / 16;
                }
        }
        if (count < 16 || sum / count * 16 <= oldest) continue;
        oldest = sum / count * 16;
        wide = w;
        left = x;
        from = a;
        to = b - 1;
    }
    if (!wide) return false;
    for (int col = left; col < left + wide; ++col) {
        if (part_of(col) == NO_PART) continue;
        struct plan *p = &plans[col];
        // An uneven edge, like something that broke.
        p->from = from + random_below(2);
        p->to = to - random_below(2);
        p->fall = rain_ms + DECAY_MS + random_below(500);
        p->refill = p->fall + DARK_MS + random_below(1300);
        for (int y = p->from; y <= p->to; ++y) cells[col][top + y].dying = rain_ms;
    }
    return true;
}

static void follow_plan(int col, int top)
{
    struct plan *p = &plans[col];
    if (rain_ms >= p->fall) {
        let_go(col, top + p->from, top + p->to, top, true);
        p->fall = FOREVER;
    }
    if (rain_ms >= p->refill) {
        write_column(col);
        p->refill = FOREVER;
    }
}

static void run_down(int col)
{
    struct cell *c = cells[col];
    for (int row = 0; row < ROWS; ++row) c[row].fall = 0;
    for (int i = 0; i < FALLS; ++i) {
        struct fall *f = &falls[col][i];
        if (!f->length) continue;
        if (rain_ms >= f->due) {
            f->due += f->period;
            ++f->steps;
            if (++f->head < ROWS && !c[f->head].clock) c[f->head].sign = (uint8_t)random_below(SIGNS);
        }
        for (int behind = 0; behind < f->length; ++behind) {
            int row = f->head - behind;
            if (row < f->first || row >= ROWS) continue;
            // Above where it began, no head has passed.
            int light = light_at(behind && behind > f->steps && behind < 5 ? 5 : behind, f->peak, f->green);
            if (c[row].fall < light) c[row].fall = light;
        }
        if (f->head - f->length >= ROWS) f->length = 0;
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
            // Only what the new digit has no use for.
            let_go(col, 0, ROWS - 1, top, false);
            plans[col].fall = FOREVER;
            plans[col].refill = rain_ms + random_below(500);
        }
        memcpy(rain_shown, rain_time, sizeof rain_shown);
    }
    if (rain_ms >= next_fall) {
        next_fall = rain_ms + (plan_fall(top) ? EVERY_MS * 3/4 + random_below(EVERY_MS / 2) : 300);
    }
    for (int col = 0; col < COLS; ++col) {
        follow_plan(col, top);
        flow(col, top);
        run_down(col);
    }
}

static void begin_rain(int top)
{
    mix_light();
    memset(cells, 0, sizeof cells);
    memset(falls, 0, sizeof falls);
    rain_ms = 0;
    for (int col = 0; col < COLS; ++col) plans[col] = (struct plan){ .fall = FOREVER, .refill = FOREVER };
    next_fall = FOREVER;
    for (int i = 0; i < 21; ++i) patch[i / 3][i % 3] = random_below(9000);
    // It has rained for a while, and a shower is about to write the time.
    char time[sizeof rain_time];
    memcpy(time, rain_time, sizeof time);
    memset(rain_time, 0, sizeof rain_time);
    memset(rain_shown, 0, sizeof rain_shown);
    for (int col = 0; col < COLS; ++col) {
        struct stream *s = &streams[col];
        start_stream(s);
        s->age = random_below(s->span);
        s->period = STEP + random_below(50);
        s->due = random_below(s->period);
        for (int row = ROWS - 1; row >= 0; --row) cells[col][row] = (struct cell){ .rain = feed(s), .sign = (uint8_t)random_below(SIGNS) };
    }
    memcpy(rain_time, time, sizeof time);
    for (int i = 0; i < 6; ++i) rain_step(top);
    next_fall = rain_ms + 1900;
    raining = true;
}

// What a cell shows, and how much of it glows around the letter.
static int shine(int col, int row, int top, int *glow)
{
    const struct cell *c = &cells[col][row];
    int light = c->rain * (c->rain >= FULL ? LIT : DIM) / 256, fall = c->fall * (c->fall >= FULL ? LIT : DIM) / 256;
    *glow = c->rain >= FULL || c->fall >= FULL ? LIT : 0;
    // The rain steps back beside the time.
    if (row >= top - 1 && row <= top + DIGIT_H && light < FULL) light = light * (light < 128 ? 5 : 8) / 13;
    if (fall > light) light = fall;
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
