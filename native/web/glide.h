// A key that scrolls makes WebKit draw the page once, where it ends up. The
// shell finds out how far that is from the picture before, and moves the two
// past the screen as one strip. That costs WebKit nothing, goes as fast as the
// panel takes pictures, and goes on while the page's own script is busy.
//
// Keys may come faster than that. So each picture only says where to go next,
// and the speed stays: many keys become one movement.
//
// The page's script says how far it scrolled, but not in which picture that
// shows. So the pictures decide when and how far, and its word is for when they
// can't tell: a screen of photos that weren't there yet, or one that has little
// in common with the last. Without its word nothing moves. When the highlight
// goes from one button to another like it, the pictures look as if the two had
// moved.
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "frame.h"

enum { GLIDE_MS = 32, GLIDE_LINES = WEB_HEIGHT, GLIDE_PIECES = 4 };     // the panel takes 31 whole pictures a second
#define GLIDE_RATE 0.027f       // for each ms. Half of the way takes 62 ms and all but a hundredth 250

struct glide {
    // What was and will be on the screen, as far as two pictures reach. Its lines are rows, or columns if the
    // page goes sideways. A line's place counts on and on, and the strip starts again at its end.
    uint16_t strip[2 * WEB_PIXELS];
    bool on, across;
    struct glide_box { int left, top, right, bottom; } box;     // the part of the page that moves
    int rows, to;               // where the newest picture is
    float at, speed;            // where the screen is, and how fast it goes
    int64_t since, due;
};
// What the script said, less what was seen of it, and how many rows the bars have that stay above and below
struct glide_way { int x, y, top, bottom; };

static inline bool glide_plain(const uint16_t *a, const uint16_t *b, struct glide_box in)
{
    if (in.left >= in.right || in.top >= in.bottom) return true;
    uint16_t colour = a[in.top * WEB_WIDTH + in.left];
    for (int y = in.top; y < in.bottom; ++y)
        for (int x = in.left; x < in.right; ++x)
            if (a[y * WEB_WIDTH + x] != colour || b[y * WEB_WIDTH + x] != colour) return false;
    return true;
}

// The part that isn't the same in both pictures. Empty margins belong to it, as what moves comes through there.
// A bar that stays doesn't. False if nothing changed.
static inline bool glide_differs(const uint16_t *a, const uint16_t *b, int rows, struct glide_box *box)
{
    enum { ROW = WEB_WIDTH * sizeof *a };
    struct glide_box in = { WEB_WIDTH, 0, 0, rows };
    while (in.top < rows && !memcmp(a + in.top * WEB_WIDTH, b + in.top * WEB_WIDTH, ROW)) ++in.top;
    if (in.top == rows) return false;
    while (!memcmp(a + (in.bottom - 1) * WEB_WIDTH, b + (in.bottom - 1) * WEB_WIDTH, ROW)) --in.bottom;
    for (int y = in.top; y < in.bottom; ++y) {
        const uint16_t *p = a + y * WEB_WIDTH, *q = b + y * WEB_WIDTH;
        for (int x = 0; x < in.left; ++x) if (p[x] != q[x]) in.left = x;
        for (int x = WEB_WIDTH; x > in.right; --x) if (p[x - 1] != q[x - 1]) in.right = x;
    }
    if (glide_plain(a, b, (struct glide_box){ 0, in.top, in.left, in.bottom })) in.left = 0;
    if (glide_plain(a, b, (struct glide_box){ in.right, in.top, WEB_WIDTH, in.bottom })) in.right = WEB_WIDTH;
    if (glide_plain(a, b, (struct glide_box){ in.left, 0, in.right, in.top })) in.top = 0;
    if (glide_plain(a, b, (struct glide_box){ in.left, in.bottom, in.right, rows })) in.bottom = rows;
    *box = in;
    return true;
}

