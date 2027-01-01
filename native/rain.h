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
// Three head positions at four brightness levels, five greens, then the clock.
enum { HEADS = 4, BODY = HEADS * 3, CLOCK_INK = BODY + 5, MIN_TRAIL = 13, MAX_TRAIL = 26 };
enum { MAX_REACH = MAX_TRAIL - MAX_TRAIL/4 };
_Static_assert(COUNT(rain_ink) >= CLOCK_INK + 2*HEADS + MAX_REACH - 2, "Matrix fade palette");
_Static_assert(COUNT(rain_shades) == 5, "Matrix digit lighting");

struct drop {
    int age, length, span, green, peak;
    uint32_t period, due, clock_rows;
    uint8_t letter[ROWS], green_ink[ROWS], glow[ROWS];
    bool colon;
};

static struct drop drops[COLS];
static uint32_t seed = 0x2545F491;
static char rain_time[6];
static bool raining;
static bool falling;

// Only one vertical strip can detach at a time.
static struct {
    int col, base, count, peak, signs[3];
    uint32_t born;
} drip;

static uint32_t random_below(uint32_t n)
{
    if (!seed) seed = 0x1D872B41;
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}

// Stage each new stream at the top. Its green tail and slower clock fade
// travel together. New settings never reshape a trail already in view.
static void start_trail(struct drop *d)
{
    d->length = MIN_TRAIL + random_below(MAX_TRAIL - MIN_TRAIL + 1);
    // A few trails run together, with occasional longer gaps. Never
    // alter the speed of a head already crossing the screen.
    d->span = d->length + rain_gaps[random_below(COUNT(rain_gaps))];
    // Three out of four streams pick from the short range. A head
    // keeps its brightness until it leaves the panel.
    int limit = random_below(4) && d->length > 16 ? 16 : d->length;
    d->green = 4 + random_below(limit - 3);
    // Thin the visible rain without changing the spacing or clock reveal.
    d->green -= (d->green + 5) / 10;
    d->peak = random_below(HEADS);
    d->age = 0;
}

static void feed(struct drop *d, int row)
{
    if (d->age >= d->span) start_trail(d);
    int age = d->age++;
    // All three positions inherit the same peak. Only the tip prints a glyph.
    int green = age < 3 ? age*HEADS + d->peak : BODY + 4*(age-1)/(d->green-1);
    d->green_ink[row] = green >= CLOCK_INK ? CLOCK_INK-1 : green;
    // Keep the gap between streams completely black.
    if (age >= d->length) { d->glow[row] = 0; return; }
    // Digits release after three quarters of a trail. Let the two
    // colon dots fade over the whole trail, still respecting gaps.
    int reach = d->colon ? d->length : d->length - d->length/4;
    if (age >= reach) { d->glow[row] = d->green_ink[row]; return; }
    int ink = CLOCK_INK + d->peak;
    if (age) {
        ink += HEADS;
        ink += (age-1)*(COUNT(rain_ink)-1-ink)/(reach-2);
    }
    d->glow[row] = ink;
}

static void begin_rain(uint32_t now)
{
    seed ^= now;
    drip.col = -1;
    drip.born = now;
    for (int i = 0; i < COLS; i++) {
        struct drop *d = &drops[i];
        d->clock_rows = 0;
        d->colon = i == 14 || i == 15;
        // Keep each column's relative pace. The fastest step (70 ms)
        // still leaves time for a whole 66 ms frame.
        d->period = ((74 + random_below(53)) * 94 + 50) / 100;
        d->due = now + random_below(d->period);
        start_trail(d);
        d->age = random_below(d->span);
        for (int row = ROWS-1; row >= 0; row--) {
            feed(d, row);
            d->letter[row] = random_below(SIGNS);
        }
    }
    raining = true;
}

