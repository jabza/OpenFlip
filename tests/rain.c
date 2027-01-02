// The Matrix clock: what lights the time up, and for how long. Needs only a C compiler.
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#include "../native/rain.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

// The columns and rows that a time takes up.
static void box(const char *time, int at[4])
{
    strcpy(rain_time, time);
    at[0] = at[2] = COLS;
    at[1] = at[3] = -1;
    for (int col = 0; col < COLS; ++col)
        for (int y = -3; y < ROWS; ++y) {
            if (!in_clock(col, y)) continue;
            if (col < at[0]) at[0] = col;
            if (col > at[1]) at[1] = col;
            if (y < at[2]) at[2] = y;
            if (y > at[3]) at[3] = y;
        }
}

static void middle(const char *time, int wide)
{
    int at[4];
    box(time, at);
    int left = at[0], right = COLS - 1 - at[1];
    assert(at[1] - at[0] + 1 == wide && left - right <= 1 && right - left <= 1);
    assert(at[2] >= 0 && at[3] < DIGIT_H);
}

int main(void)
{
    enum { TOP = 10 };
    middle("04:58", 35);
    middle("9:46", 27); // The 12-hour clock has no zero in front
    middle("--:--", 35);

    strcpy(rain_time, "04:58");
    begin_rain(TOP);
    static int dark[COLS][ROWS];
    int lit = 0, all = 0, longest = 0, shortest_wait = ROWS, longest_wait = 0;
    static int waited[COLS];
    int dimmest = LIGHTS, brightest = 0;
    for (int step = 0; step < 4000; ++step) {
        static struct strip before[COLS][STRIPS];
        static struct cell was[COLS][ROWS];
        memcpy(before, strips, sizeof before);
        memcpy(was, cells, sizeof was);
        for (int col = 0; col < COLS; ++col) run_down(col, TOP);
        for (int col = 0; col < COLS; ++col) {
            bool head[ROWS] = {false};
            ++waited[col];
            for (int i = 0; i < STRIPS; ++i) {
                const struct strip *s = &strips[col][i];
                if (!s->length) continue;
                // From the very top, one row per step
                if (before[col][i].length && s->head >= 0) assert(s->head == before[col][i].head + 1);
                else assert(s->head == -1);
                if (s->head >= 0 && s->head < ROWS) head[s->head] = true;
                if (s->head) continue;
                if (step > 200 && waited[col] < shortest_wait) shortest_wait = waited[col];
                if (step > 200 && waited[col] > longest_wait) longest_wait = waited[col];
                waited[col] = 0;
            }
            for (int row = 0; row < ROWS; ++row) {
                const struct cell *c = &cells[col][row], *old = &was[col][row];
                int glow, shown = shine(c, &glow);
                if (!in_clock(col, row - TOP)) {
                    assert(!c->charge);
                    continue;
                }
                bool held = c->charge && c->age <= HOLD;
                if (head[row]) assert(!c->age && c->charge >= DIMMEST);
                else if (held) assert(c->age == old->age + 1 && c->charge == old->charge);
                // Never in one go, and never out
                else if (old->charge) assert(c->charge >= DARK && old->charge - c->charge <= FADE);
                else assert(!c->charge);
                if (c->charge && c->age > HOLD + FADE_MS / RAIN_MS) assert(c->charge < DARK + 12);
                // Each is bright in its own way, and swells and sinks
                if (held) {
                    assert(shown >= DIMMEST && shown <= BRIGHTEST && glow == shown);
                    if (shown < dimmest) dimmest = shown;
                    if (shown > brightest) brightest = shown;
                    if (c->age > 1) assert(abs(shown - shine(old, &glow)) <= 2*SWELL*2/BEAT + 2);
                }
                ++all;
                lit += held;
                dark[col][row] = held ? 0 : dark[col][row] + 1;
                if (dark[col][row] > longest) longest = dark[col][row];
            }
        }
    }
    printf("lit %d%%, not for %d ms at most; a strip every %d to %d ms\n", lit * 100 / all, longest * RAIN_MS,
           shortest_wait * RAIN_MS, longest_wait * RAIN_MS);
    assert(HOLD * RAIN_MS <= 2000 && (HOLD + 1) * RAIN_MS > 2000);
    assert(lit > all * 2/3 && longest * RAIN_MS < 5500);
    assert(dimmest < DIMMEST + 5 && brightest > BRIGHTEST - 5);
    assert(longest_wait > 6 * shortest_wait); // It never falls evenly

    // The old minute goes out.
    strcpy(rain_time, "04:59");
    for (int i = 0; i < HOLD + BRIGHTEST / FADE + 1; ++i)
        for (int col = 0; col < COLS; ++col) run_down(col, TOP);
    for (int col = 0; col < COLS; ++col)
        for (int row = 0; row < ROWS; ++row) assert(!cells[col][row].charge || in_clock(col, row - TOP));

    static uint16_t frame[240 * 320];
    for (uint32_t now = 0; now < 20000; now += RAIN_MS) rain(frame, now, false);
    raining = false;
    for (uint32_t now = 0; now < 20000; now += RAIN_MS) rain(frame, now, true);
    for (int i = 240 * 286; i < 240 * 320; ++i) assert(!frame[i]); // Nothing over the keys
    puts("OPENFLIP_RAIN_OK");
}
