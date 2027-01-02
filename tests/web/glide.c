// How the shell moves a page that a key has scrolled: native/web/glide.h
#include "../../native/web/glide.h"
#include "../../native/web/link.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>

// A long page with lines of text, a bar that stays, a highlight and pictures, as WebKit would draw a part of it
enum { ROWS = WEB_PAGE_H, TEXT_H = 18, STRIP_TOP = 120, STRIP_H = 90 };
enum { BUTTON = 150, BUTTON_H = 42 };
static struct { int top, left, bar, marked, seed; bool strip, photos, buttons; } sight;
static unsigned mix(unsigned a, unsigned b) { a = (a ^ b * 0x9e3779b9u) * 0x85ebca6bu; a ^= a >> 15; a *= 0xc2b2ae35u; return a ^ a >> 13; }
static uint16_t dot(int x, int y)
{
    if (y < sight.bar) return x * 7 % 13 < 4 && y > 8 && y < sight.bar - 8 ? 0x1111 * (y % 9) : 0xffff;
    bool moves = !sight.strip || (y >= STRIP_TOP && y < STRIP_TOP + STRIP_H);
    int at = y + sight.top, across = x + (moves ? sight.left : 0), line = at / TEXT_H;
    if (sight.buttons && y >= BUTTON && y < BUTTON + 2 * BUTTON_H) {
        // Two whose text starts with the same words, and the highlight around one of them
        int in = (y - BUTTON) % BUTTON_H, which = (y - BUTTON) / BUTTON_H;
        int end = in < 18 ? in : 35 - in, round = end < 8 ? (8 - end) * (8 - end) / 8 : 0, side = (x < 120 ? x : 239 - x) - 8 - round;
        bool edge = end < 2 || side < 2;
        if (end < 0 || side < 0) return 0xffff;
        if (edge && sight.marked == at - in) return 0x0c3f;
        return in > 11 && in < 23 && x > 60 && x < 180 && mix((unsigned)in, (unsigned)(x + (x > 120 ? which * 9 : 0)) / 2) >> 30 ? 0xffff : 0x2104;
    }
    if (sight.marked && at >= sight.marked && at < sight.marked + 60 && (x < 3 || x > 236 || at < sight.marked + 3 || at > sight.marked + 56)) return 0x0c3f;
    if (sight.photos) return (uint16_t)(0x8000 | mix(mix((unsigned)at, (unsigned)across), (unsigned)sight.seed) >> 18);
    if ((x < 8 && !sight.strip) || at % TEXT_H > 11) return 0xffff;
    return mix(mix((unsigned)(line * TEXT_H + at % TEXT_H / 2), (unsigned)across / 3), (unsigned)sight.seed) >> 30 ? 0xffff : 0;
}
static void paint(uint16_t *out) { for (int i = 0; i < ROWS * WEB_WIDTH; ++i) out[i] = dot(i % WEB_WIDTH, i / WEB_WIDTH); }

static struct glide glide;
static uint16_t views[2][WEB_PIXELS], *is = views[0], *was = views[1];
static struct glide_way way;
static int64_t clock_ms;
static void seen(bool sideways)
{
    uint16_t *last = was;
    was = is;
    is = last;
    paint(is);
    glide_go(&glide, was, is, ROWS, sideways, &way, clock_ms);
}

// What is on the screen has to be the page as it is somewhere between, in each row. Says where.
static int between(int from, int to, bool across)
{
    static uint16_t row[WEB_WIDTH];
    int end = across ? sight.left : sight.top, *at = across ? &sight.left : &sight.top, step = from < to ? 1 : -1, found = INT_MIN;
    for (int i = from; found == INT_MIN && i != to + step; i += step) {
        *at = i;
        bool same = true;
        for (int y = 0; y < ROWS && same; ++y) {
            glide_row(&glide, is, y, row);
            for (int x = 0; x < WEB_WIDTH && same; ++x) same = row[x] == dot(x, y);
        }
        if (same) found = i;
    }
    *at = end;
    return found;
}