static void advance_drop(struct drop *d, uint32_t now)
{
    if ((int32_t)(now - d->due) < 0) return;
    memmove(d->green_ink+1, d->green_ink, ROWS-1);
    memmove(d->glow+1, d->glow, ROWS-1);
    feed(d, 0);
    if (falling) memmove(d->letter+1, d->letter, ROWS-1);
    int next = random_below(SIGNS);
    for (int row = 0; row < ROWS; row++)
        if (falling ? row == 0 : d->green_ink[row] < HEADS)
            d->letter[row] = (next + row) % SIGNS;
    if (!random_below(5)) {
        // Keep the same primary pick and RNG sequence. If it is nearly
        // black, try a second row in the visible middle of the stream.
        int pair = random_below(ROWS * ROWS);
        int row = pair % ROWS;
        if (d->glow[row] && d->green_ink[row] >= HEADS) {
            int other = pair / ROWS;
            if (d->green_ink[row] == CLOCK_INK-1 && d->glow[other] &&
                d->green_ink[other] > BODY && d->green_ink[other] < BODY+3)
                row = other;
            d->letter[row] = (d->letter[row] + 1 + random_below(SIGNS-1)) % SIGNS;
        }
    } else if (!falling && d->clock_rows) {
        // Reuse random bits so a letter change never shifts the next stream.
        unsigned row = (seed >> 8) % (ROWS * 8);
        if (row < ROWS && (d->clock_rows & (1u << row)) &&
            d->glow[row] >= CLOCK_INK+HEADS && d->green_ink[row] >= BODY)
            d->letter[row] = (d->letter[row] + 1 + (seed >> 20) % (SIGNS-1)) % SIGNS;
    }
    d->due += d->period;
    if ((int32_t)(now - d->due) >= 0) d->due = now + d->period;
}

// Recolour existing signs only. The small interior of each digit has a
// lower green ceiling, leaving the space between numerals untouched.
static int clock_ink(int col, int y, int green, int glow, int *shade)
{
    if (glow == green || !rain_time[0] || y < 0 || y >= 7) return green;
    if (drops[col].colon) {
        if (shade) *shade = col == 14 ? 3 : 1;
        return y == 2 || y == 4 ? glow : green;
    }
    static const int offsets[] = {2, 8, 0, 17, 23};
    int index = col < 8 ? 0 : col < 14 ? 1 : col < 23 ? 3 : 4;
    int x = col - offsets[index], digit = rain_time[index] - '0';
    if (x < 0 || x >= 5 || digit < 0 || digit > 9) return green;
    const uint8_t *shape = rain_digits[digit];
    int bit = 16 >> x;
    if (shape[y] & bit) {
        if (shade) {
            // Treat exposed top and left edges as facing the light.
            int dx = !!(shape[y] & (bit >> 1)) - !!(shape[y] & (bit << 1));
            int dy = (y < 6 && (shape[y+1] & bit)) - (y > 0 && (shape[y-1] & bit));
            int level = 2 + dx + dy + (y < 2) - (y > 4);
            *shade = level < 0 ? 0 : level > 4 ? 4 : level;
        }
        return glow;
    }
    if (green >= BODY && x > 0 && x < 4 && y > 0 && y < 6)
        return green == BODY ? BODY+3 : BODY+4;
    return green;
}

// Draw a one-pixel pulse around only the strokes that caught a head.
// The 6 x 8 bold mark and its fringe fit the original 8 x 10 cell.
static void pulse(uint16_t *cell, const uint8_t *mark, int phase)
{
    if (phase < 0 || phase >= HEADS+6) return;
    int height = phase < HEADS ? 2 : 1;
    // Borrow the third head colour for the rim on contact only.
    uint16_t edge = rain_ink[phase < HEADS ? 2*HEADS+phase : BODY+1+(phase-HEADS)/2];
    for (int y = 0; y < 7; y++)
        for (int x = 0; x < 5; x++) {
            if (!(mark[y] & (16 >> x))) continue;
            uint16_t *p = cell + (y+1)*240 + x+1;
            p[-240] = p[-239] = edge;
            p[height*240] = p[height*240+1] = edge;
            p[-1] = p[2] = edge;
            if (height == 2) p[239] = p[242] = edge;
        }
}

// A settled letter can lean one pixel for a few fade steps. Pick the
// direction once per sign without advancing the stream generator.
static int shimmer(int col, int y, int sign, int kind)
{
    uint32_t key = (1u + col + COLS*(y + 7*sign)) * 0x9e3779b1u;
    int start = CLOCK_INK + HEADS + 6 + (key >> 16) % 12;
    if (!(key & (1u << 29)) || kind < start || kind >= start + 4) return 0;
    // By now the pulse is gone and the bold glyph has a free pixel on each side.
    static const int offsets[] = {-1, 1, -240, 240};
    return offsets[key >> 30];
}

