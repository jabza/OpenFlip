// Where a film lands on the page, and what a page that has gone wrong can't do. See native/web/film.h.
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../../native/web/film.h"

static uint16_t guarded[3 * WEB_PIXELS], *const screen = guarded + WEB_PIXELS;
static uint8_t clear[WEB_PIXELS];
enum { PAGE = 0x1111 };

static void picture(struct film *film, uint32_t width, uint32_t height)
{
    struct film_picture *p = &film->picture[1];
    film->count = 1;
    p->width = width;
    p->height = height;
    for (size_t i = 0; i < WEB_PIXELS; i++) p->pixels[i] = (uint16_t)(0x8000 | i);
}

// How many pixels of the screen show the film. None may lie outside it.
static int lay(const struct film *film, struct film_box box, bool expected)
{
    int count = 0;
    memset(guarded, 0, sizeof guarded);
    memset(clear, 255, sizeof clear);
    screen[0] = PAGE;
    clear[0] = 0;
    assert(film_lay(film, &box, screen, clear, 292) == expected);
    for (int i = -WEB_PIXELS; i < 2 * WEB_PIXELS; i++) {
        bool on = screen[i] & 0x8000;
        assert(!on || (i > 0 && i < 292 * WEB_WIDTH));
        count += on;
    }
    assert(screen[0] == PAGE);
    return count;
}

// A shade over the film in every strength, as WebKit leaves it: in the page's colour,
// dark by as much as it is clear. The same with and without NEON.
static void shade(const struct film *film, int width)
{
    struct film_box box = { 0, 0, width, 292, FILM_FILL };
    const uint16_t *in = film->picture[1].pixels;
    for (int i = 0; i < 292 * WEB_WIDTH; i++) {
        unsigned part = 255 - (clear[i] = (uint8_t)(i * 7 / 5));
        screen[i] = (uint16_t)((part >> 3) << 11 | (part / 3 >> 2) << 5 | part / 2 >> 3);
    }
    assert(film_lay(film, &box, screen, clear, 292));
    for (int i = 0; i < 292 * WEB_WIDTH; i++) {
        int x = i % WEB_WIDTH, y = i / WEB_WIDTH;
        if (x >= width) continue;
        uint16_t pixel = in[y * 240 + x * 240 / width];
        double c = clear[i] / 255.0, page = 1 - c;
        assert(abs((screen[i] >> 11) * 8 - (int)(page * 255 + c * (pixel >> 11) * 8)) <= 16);
        assert(abs((screen[i] >> 5 & 63) * 4 - (int)(page * 85 + c * (pixel >> 5 & 63) * 4)) <= 8);
        assert(abs((screen[i] & 31) * 8 - (int)(page * 127 + c * (pixel & 31) * 8)) <= 16);
        if (clear[i] == 255) assert(screen[i] == pixel);
    }
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    struct film_box box;
    assert(film_box_parse("0 10.4 240 135 contain", 1, &box) && box.y == 10 && box.height == 135 && box.fit == FILM_CONTAIN);
    assert(film_box_parse("10 20 100 50 cover", 1.5, &box) && box.x == 15 && box.width == 150 && box.fit == FILM_COVER);
    assert(film_size(&box, 292) == film_wanted(FILM_COVER, 150, 75));
    assert(film_box_parse("-100 0 480 640 fill", 1, &box) && film_size(&box, 292) == film_wanted(FILM_FILL, 240, 320));
    assert(film_box_parse("0 30 320 180 contain", 1, &box) && film_size(&box, 240) == film_wanted(FILM_CONTAIN, 320, 180));
    assert(film_size(&box, 320) == film_wanted(FILM_CONTAIN, 240, 135));
    for (const char **bad = (const char *[]){ "", "1 2 3", "0 0 0 10 fill", "0 0 -5 10 fill", "nan 0 10 10 fill", "0 inf 10 10 fill",
                                              "0 0 1e9 10 fill", NULL }; *bad; bad++)
        assert(!film_box_parse(*bad, 1, &box));

    char path[256];
    int wake;
    snprintf(path, sizeof path, "%s/film", argv[1]);
    for (int again = 0; again < 2; again++) {          // a second host finds the first one's files
        struct film *film = film_open(path, &wake);
        assert(film && !film->count);
        close(wake);
    }
    struct film *film = film_open(path, &wake);
    assert(film && !film_open("/nowhere/film", &wake));

    assert(!lay(film, (struct film_box){ 0, 0, 240, 135, FILM_CONTAIN }, false));
    picture(film, 240, 135);
    assert(lay(film, (struct film_box){ 0, 0, 240, 135, FILM_CONTAIN }, true) == 240 * 135 - 1);
    assert(screen[240 + 7] == (0x8000 | (240 + 7)));
    // In the middle of a taller box, and partly outside on every side.
    assert(lay(film, (struct film_box){ 0, 0, 240, 200, FILM_CONTAIN }, true) == 240 * 135);
    assert(!(screen[31 * 240] & 0x8000) && screen[32 * 240] & 0x8000);
    assert(lay(film, (struct film_box){ -40, -35, 240, 135, FILM_CONTAIN }, true) == 200 * 100 - 1);
    assert(lay(film, (struct film_box){ 200, 250, 240, 135, FILM_CONTAIN }, true) == 40 * 42);
    assert(!lay(film, (struct film_box){ 0, 500, 240, 135, FILM_CONTAIN }, true));
    // A paused film keeps its size while the box gets another one.
    assert(lay(film, (struct film_box){ 0, 0, 480, 270, FILM_CONTAIN }, true) == 240 * 270 - 1);
    assert(lay(film, (struct film_box){ 10, 10, 24, 14, FILM_FILL }, true) == 24 * 14);
    for (int i = 0; i < 2; i++) {
        picture(film, 240, 292);
        for (size_t j = 0; i && j < WEB_PIXELS; j++) film->picture[1].pixels[j] = (uint16_t)(j * 40503);
        shade(film, 240);
        shade(film, 200);
    }
    // Across the screen, on a page of 240 rows of 320.
    picture(film, 320, 180);
    memset(guarded, 0, sizeof guarded);
    memset(clear, 255, sizeof clear);
    assert(film_lay(film, &(struct film_box){ 0, 30, 320, 180, FILM_CONTAIN }, screen, clear, 240));
    const uint16_t *wide = film->picture[film->count % FILM_PICTURES].pixels;
    assert(!screen[30 * 320 - 1] && !memcmp(screen + 30 * 320, wide, 320 * 180 * 2) && !screen[210 * 320]);
    // Black counts as clear until something really was.
    const uint16_t page[] = { 0, 0x1234, 0 };
    uint8_t some[] = { 0, 0, 0 };
    film_clear(page, some, 3);
    assert(some[0] == 255 && !some[1] && some[2] == 255);
    some[0] = 0;
    film_clear(page, some, 3);
    assert(!some[0] && !some[1] && some[2] == 255);
    some[2] = 0;
    film_clear(page, some, 3);
    assert(!some[0] && !some[1] && !some[2]);
    // Sizes that only a page that has broken out would write.
    for (const uint32_t *bad = (const uint32_t[]){ 0, 321, 65536, 0xffffffff, 1 }; *bad != 1; bad++) {
        picture(film, *bad, 10);
        assert(!lay(film, (struct film_box){ 0, 0, 240, 135, FILM_CONTAIN }, false));
        picture(film, 10, *bad == 321 ? WEB_PIXELS / 10 + 1 : *bad);
        assert(!lay(film, (struct film_box){ 0, 0, 240, 135, FILM_CONTAIN }, false));
    }
    puts("OPENFLIP_FILM_OK");
    return 0;
}