// A number for each piece of a line, and 0 for one that is like the line before, since that says nothing about
// where it is. Pieces, because the highlight's sides run through the lines of what it is around.
typedef uint32_t glide_marks[GLIDE_LINES][GLIDE_PIECES];
static inline void glide_mark(glide_marks marks, const uint16_t *page, struct glide_box in, bool across)
{
    memset(marks, 0, sizeof(glide_marks));
    int w = in.right - in.left, h = in.bottom - in.top;
    for (int y = 0; y < h; ++y) {
        const uint16_t *p = page + (in.top + y) * WEB_WIDTH + in.left;
        if (across) for (int x = 0, piece = y * GLIDE_PIECES / h; x < w; ++x) marks[x][piece] = (marks[x][piece] + p[x] + 1) * 16777619u;
        else for (int piece = 0, x = 0; piece < GLIDE_PIECES; ++piece) {
            uint32_t mark = 0;
            for (int end = w * (piece + 1) / GLIDE_PIECES; x < end; ++x) mark = (mark + p[x] + 1) * 16777619u;
            marks[y][piece] = mark;
        }
    }
    for (int i = (across ? w : h) - 1; i > 0; --i)
        for (int piece = 0; piece < GLIDE_PIECES; ++piece) if (marks[i][piece] == marks[i - 1][piece]) marks[i][piece] = 0;
}

// How much speaks for it that b is this many lines further on than a: what is there as well, less what isn't.
// 0 if that is no more than chance.
static inline int glide_match(glide_marks a, glide_marks b, int lines, int by)
{
    int same = 0, all = 0;
    for (int i = by < 0 ? -by : 0; i < lines && i + by < lines; ++i)
        for (int piece = 0; piece < GLIDE_PIECES; ++piece) {
            all += b[i][piece] != 0;
            same += b[i][piece] && b[i][piece] == a[i + by][piece];
        }
    return same < 12 || same * 5 < all * 2 ? 0 : 2 * same - all + 3 * GLIDE_LINES;
}

// Looks where the script said first, and then on the way there, as a picture can come between two keys. Only whether
// it stayed if the script said nothing. False if the pictures have too little in common.
static inline bool glide_shift(const uint16_t *a, const uint16_t *b, struct glide_box in, bool across, int said, int *by)
{
    static glide_marks was, is;
    int lines = across ? in.right - in.left : in.bottom - in.top, sure = 0;
    glide_mark(was, a, in, across);
    glide_mark(is, b, in, across);
    for (int all = !said; all < 2 && !sure; ++all) {
        int from = !said ? 0 : (all && said > 0 ? 0 : said) - 2, to = !said ? 0 : (all && said < 0 ? 0 : said) + 2;
        for (int i = from > -lines ? from : 1 - lines; i < lines && i <= to; ++i) {
            int match = glide_match(was, is, lines, i);
            if (match > sure || (match && match == sure && abs(i) < abs(*by))) sure = match, *by = i;
        }
    }
    return sure;
}

static inline int glide_line(const struct glide *g, int at)
{
    int all = 2 * (g->across ? WEB_WIDTH : g->rows);
    return (at % all + all) % all;
}

// Lines of a page, as it is on the screen, to the place on the strip where the page's first line is at `at`.
static inline void glide_keep(struct glide *g, const uint16_t *page, int at, int first, int end)
{
    for (int i = first; i < end; ++i) {
        int line = glide_line(g, at + i);
        if (!g->across) memcpy(g->strip + line * WEB_WIDTH, page + i * WEB_WIDTH, WEB_WIDTH * sizeof *page);
        else for (int y = 0; y < g->rows; ++y) g->strip[y * 2 * WEB_WIDTH + line] = page[y * WEB_WIDTH + i];
    }
}

static inline int glide_now(const struct glide *g) { return (int)lroundf(g->at); }

// One row of what is on the screen, if `page` is the newest picture.
static inline void glide_row(const struct glide *g, const uint16_t *page, int y, uint16_t *out)
{
    page += y * WEB_WIDTH;
    memcpy(out, page, WEB_WIDTH * sizeof *out);
    if (!g->on || y < g->box.top || y >= g->box.bottom) return;
    int left = g->box.left, width = g->box.right - left;
    if (!g->across) {
        memcpy(out + left, g->strip + glide_line(g, glide_now(g) + y) * WEB_WIDTH + left, (size_t)width * sizeof *out);
        return;
    }
    const uint16_t *row = g->strip + y * 2 * WEB_WIDTH;
    int from = glide_line(g, glide_now(g) + left), some = 2 * WEB_WIDTH - from < width ? 2 * WEB_WIDTH - from : width;
    memcpy(out + left, row + from, (size_t)some * sizeof *out);
    memcpy(out + left + some, row, (size_t)(width - some) * sizeof *out);
}

