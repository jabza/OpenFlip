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
// A head that crosses the time charges its letters. They fade, until a piece of
// the time lets go and runs down as a strip of its own. Its place stays dark for
// a while, and then a new drop writes it again. Light only ever moves down.
enum { RAIN_MS = 66, COLS = 40, ROWS = 32, CELL_W = 6, CELL_H = 8, SIGNS = COUNT(rain_marks) };
enum { DIGIT_H = 12, PIECES = 8, ROW = 256, LIGHTS = 512, FOREVER = INT32_MAX };
enum { FULL = 256, HEAD = 333, FLASH = 410, BLOOM = 154 }; // Light. FULL is a bright letter.

static struct stream { int age, length, span, green, peak, period, due, more; } streams[COLS];
static struct cell {
    int rain, tear;             // Light of what runs through it
    int lit;                    // When a letter was charged
    uint8_t sign;
    bool clock, dark;           // Dark: no head charges it yet
} cells[COLS][ROWS];
// What falls. The place of its lowest letter in 1/256 rows, and 0 for no piece.
static struct piece { int y, speed, length, light, fastest; } pieces[COLS][PIECES];
// What a column of the time does next, and between which rows of the digit.
static struct plan { int fall, from, to, refill; } plans[COLS];
static uint16_t rain_light[2][LIGHTS]; // Of the rain, and of the time
static uint32_t seed = 0x2545F491, rain_at;
static char rain_time[6], rain_shown[6];
static bool raining;
static int rain_ms, next_fall;

// A piece about as wide as a digit falls. It takes long to return, or falls
// in one block, or a downpour brings it back.
enum { NO_PART = -1, FADE_MS = 14000 };
enum { GAP = 190, STEP = 92, DIM = 205, LIT = 230, PULL = 15, FASTEST = 250 }; // Of the rain and of what falls
static int rain_way, rain_tint; // Green, gold or ice
static const struct way {
    int every;            // Ms from one to the next
    int wide, wider;      // Columns
    int top, high, more;  // First row and height
    int apart;            // Ms within which the columns let go
    int dark, darker;     // Ms until rain may write it again
    int fade;             // How far the letters dim
    int pour;             // Strips that follow each other when it returns
    bool block;
} ways[] = {
    { 6900, 9, 4, 4, 7, 5, 1700, 3900, 1800, 228, 0, false },
    { 5000, 8, 4, 3, 7, 5, 1, 1700, 1300, 200, 0, true },
    { 4500, 8, 4, 4, 7, 5, 900, 1400, 1000, 200, 3, false },
};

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
    s->length = 16 + random_below(17);
    s->span = s->length + random_below(GAP);
    int green = 4 + random_below((random_below(4) ? 16 : s->length) - 3);
    s->green = green * 9/8;
    s->peak = 205 + random_below(4) * 17;
    s->age = 0;
}

