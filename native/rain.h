// SPDX-License-Identifier: GPL-3.0-only
// Original screensaver and glyph handling (c) 2026 Joeri Van Dooren ON6URE / Guru-RF.
// Adapted from OX62 src/display/rain.cpp and rain.hpp at 3b4d007a1bf6581cf9e73df77cc028ddcd6c09ac.
// OpenFlip has its own symbols and digits, a 40 x 32 grid, RGB565 output, the
// way the light moves and the time that it lights up.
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
// head, a bright neck and a dim body. Strips are long and short, bright and
// faint, and come close together or far apart.
// Every strip starts at the very top and falls one row per step, so all of them
// have the same speed and none of them stutters. But how many come changes all the
// time: a shower passes over some columns while it is quiet over others.
// The time is not drawn. It begins dark. A letter of it lights up when a head
// crosses it, stays so for five seconds and then decays until it is hardly brighter
// than the background. So the rain writes the numbers again and again. Just before
// a number changes, its letters drop off, from its foot up.
// A letter changes only when a head crosses it, and then only now and then.
enum { RAIN_MS = 66, COLS = 40, ROWS = 32, CELL_W = 6, CELL_H = 8, SIGNS = COUNT(rain_marks) };
enum { STRIPS = 4, LIGHTS = 512, DIGIT_W = 7, DIGIT_H = 16, COLON_W = 2 };
enum { FULL = 256, HEAD = 333, BLOOM = 154, DIM = 205, LIT = 240 }; // Light. FULL is a bright letter.
enum { BODY = 112, TAIL = 8, CHANGES = 5 }; // One letter in CHANGES is another one behind the head.
// A letter of the time flashes, cools down within about two seconds to its own light, between these, and
// decays after STAY steps. What is left is an EMBER.
enum { FLASH = 290, DIMMEST = 155, BRIGHTEST = 210, SWELL = 16, STAY = 5000 / RAIN_MS, COOLS = 12, OUT = 6, EMBER = 16 };
// The steps from one strip to the next in a column of the time: OFTEN at most, but after one in LULL up to LONGEST.
enum { OFTEN = 100, LONGEST = 200, LULL = 2, APART = 2 };
enum { SKIES = 5, QUIET = 0, SHOWER = 3 }; // The waits of a column pass by this much quicker under a shower.
// The letters of a number drop off within AHEAD steps before it changes. Speeds are in 256ths of a row per step.
enum { AHEAD = 28, PULL = 34, DROPS_OUT = 18, RAIN_AHEAD_MS = AHEAD * RAIN_MS };
enum { FREE, BESIDE, INSIDE }; // Rain steps back beside and under the time.

static struct cell { int light, charge, stay, drop; uint8_t sign, place, drop_sign; } cells[COLS][ROWS];
static struct strip { int head, length, peak; } strips[COLS][STRIPS];
static struct drop { int wait, at, speed, light; uint8_t sign; } drops[COLS][DIGIT_H];
static struct sky { int left, pace; } skies[SKIES]; // Each over eight columns, for some steps
static int next_strip[COLS]; // In steps
static bool timed[COLS];     // The time has letters in this column
static bool hurry[COLS];     // and the next strip writes a new one
static unsigned rain_step;
static uint16_t rain_light[LIGHTS];
static uint32_t seed = 0x2545F491, rain_at;
static int shown_top;
static char rain_time[6], rain_next[6], rain_shown[6]; // Now, in AHEAD steps, and what is on the screen
static bool raining;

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

static bool in_clock(const char *time, int col, int y)
{
    if (y < 0 || y >= DIGIT_H) return false;
    int x = COLS + 1;
    for (const char *c = time; *c; ++c) x -= (*c == ':' ? COLON_W + 1 : DIGIT_W) + 1;
    x /= 2;
    for (const char *c = time; *c; ++c) {
        int at = col - x;
        if (*c == ':') {
            if (at >= 0 && at < COLON_W) return y == 4 || y == 5 || y == 10 || y == 11;
            x += COLON_W + 2;
            continue;
        }
        if (at >= 0 && at < DIGIT_W)
            return *c >= '0' && *c <= '9' ? rain_digits[*c - '0'][y * 12 / DIGIT_H] & (64 >> at) : *c == '-' && y/2 == DIGIT_H/4;
        x += DIGIT_W + 1;
    }
    return false;
}

// Of a strip, this far behind its head.
static int light_at(int behind, int length, int peak)
{
    static const int neck[] = {HEAD, 205, 159, 128, 108};
    if (behind < COUNT(neck)) return neck[behind] * peak / FULL;
    return (BODY - (BODY - TAIL) * (behind - COUNT(neck)) / (length - COUNT(neck))) * peak / FULL;
}