int main(void)
{
    // Up and down, by a little and by nearly a screen, with and without a bar
    static const int ways[] = { 20, 115, 174, 246, -246, -115, -7 };
    for (size_t i = 0; i < sizeof ways / sizeof *ways * 2; ++i) {
        sight.bar = i & 1 ? 37 : 0;
        sight.top = 1000;
        paint(is);
        sight.top += ways[i / 2];
        way.y = ways[i / 2];
        seen(false);
        int at = 1000, steps = 0;
        int64_t start = clock_ms;
        assert(glide.on && !way.y && between(at, at, false) == at);         // nothing has moved yet
        while (glide.on) {
            assert(!glide_step(&glide, glide.due - 1) && glide_step(&glide, clock_ms = glide.due));
            int next = between(at, sight.top, false);
            assert(next != INT_MIN && ++steps < 20);                // never back, and never anything else
            at = next;
        }
        assert(at == sight.top && clock_ms - start < 400 && (steps > 5 || abs(ways[i / 2]) < 20));
        clock_ms += 1000;
    }
    // A bar that grew or shrank while it stayed. The script says where it ends.
    for (int up = -1; up < 2; up += 2) {
        sight.top = 2000;
        sight.bar = up > 0 ? 30 : 37;
        paint(is);
        sight.top += up * 150;
        sight.bar = up > 0 ? 37 : 30;
        way.top = 37;
        way.y = up * 150;
        seen(false);
        assert(glide.on && glide.to == up * 150 && glide.box.top == 37 && glide.box.bottom == ROWS);
        way.top = 0;
        glide.on = false;
    }
    // Keys that come faster, and one back, are one movement. In the middle of it a picture comes in.
    sight.top = 1000;
    sight.bar = 0;
    paint(is);
    for (int i = 0, at = 1000, high = 0; i < 14; ++i) {
        int speed = 0, by = i < 9 ? 115 : -115;
        sight.top += by;
        way.y += by;
        seen(false);
        for (int64_t until = clock_ms + 90; glide.on && glide.due < until;) {
            glide_step(&glide, clock_ms = glide.due);
            int next = between(at - 200, at + 200, false);
            assert(next != INT_MIN);
            speed = next - at;
            at = next;
        }
        if (i > 2 && i < 9) assert(speed > 20 && speed < 60);       // dots for a picture, never a stop
        if (at > high) high = at;
        if (i == 13) assert(high < 1000 + 9 * 115 && sight.top == 1000 + 4 * 115);
    }
    while (glide.on) glide_step(&glide, clock_ms = glide.due);
    assert(between(sight.top, sight.top, false) == sight.top);
    // The highlight goes on to another line meanwhile, so the two don't have a whole row in common.
    sight.top = 1000;
    sight.marked = 1180;
    paint(is);
    way.y = 170;
    sight.top += 170;
    sight.marked = 1240;
    seen(false);
    assert(glide.on && glide.to == 170);
    // A spinner in a corner changes nothing about that. Another page ends it, and so does one of another size.
    glide_step(&glide, clock_ms = glide.due);
    memcpy(was, is, sizeof *views);
    for (int y = 200; y < 212; ++y) for (int x = 10; x < 22; ++x) is[y * WEB_WIDTH + x] = 0x3333;
    glide_go(&glide, was, is, ROWS, false, &way, clock_ms);
    assert(glide.on && glide.to == 170);
    sight.seed = 5;
    seen(false);
    assert(!glide.on);
    memcpy(was, is, sizeof *views);
    is[5000] ^= 1;
    glide_go(&glide, was, is, ROWS, false, &way, clock_ms);
    assert(!glide.on);
    // The highlight goes from one button to another like it, and back. Nothing scrolled, so nothing moves.
    sight.buttons = true;
    for (int i = 0; i < 6; ++i) {
        sight.marked = sight.top + BUTTON + (i & 1) * BUTTON_H;
        seen(i & 2);
        assert(!glide.on);
    }
    sight.buttons = false;
    sight.marked = 0;
    // The script said one way, and a part that came in looks as if it went the other
    sight.photos = false;
    sight.top = 1000;
    paint(is);
    sight.top -= 100;
    way.y = 100;
    seen(false);
    assert(glide.on && glide.to == 100);
    glide.on = false;
    // Sideways, only what goes that way, and only with a key for that
    sight.strip = true;
    sight.left = sight.marked = 0;
    for (int key = 0; key < 2; ++key) {
        sight.left = 0;
        paint(is);
        sight.left = 96;
        way.x = key ? 96 : 0;
        seen(key);
        assert(glide.on == key && (!key || (glide.across && glide.to == 96)));
    }
    for (int at = 0; glide.on; at = between(at, 96, true)) {
        glide_step(&glide, clock_ms = glide.due);
        assert(between(at, 96, true) != INT_MIN);
    }
    // Photos that weren't there yet have nothing in common with the last picture, so there the page's script is
    // believed. It is also right if two keys are in one picture, and only once.
    sight.strip = false;
    sight.photos = true;
    for (int key = 0; key < 2; ++key) {
        sight.top = 3000;
        paint(is);
        sight.top += 200;
        ++sight.seed;
        if (key) way.y = 100, way.y += 100;
        seen(false);
        assert(glide.on == key && !way.y && (!key || glide.to == 200));
    }
    // Further than a screen it is there at once.
    glide.on = false;
    way.y = ROWS;
    ++sight.seed;
    seen(false);
    assert(!glide.on && !way.y);
    puts("OPENFLIP_GLIDE_OK");
}