static void rain(uint16_t *frame, uint32_t now, bool cover)
{
    if (!raining) begin_rain(now);
    int rows = cover ? 24 : ROWS;
    int y0 = cover ? 0 : 28;
    memset(frame + y0*240, 0, rows*10*240*sizeof(*frame));
    for (int col = 0; col < COLS; col++) {
        struct drop *d = &drops[col];
        advance_drop(d, now);
        d->clock_rows = 0;
        int base = cover ? 14 : 15;
        if (drip.col == col && (base != drip.base || falling || !rain_time[0] ||
                               d->green_ink[base] < HEADS)) drip.col = -1;
        // Capture two or three connected letters lit by the same pass.
        if (drip.col < 0 && !falling && now - drip.born >= 1100 &&
            d->green_ink[base+7] < HEADS && clock_ink(col, 6, 0, 1, NULL) &&
            clock_ink(col, 5, 0, 1, NULL)) {
            drip.col = col;
            drip.base = base;
            drip.count = clock_ink(col, 4, 0, 1, NULL) ? 3 : 2;
            drip.peak = d->green_ink[base+7];
            for (int k = 0; k < drip.count; k++) drip.signs[k] = d->letter[base-k];
            drip.born = now;
        }
        // Flare at rest for two frames, then accelerate into the rain.
        static const uint8_t path[] = {0,0,1,1,2,2,3,4,5,6,7,8,9,10,11,12};
        unsigned age = (now - drip.born) / RAIN_MS;
        int tip = drip.col == col && age < COUNT(path) ? base + path[age] : -1;
        for (int row = 0; row < rows; row++) {
            if (!d->glow[row]) continue;
            // Blank just the spacer between the dots, even during a head pass.
            if (d->colon && rain_time[0] && row == base-3) continue;
            int shade = 2;
            int kind = clock_ink(col, row - (base-6), d->green_ink[row], d->glow[row], &shade);
            int sign = d->letter[row];
            int behind = tip-row, source = base-row;
            if (drip.col == col && behind >= 0 && behind < drip.count) {
                sign = drip.signs[behind];
                kind = CLOCK_INK + (behind == 0 ? drip.peak : behind == 1 ? 5 : 12);
            } else if (drip.col == col && source >= 0 && source < drip.count &&
                       d->green_ink[row] >= HEADS &&
                       (d->glow[row] < CLOCK_INK || d->glow[row] >= CLOCK_INK+HEADS+2)) {
                // Fade each vacated spot as the last letter passes it.
                int fade = (int)age - 2*(drip.count-source);
                if (fade < 0 || fade >= 4) continue;
                sign = drip.signs[source];
                kind = fade < 3 ? (int)COUNT(rain_ink)-3+fade : BODY+3;
            } else if (row > base && behind >= drip.count && behind < 5 && kind >= BODY) {
                kind = behind == 2 ? 2*HEADS + drip.peak : BODY + behind-3;
            } else if (kind >= CLOCK_INK+HEADS) {
                d->clock_rows |= 1u << row;
            }
            bool settled = (d->clock_rows & (1u << row)) != 0;
            if (settled) {
                // Match PhoneRain.texture. Persist the tone until the glyph changes.
                int grain = (sign*3 + col*5 + row - (base-6)) & 7;
                if (grain < 2 && shade < 4) ++shade;
                if (grain == 7 && shade > 0) --shade;
            }
            uint16_t colour = settled ? rain_shades[shade][kind] : rain_ink[kind];
            const uint8_t *mark = rain_marks[sign];
            // Tips gain one vertical pixel of light, even through digits.
            bool head = kind < HEADS || (kind >= CLOCK_INK && kind < CLOCK_INK+HEADS);
            uint16_t *cell = frame + (y0 + row*10)*240 + col*8;
            pulse(cell, mark, kind-CLOCK_INK);
            if (settled && !falling) cell += shimmer(col, row - (base-6), sign, kind);
            for (int v = 0; v < 7; v++) {
                uint16_t *dst = cell + (1+v)*240 + 1;
                // Terminal bold adds one horizontal pixel to the same
                // glyph, entirely inside its original 8 x 10 cell.
                unsigned bits = mark[v] << 1;
                if (kind >= CLOCK_INK) bits |= bits >> 1;
                for (int u = 0; u < 6; u++)
                    if (bits & (32 >> u)) {
                        dst[u] = colour;
                        if (head) dst[u+240] = colour;
                    }
            }
        }
    }
}
#endif