static void start_strip(int col)
{
    for (int i = 0; i < STRIPS; ++i) {
        struct strip *s = &strips[col][i];
        if (s->length) continue;
        // Mostly short ones, with a long one every so often. Some follow at once, and others after a long wait.
        *s = (struct strip){ .head = -1, .length = 6 + random_below(8) + random_below(6) * random_below(6), .peak = 84 + random_below(173) };
        hurry[col] = false;
        next_strip[col] = s->length + 2 + (random_below(4) ? random_below(22) * random_below(22) : random_below(6));
        if (!timed[col] || next_strip[col] < s->length + 8) return;
        // A column of the time has to wait less. Only now and then it waits so long that its letters decay, and
        // never two near each other.
        bool near = false;
        for (int k = col - APART; k <= col + APART; ++k)
            near |= k != col && k >= 0 && k < COLS && timed[k] && next_strip[k] > OFTEN;
        next_strip[col] = !near && !random_below(LULL) ? LONGEST - random_below(LONGEST - OFTEN) : OFTEN - random_below(OFTEN/2);
        return;
    }
}

// Writes the time in the places where it is now. What was there and isn't any more drops off.
static void place_time(const char *time, int top)
{
    strcpy(rain_shown, time);
    shown_top = top;
    for (int col = 0; col < COLS; ++col) {
        bool new = false;
        timed[col] = false;
        for (int row = 0; row < ROWS; ++row) {
            struct cell *c = &cells[col][row];
            bool was = c->place == INSIDE;
            c->place = in_clock(time, col, row - top) ? INSIDE : FREE;
            for (int i = 0; i < 9 && !c->place; ++i) if (in_clock(time, col + i%3 - 1, row - top + i/3 - 1)) c->place = BESIDE;
            timed[col] |= c->place == INSIDE;
            new |= c->place == INSIDE && !was;
            if (!was || c->place == INSIDE) continue;
            if (c->charge && row >= top && row < top + DIGIT_H)
                drops[col][row - top] = (struct drop){ .wait = (top + DIGIT_H - 1 - row) / 2 + random_below(4), .at = row << 8,
                    .light = c->charge < BRIGHTEST ? c->charge : BRIGHTEST, .sign = c->sign };
            c->charge = 0;
        }
        for (int i = 0; i < STRIPS; ++i) new &= !strips[col][i].length || strips[col][i].head >= top; // One is on its way
        if (new && next_strip[col] > AHEAD/2) next_strip[col] = random_below(AHEAD/2);
        hurry[col] |= new;
    }
}

// The time without the numbers that are about to change, and strips on their way to write the next ones.
static void clear_numbers(int top)
{
    char left[6];
    strcpy(left, rain_time);
    bool other = strlen(rain_next) != strlen(rain_time);
    for (char *c = left; *c; ++c) if (other || *c != rain_next[c - left]) *c = ' ';
    if (!strcmp(left, rain_shown)) return;
    place_time(left, top);
    for (int col = 0; col < COLS; ++col)
        for (int y = 0; y < DIGIT_H; ++y)
            if (in_clock(rain_next, col, y) && !in_clock(left, col, y)) {
                next_strip[col] = AHEAD - top + random_below(AHEAD/2);
                hurry[col] = true;
                break;
            }
}

static int own_light(const struct cell *c) { return DIMMEST + c->sign * 37 % (BRIGHTEST - DIMMEST + 1); }

static void run_drops(int col)
{
    for (int row = 0; row < ROWS; ++row) cells[col][row].drop = 0;
    for (int i = 0; i < DIGIT_H; ++i) {
        struct drop *d = &drops[col][i];
        if (d->light <= 0) continue;
        if (d->wait > 0) --d->wait;
        else {
            if (!d->speed) d->light = d->light * 3/2; // It lights up once more as it comes off
            d->speed += PULL;
            d->at += d->speed;
            d->light -= DROPS_OUT;
        }
        int row = d->at >> 8;
        if (row >= ROWS) d->light = 0;
        else if (d->light > cells[col][row].drop) cells[col][row].drop = d->light, cells[col][row].drop_sign = d->sign;
    }
}

// Of two letters of the time side by side only one decays, so no stroke of a number is ever gone.
static bool must_stay(int col, int row)
{
    for (int i = col - 1; i <= col + 1; i += 2)
        if (i >= 0 && i < COLS && cells[i][row].place == INSIDE && cells[i][row].charge < own_light(&cells[i][row])) return true;
    return false;
}

