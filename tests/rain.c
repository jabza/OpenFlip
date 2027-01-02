// The Matrix clock: how the rain falls, and how the time comes and goes in it. Needs only a C compiler.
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

static void step(int top)
{
    for (int col = 0; col < COLS; ++col) {
        run_down(col);
        run_stream(col, top);
    }
    ++rain_step;
}

int main(void)
{
    enum { TOP = 8 };
    middle("04:58", 35);
    middle("9:46", 27); // The 12-hour clock has no zero in front
    middle("--:--", 35);

    strcpy(rain_time, "04:58");
    begin_rain(TOP);
    static const int first[] = {2, 10, 22, 30}; // Columns of the numbers
    static int dark[COLS][ROWS], went[COLS][ROWS], waited[COLS];
    int lit = 0, all = 0, longest = 0, fewest = 100, shortest_wait = ROWS, longest_wait = 0;
    for (int i = 0; i < 9000; ++i) {
        static struct strip before[COLS][STRIPS];
        static struct cell was[COLS][ROWS];
        memcpy(before, strips, sizeof before);
        memcpy(was, cells, sizeof was);
        step(TOP);
        for (int col = 0; col < COLS; ++col) {
            ++waited[col];
            for (int k = 0; k < STRIPS; ++k) {
                const struct strip *s = &strips[col][k];
                if (!s->length) continue;
                // From the very top, one row per step
                if (before[col][k].length && s->head >= 0) assert(s->head == before[col][k].head + 1);
                else assert(s->head == -1);
                if (s->head) continue;
                if (i > 200 && waited[col] < shortest_wait) shortest_wait = waited[col];
                if (i > 200 && waited[col] > longest_wait) longest_wait = waited[col];
                waited[col] = 0;
            }
            for (int row = 0; row < ROWS; ++row) {
                const struct cell *c = &cells[col][row], *old = &was[col][row];
                int glow, shown = shine(col, row, &glow);
                assert(shown >= 0 && shown < HEAD + SWELL);
                if (!in_clock(col, row - TOP)) {
                    assert(!c->charge && c->place != INSIDE);
                    continue;
                }
                assert(c->place == INSIDE);
                // It goes out little by little. Only a passing light brings it back.
                int fall = old->charge - c->charge, own = own_light(c);
                bool passed = c->charge >= 270;
                assert(passed || (fall >= 0 && fall <= (old->charge > own ? (old->charge - own) * 3/8 + 1 : OUT)));
                bool bright = c->charge > BRIGHTEST / 2;
                if (bright && i > 30) went[col][row] += dark[col][row] > 0;
                dark[col][row] = bright ? 0 : dark[col][row] + 1;
                if (dark[col][row] > longest) longest = dark[col][row];
                lit += bright;
                ++all;
            }
        }
        if (i < 30) continue; // The light writes the time first.
        for (int n = 0; n < COUNT(first); ++n) {
            int there = 0, bright = 0;
            for (int col = first[n]; col < first[n] + DIGIT_W; ++col)
                for (int row = 0; row < ROWS; ++row) {
                    there += cells[col][row].place == INSIDE;
                    bright += cells[col][row].charge > BRIGHTEST / 2;
                }
            if (bright * 100 / there < fewest) fewest = bright * 100 / there;
        }
    }
    int comes = 9000;
    for (int col = 0; col < COLS; ++col)
        for (int row = 0; row < ROWS; ++row)
            if (cells[col][row].place == INSIDE && went[col][row] < comes) comes = went[col][row];
    printf("lit %d%%, each number at least %d%%; a letter out for %d ms at most, and back %d times or more in ten minutes; "
           "a strip every %d to %d ms\n", lit * 100 / all, fewest, longest * RAIN_MS, comes, shortest_wait * RAIN_MS, longest_wait * RAIN_MS);
    assert(lit * 100 / all >= 85 && lit * 100 / all <= 97 && fewest >= 50); // Parts are gone, but it can be read.
    assert(longest * RAIN_MS < 6000 && comes >= 10);
    assert(longest_wait > 6 * shortest_wait); // It never falls evenly

    // The old minute goes out and the new one is written, both in two seconds.
    strcpy(rain_time, "04:59");
    place_time(TOP);
    static bool wrote[COLS][ROWS];
    for (int i = 0; i < 30; ++i) {
        step(TOP);
        for (int col = 0; col < COLS; ++col)
            for (int row = 0; row < ROWS; ++row) wrote[col][row] |= cells[col][row].charge > 0;
    }
    for (int col = 0; col < COLS; ++col)
        for (int row = 0; row < ROWS; ++row) assert(in_clock(col, row - TOP) ? wrote[col][row] : !cells[col][row].charge);

    static uint16_t frame[240 * 320];
    for (uint32_t now = 0; now < 20000; now += RAIN_MS) rain(frame, now, false);
    for (uint32_t now = 20000; now < 40000; now += RAIN_MS) rain(frame, now, true); // The phone closes
    assert(shown_top == (30 - DIGIT_H) / 2);
    for (int i = 240 * 286; i < 240 * 320; ++i) assert(!frame[i]); // Nothing over the keys
    puts("OPENFLIP_RAIN_OK");
}
