// The Matrix clock: what lights the time up, and for how long. Needs only a C compiler.
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#include "../native/rain.h"
#include <assert.h>
#include <stdio.h>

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
    int lit = 0, all = 0, longest = 0;
    for (int step = 0; step < 4000; ++step) {
        static struct strip before[COLS][STRIPS];
        static struct cell was[COLS][ROWS];
        memcpy(before, strips, sizeof before);
        memcpy(was, cells, sizeof was);
        for (int col = 0; col < COLS; ++col) run_down(col, TOP);
        for (int col = 0; col < COLS; ++col) {
            bool head[ROWS] = {false};
            for (int i = 0; i < STRIPS; ++i) {
                const struct strip *s = &strips[col][i];
                if (!s->length) continue;
                // From the very top, one row per step
                if (before[col][i].length && s->head >= 0) assert(s->head == before[col][i].head + 1);
                else assert(s->head == -1);
                if (s->head >= 0 && s->head < ROWS) head[s->head] = true;
            }
            for (int row = 0; row < ROWS; ++row) {
                const struct cell *c = &cells[col][row];
                int old = was[col][row].energy;
                if (!in_clock(col, row - TOP)) assert(!c->energy);
                else if (head[row]) assert(c->energy == STEPS);
                else assert(c->energy == (old ? old - 1 : 0));
                if (!in_clock(col, row - TOP)) continue;
                // Brighter than the rain around it
                ++all;
                lit += c->energy * ENERGY / STEPS > BODY;
                dark[col][row] = c->energy ? 0 : dark[col][row] + 1;
                if (dark[col][row] > longest) longest = dark[col][row];
            }
        }
    }
    printf("lit %d%%, dark for %d ms at most\n", lit * 100 / all, longest * RAIN_MS);
    assert(STEPS * RAIN_MS <= 3000 && (STEPS + 1) * RAIN_MS > 3000);
    assert(lit > all * 3/4);

    // The old minute fades. It doesn't stay, and it isn't wiped.
    strcpy(rain_time, "04:59");
    for (int i = 0; i < STEPS; ++i)
        for (int col = 0; col < COLS; ++col) run_down(col, TOP);
    for (int col = 0; col < COLS; ++col)
        for (int row = 0; row < ROWS; ++row) assert(!cells[col][row].energy || in_clock(col, row - TOP));

    static uint16_t frame[240 * 320];
    for (uint32_t now = 0; now < 20000; now += RAIN_MS) rain(frame, now, false);
    raining = false;
    for (uint32_t now = 0; now < 20000; now += RAIN_MS) rain(frame, now, true);
    for (int i = 240 * 286; i < 240 * 320; ++i) assert(!frame[i]); // Nothing over the keys
    puts("OPENFLIP_RAIN_OK");
}