static int feed(struct stream *s)
{
    static const int neck[] = {HEAD, 205, 159, 128, 108};
    if (s->age >= s->span) {
        int more = s->more, period = s->period;
        start_stream(s);
        s->more = 0;
        if (more) {
            s->more = more - 1;
            s->period = period;
            s->length = 6 + random_below(12);
            s->span = s->length + random_below(5);
            s->peak = FULL;
        }
    }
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
    if (s->age == 1 && !s->more) s->period = STEP + random_below(50);
    for (int row = 0; row < ROWS; ++row) {
        if (c[row].rain < FULL) continue;
        c[row].sign = (uint8_t)random_below(SIGNS);
        if (!in_clock(col, row - top) || c[row].dark) continue;
        c[row].clock = true;
        c[row].lit = rain_ms;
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
    s->more = ways[rain_way].pour;
    if (s->more) s->span = s->length + random_below(4);
    s->due = rain_ms;
    s->period = 60 + random_below(8);
    for (int row = 0; row < ROWS; ++row) cells[col][row].dark = false;
}

static int shade(const struct cell *c)
{
    int age = rain_ms - c->lit;
    // No two neighbours are quite alike.
    return age < 2*RAIN_MS ? FLASH : 300 - ways[rain_way].fade * (age < FADE_MS ? age : FADE_MS) / FADE_MS + c->sign * 5 % 32 - 16;
}

// Letters that touch fall together. All of them let go at once.
static void let_go(int col, int from, int to)
{
    struct cell *c = cells[col];
    for (int row = to; row >= from; --row) {
        if (!c[row].clock) continue;
        struct piece new = { .y = row * ROW, .speed = 12, .light = shade(&c[row]),
                             .fastest = FASTEST - 70 + random_below(140) };
        for (; row >= from && c[row].clock; --row, ++new.length) {
            c[row].tear = shade(&c[row]);
            c[row].clock = false;
        }
        for (int i = 0; i < PIECES; ++i)
            if (!pieces[col][i].speed) {
                pieces[col][i] = new;
                break;
            }
    }
    for (int row = from; row <= to; ++row) c[row].dark = true;
}

// Somewhere in the time, where nothing is dark yet.
static void plan_fall(void)
{
    const struct way *w = &ways[rain_way];
    int wide = w->wide + random_below(w->wider), best = 0, most = 0;
    for (int i = 0; i < 12 && most < wide; ++i) {
        int col = 2 + random_below(COLS - 3) - wide/2, free = 0;
        for (int x = col; x < col + wide; ++x)
            free += x >= 0 && x < COLS && part_of(x) != NO_PART && plans[x].fall == FOREVER && plans[x].refill == FOREVER;
        if (free <= most) continue;
        most = free;
        best = col;
    }
    if (!most) return;
    int dark = w->dark + random_below(w->darker);
    for (int x = best < 0 ? 0 : best; x < best + wide && x < COLS; ++x) {
        struct plan *p = &plans[x];
        if (w->pour && part_of(x) == NO_PART) p->refill = rain_ms + dark + random_below(900);
        if (part_of(x) == NO_PART || p->fall != FOREVER || p->refill != FOREVER) continue;
        p->fall = rain_ms + random_below(w->apart);
        p->from = random_below(w->top);
        p->to = p->from + w->high + random_below(w->more) - 1;
        if (p->to >= DIGIT_H) p->to = DIGIT_H - 1;
        p->refill = p->fall + dark + random_below(700);
    }
}

static void follow_plan(int col, int top)
{
    struct plan *p = &plans[col];
    if (rain_ms >= p->fall) {
        let_go(col, top + p->from, top + p->to);
        p->fall = FOREVER;
    }
    if (rain_ms >= p->refill) {
        write_column(col);
        p->refill = FOREVER;
    }
}

static void run_down(int col, int top)
{
    struct cell *c = cells[col];
    for (int row = 0; row < ROWS; ++row) c[row].tear = c[row].tear * 150 / 256;
    for (int i = 0; i < PIECES; ++i) {
        struct piece *p = &pieces[col][i];
        if (!p->speed) continue;
        int from = p->y / ROW;
        p->speed = p->speed < p->fastest ? p->speed + PULL : p->fastest;
        p->y += p->speed;
        if (p->light < 310) p->light += 12;
        int head = p->y / ROW;
        // A block takes its letters along. Else light runs over standing ones.
        for (int row = head; ways[rain_way].block && head > from && row > head - p->length; --row)
            if (row < ROWS && row >= head - from) c[row].sign = c[row - (head - from)].sign;
        for (int row = from + 1; row <= head && row < ROWS; ++row)
            if (c[row].clock && in_clock(col, row - top)) c[row].lit = rain_ms - 2*RAIN_MS; // Charged once more
        for (int k = 0; k < p->length + 2 * !ways[rain_way].block; ++k) {
            int row = head - k, light = p->light - k * p->light / (ways[rain_way].block ? 30 : p->length + 4);
            if (row >= 0 && row < ROWS && c[row].tear < light) c[row].tear = light;
        }
        if (head - p->length > ROWS) p->speed = 0;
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
            for (int row = 0; row < ROWS; ++row)
                if (cells[col][row].clock && !in_clock(col, row - top)) let_go(col, row, row);
            plans[col].fall = FOREVER;
            plans[col].refill = rain_ms + random_below(500);
        }
        memcpy(rain_shown, rain_time, sizeof rain_shown);
    }
    if (rain_ms >= next_fall) {
        next_fall = rain_ms + ways[rain_way].every * (192 + random_below(128)) / 256;
        plan_fall();
    }
    for (int col = 0; col < COLS; ++col) {
        follow_plan(col, top);
        flow(col, top);
        run_down(col, top);
    }
}

static void begin_rain(int top)
{
    mix_light();
    memset(cells, 0, sizeof cells);
    memset(pieces, 0, sizeof pieces);
    rain_ms = 0;
    for (int col = 0; col < COLS; ++col) plans[col] = (struct plan){ .fall = FOREVER, .refill = FOREVER };
    next_fall = FOREVER;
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
    next_fall = rain_ms + 3600; // Long enough to read it on the outside display
    raining = true;
}

// What a cell shows, and how much of it glows around the letter.
static int shine(int col, int row, int top, int *sign, int *glow, bool *time)
{
    const struct cell *c = &cells[col][row];
    bool head = c->rain >= FULL;
    int light = c->rain * (head ? LIT : DIM) / 256;
    *sign = c->sign;
    *glow = head ? LIT : 0;
    *time = c->clock;
    // The rain steps back beside the time.
    if (row >= top - 1 && row <= top + DIGIT_H && light < FULL) light = light * (light < 128 ? 5 : 8) / 13;
    if (c->tear > light) {
        light = c->tear;
        *glow = light > 179 ? 205 : 0;
        *time = true;
    }
    if (c->clock) *glow = light = shade(c);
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
