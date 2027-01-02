// The Matrix clock: how the rain falls, and how the time comes and goes in it. Needs only a C compiler.
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#include "../native/rain.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

// The columns and rows that a time takes up.
static void box(const char *time, int at[4])
{
    at[0] = at[2] = COLS;
    at[1] = at[3] = -1;
    for (int col = 0; col < COLS; ++col)
        for (int y = -3; y < ROWS; ++y) {
            if (!in_clock(time, col, y)) continue;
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

static bool head_at(int col, int row)
{
    for (int k = 0; k < STRIPS; ++k) if (strips[col][k].length && strips[col][k].head == row) return true;
    return false;
}

// How much of a number is lit, in percent
static int lit_part(const char *time, int first, int top)
{
    int there = 0, bright = 0;
    for (int col = first; col < first + DIGIT_W; ++col)
        for (int y = 0; y < DIGIT_H; ++y) {
            if (!in_clock(time, col, y)) continue;
            ++there;
            bright += cells[col][y + top].charge > BRIGHTEST / 2;
        }
    return bright * 100 / there;
}

static const int first[] = {2, 10, 22, 30}; // Columns of the numbers

static bool gone(struct cell in[COLS][ROWS], int col, int row)
{
    return col >= 0 && col < COLS && in[col][row].place == INSIDE && in[col][row].charge < own_light(&in[col][row]);
}

// Shortly before `next` the numbers that change drop off. Then the rain writes the new ones.
static void change(const char *next, int top)
{
    char old[6];
    strcpy(old, rain_time);
    strcpy(rain_next, next);
    bool all = strlen(old) != strlen(next);
    clear_numbers(top);
    int falling = 0;
    for (int i = 0; i < AHEAD; ++i) {
        clear_numbers(top); // Once is enough
        run_rain();
        for (int col = 0; col < COLS; ++col) for (int y = 0; y < DIGIT_H; ++y) falling += drops[col][y].light > 0 && drops[col][y].speed > 0;
    }
    assert(falling > 200);
    int kept = 0;
    for (int col = 0; col < COLS; ++col)
        for (int y = 0; y < DIGIT_H; ++y) {
            assert(drops[col][y].light <= 0); // All of it is gone in time,
            if (!in_clock(old, col, y)) continue;
            int n = -1;
            for (int k = 0; k < COUNT(first); ++k) if (col >= first[k] && col < first[k] + DIGIT_W) n = k;
            bool changes = all || (n >= 0 && old[n + (n > 1)] != next[n + (n > 1)]);
            if (changes) assert(!cells[col][y + top].charge && cells[col][y + top].place != INSIDE);
            else assert(cells[col][y + top].place == INSIDE), kept += cells[col][y + top].charge > 0; // and the rest stays.
        }
    assert(all ? !kept : kept > 60);
    strcpy(rain_time, next);
    place_time(next, top);
    static bool wrote[COLS][ROWS];
    memset(wrote, 0, sizeof wrote);
    for (int i = 0; i < 2000 / RAIN_MS; ++i) {
        run_rain();
        for (int col = 0; col < COLS; ++col)
            for (int row = 0; row < ROWS; ++row) wrote[col][row] |= cells[col][row].charge > 0;
    }
    for (int col = 0; col < COLS; ++col)
        for (int row = 0; row < ROWS; ++row) assert(!in_clock(next, col, row - top) || wrote[col][row]);
}

int main(void)
{
    enum { TOP = 8 };
    middle("04:58", 35);
    middle("9:46", 27); // The 12-hour clock has no zero in front
    middle("--:--", 35);

    strcpy(rain_time, "04:58");
    begin_rain(TOP);
    for (int n = 0; n < COUNT(first); ++n) assert(!lit_part("04:58", first[n], TOP)); // It begins dark
    static int dark[COLS][ROWS], went[COLS][ROWS], waited[COLS], passed[COLS][ROWS];
    int lit = 0, all = 0, longest = 0, fewest = 100, shortest_wait = ROWS, longest_wait = 0, crossed = 0, changed = 0;
    enum { WRITTEN = 2800 / RAIN_MS }; // and is soon there
    for (int i = 0; i < 9000; ++i) {
        static struct strip before[COLS][STRIPS];
        static struct cell was[COLS][ROWS];
        memcpy(before, strips, sizeof before);
        memcpy(was, cells, sizeof was);
        run_rain();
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
                assert(shown >= 0 && shown <= HEAD);
                // Only a head changes a letter, and not often.
                bool head = head_at(col, row);
                crossed += head;
                changed += c->sign != old->sign;
                assert(head || c->sign == old->sign);
                if (!in_clock("04:58", col, row - TOP)) {
                    assert(!c->charge && c->place != INSIDE);
                    continue;
                }
                assert(c->place == INSIDE);
                // Only a head lights it. It stays so for a while and decays little by little, but not
                // beside a letter that did already.
                int fall = old->charge - c->charge, own = own_light(c);
                passed[col][row] = head ? 0 : passed[col][row] + 1;
                if (head) assert(c->charge == FLASH);
                else if (!old->charge) assert(!c->charge && i < WRITTEN);
                else if (passed[col][row] <= STAY) assert(c->charge >= own && fall >= 0);
                else if (c->charge >= own) assert(!fall && (gone(cells, col - 1, row) || gone(was, col + 1, row)));
                else assert(fall == (old->charge < EMBER + OUT ? old->charge - EMBER : OUT) && !gone(cells, col - 1, row) && !gone(cells, col + 1, row));
                bool bright = c->charge > BRIGHTEST / 2;
                if (bright && i > 30) went[col][row] += dark[col][row] > 0;
                dark[col][row] = bright ? 0 : dark[col][row] + 1;
                if (dark[col][row] > longest) longest = dark[col][row];
                lit += bright;
                ++all;
            }
        }
        for (int n = 0; n < COUNT(first) && i >= WRITTEN; ++n) {
            int part = lit_part("04:58", first[n], TOP);
            if (part < fewest) fewest = part;
        }
    }
    int comes = 9000;
    for (int col = 0; col < COLS; ++col)
        for (int row = 0; row < ROWS; ++row)
            if (cells[col][row].place == INSIDE && went[col][row] < comes) comes = went[col][row];
    printf("lit %d%%, each number at least %d%%; a letter out for %d ms at most, and back %d times or more in ten minutes; "
           "a strip every %d to %d ms\n", lit * 100 / all, fewest, longest * RAIN_MS, comes, shortest_wait * RAIN_MS, longest_wait * RAIN_MS);
    printf("%d%% of the letters change behind a head\n", changed * 100 / crossed);
    assert(changed * CHANGES < crossed * 11 / 10 && changed * CHANGES > crossed * 8 / 10);
    fflush(stdout);
    assert(lit * 100 / all >= 75 && lit * 100 / all <= 90 && fewest >= 45); // Parts are gone, but it can be read.
    assert(longest * RAIN_MS < 15000 && comes >= 5);
    assert(longest_wait > 6 * shortest_wait); // It never falls evenly

    change("04:59", TOP);
    change("05:00", TOP);
    change("9:59", TOP); // Another width, so all of it goes
    change("10:00", TOP);
    *rain_next = 0;
    strcpy(rain_time, "04:58");

    static uint16_t frame[240 * 320];
    for (uint32_t now = 0; now < 20000; now += RAIN_MS) rain(frame, now, false);
    for (uint32_t now = 20000; now < 40000; now += RAIN_MS) rain(frame, now, true); // The phone closes
    assert(shown_top == (30 - DIGIT_H) / 2);
    raining = false; // A key lights the outside display again: the time is there at once
    rain(frame, 400000, true);
    for (int n = 0; n < COUNT(first); ++n) assert(lit_part("04:58", first[n], shown_top) >= 45);
    rain(frame, 400066, false); // The phone opens: it begins dark
    for (int n = 0; n < COUNT(first); ++n) assert(!lit_part("04:58", first[n], shown_top));
    for (int i = 240 * 286; i < 240 * 320; ++i) assert(!frame[i]); // Nothing over the keys
    puts("OPENFLIP_RAIN_OK");
}