static void run_down(int col)
{
    struct cell *c = cells[col];
    for (int row = 0; row < ROWS; ++row) {
        int own = own_light(&c[row]);
        c[row].light = 0;
        --c[row].stay;
        if (c[row].charge > own) c[row].charge -= (c[row].charge - own) / COOLS + 1;
        else if (c[row].charge && c[row].stay < 0 && (c[row].charge < own || !must_stay(col, row)))
            c[row].charge = c[row].charge > EMBER + OUT ? c[row].charge - OUT : EMBER;
    }
    for (int i = 0; i < STRIPS; ++i) {
        struct strip *s = &strips[col][i];
        if (s->length && ++s->head - s->length >= ROWS) s->length = 0;
        if (!s->length) continue;
        if (s->head >= 0 && s->head < ROWS) {
            struct cell *at = &c[s->head];
            if (!random_below(CHANGES)) at->sign = (uint8_t)random_below(SIGNS);
            if (at->place == INSIDE) at->charge = FLASH, at->stay = STAY;
        }
        for (int behind = 0; behind < s->length; ++behind) {
            int row = s->head - behind;
            if (row < 0 || row >= ROWS) continue;
            int light = light_at(behind, s->length, s->peak);
            if (c[row].light < light) c[row].light = light;
        }
    }
    // The time can't wait for a quiet spell to end.
    int pace = skies[col * SKIES / COLS].pace;
    next_strip[col] -= hurry[col] ? 1 : timed[col] ? 1 + (pace == SHOWER) : pace == QUIET ? !random_below(3) : pace;
    if (next_strip[col] <= 0) start_strip(col);
    run_drops(col);
}

static void run_rain(void)
{
    for (int i = 0; i < SKIES; ++i) {
        if (--skies[i].left > 0) continue;
        skies[i].left = 20 + random_below(100);
        skies[i].pace = random_below(4) ? random_below(2) : SHOWER;
    }
    for (int col = 0; col < COLS; ++col) run_down(col);
    ++rain_step;
}

static void begin_rain(int top)
{
    mix_light();
    memset(cells, 0, sizeof cells);
    memset(strips, 0, sizeof strips);
    memset(drops, 0, sizeof drops);
    memset(hurry, 0, sizeof hurry);
    for (int col = 0; col < COLS; ++col) {
        next_strip[col] = random_below(40);
        for (int row = 0; row < ROWS; ++row) cells[col][row].sign = (uint8_t)random_below(SIGNS);
    }
    place_time(rain_time, top);
    raining = true;
}

// Rises and falls once in 256, from -256 to 256.
static int wave(unsigned at) { return (int)(at & 255) < 128 ? (int)(at & 255) * 4 - 256 : 768 - (int)(at & 255) * 4; }

// What a cell shows, and how much of it glows around the letter.
static int shine(int col, int row, int *glow)
{
    static const int seen[] = {256, 90, 130};
    const struct cell *c = &cells[col][row];
    int light = c->light * (c->light >= FULL ? LIT : DIM) / 256 * seen[c->place] / 256, own = c->charge;
    if (own > SWELL * 2) own += wave(rain_step * 6 + (unsigned)(col * 23 + row * 31)) * SWELL / 256;
    if (c->drop > own) own = c->drop;
    if (own > light) light = own;
    *glow = own == light || light >= LIT ? light : 0;
    return light;
}

static void draw_rain(uint16_t *frame, int y0, int rows)
{
    static uint8_t sign[COLS][ROWS];
    static int16_t light[COLS][ROWS], lamp[COLS+2][ROWS+2], glow[COLS+2][ROWS+2];
    for (int col = 0; col < COLS; ++col)
        for (int row = 0; row < rows; ++row) {
            int g;
            light[col][row] = (int16_t)shine(col, row, &g);
            sign[col][row] = cells[col][row].drop > cells[col][row].charge ? cells[col][row].drop_sign : cells[col][row].sign;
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
    int rows = cover ? 30 : ROWS, top = (rows - DIGIT_H) / 2;
    if (!raining || top != shown_top) {
        seed = (seed ^ now) | 1;
        begin_rain(top);
        rain_at = now;
    }
    if (*rain_next && strcmp(rain_next, rain_time)) clear_numbers(top);
    else if (strcmp(rain_time, rain_shown)) place_time(rain_time, top);
    int steps = (int)(now - rain_at + RAIN_MS/2) / RAIN_MS;
    rain_at += (uint32_t)steps * RAIN_MS;
    for (int i = steps < 64 ? steps : 64; i > 0; --i) run_rain();
    draw_rain(frame, cover ? 0 : 30, rows);
}