// A key was pressed, and the page looks like `b` instead of `a` now. It goes up or down, and sideways only with
// a key for that. If it didn't just move, the new picture is simply there.
static inline void glide_go(struct glide *g, const uint16_t *a, const uint16_t *b, int rows, bool sideways,
                            struct glide_way *said, int64_t now)
{
    struct glide_box in;
    if (g->on && rows != g->rows) g->on = false;
    if (!glide_differs(a, b, rows, &in)) return;
    int by = 0;
    bool across = false, sure = false;
    if (in.bottom - in.top >= 24 && (said->y || !said->x)) sure = glide_shift(a, b, in, false, said->y, &by);
    if (!sure && sideways && in.right - in.left >= 24 && (said->x || !said->y)) sure = glide_shift(a, b, in, across = true, said->x, &by);
    // A picture that came in, or a clock: the rest goes on.
    bool small = in.right - in.left < WEB_WIDTH / 2 || in.bottom - in.top < rows / (said->x && !said->y ? 4 : 2);
    if (!sure && !small && (said->x || said->y)) {
        across = !said->y;
        by = across ? said->x : said->y;
        sure = abs(by) < (across ? WEB_WIDTH : rows);
        said->x = said->y = 0;
    } else if (sure && by) {
        int *rest = across ? &said->x : &said->y;
        *rest = (by > 0) == (*rest > 0) && abs(by) < abs(*rest) ? *rest - by : 0;
    }
    // A bar that changed a little while it stayed isn't the same in both pictures, and would go along with the page.
    if (sure && by && said->top + said->bottom < rows / 2) {
        if (in.top < said->top) in.top = said->top;
        if (in.bottom > rows - said->bottom) in.bottom = rows - said->bottom;
        if (in.top >= in.bottom) sure = false;
    }
    if (abs(said->x) < 3) said->x = 0;      // the script counts in parts of a dot
    if (abs(said->y) < 3) said->y = 0;
    if (!sure && g->on && small) sure = true, by = 0;
    if (!sure || (g->on && by && across != g->across)) g->on = false;
    if (!sure || (!by && !g->on)) return;
    if (!g->on) {
        // All but the strip, which is large and gets what it needs below
        memset(&g->on, 0, sizeof *g - offsetof(struct glide, on));
        g->on = true;
        g->across = across;
        g->rows = rows;
        g->due = now;
        g->since = now - GLIDE_MS;      // the first step shows at once
        glide_keep(g, a, 0, across ? in.left : in.top, across ? in.right : in.bottom);
    } else if (by) {
        // What stood still until now and moves from here on is on the screen as it was in the last picture.
        int old[] = { glide_now(g), g->to };
        for (int i = 0; i < 2; ++i) {
            glide_keep(g, a, old[i], across ? in.left : in.top, across ? g->box.left : g->box.top);
            glide_keep(g, a, old[i], across ? g->box.right : g->box.bottom, across ? in.right : in.bottom);
        }
    }
    if (by) g->box = in;
    int lines = g->across ? WEB_WIDTH : rows;
    g->to += by;
    // The strip has room for two screens.
    if (g->at < g->to - lines + 1) g->at = (float)(g->to - lines + 1);
    if (g->at > g->to + lines - 1) g->at = (float)(g->to + lines - 1);
    glide_keep(g, b, g->to, g->across ? g->box.left : g->box.top, g->across ? g->box.right : g->box.bottom);
}

// The way from here to there as a spring goes it that doesn't swing. True if there is something new to see.
static inline bool glide_step(struct glide *g, int64_t now)
{
    if (!g->on || now < g->due) return false;
    float time = now - g->since < 100 ? (float)(now - g->since) : 100, rest = expf(-GLIDE_RATE * time);
    float far = g->at - (float)g->to, push = g->speed + GLIDE_RATE * far;
    g->at = (float)g->to + (far + push * time) * rest;
    g->speed = (g->speed - GLIDE_RATE * push * time) * rest;
    g->since = now;
    g->due = now - g->due < GLIDE_MS / 4 ? g->due + GLIDE_MS : now + GLIDE_MS;
    if (fabsf(g->at - (float)g->to) < 0.5f && fabsf(g->speed) < 0.02f) g->on = false;
    return true;
}
