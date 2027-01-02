// Where a film lands on the page, and what a page that has gone wrong can't do. See native/web/film.h.
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "../../native/web/film.h"

static uint16_t guarded[3 * WEB_PIXELS], *const screen = guarded + WEB_PIXELS;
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
    screen[0] = PAGE;
    assert(film_lay(film, &box, screen, 292) == expected);
    for (int i = -WEB_PIXELS; i < 2 * WEB_PIXELS; i++) {
        bool on = screen[i] & 0x8000;
        assert(!on || (i > 0 && i < 292 * WEB_WIDTH));
        count += on;
    }
    assert(screen[0] == PAGE);
    return count;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    struct film_box box;
    assert(film_box_parse("0 10.4 240 135 contain", 1, &box) && box.y == 10 && box.height == 135 && box.fit == FILM_CONTAIN);
    assert(film_box_parse("10 20 100 50 cover", 1.5, &box) && box.x == 15 && box.width == 150 && box.fit == FILM_COVER);
    assert(film_size(&box) == film_wanted(FILM_COVER, 150, 75));
    assert(film_box_parse("-100 0 480 640 fill", 1, &box) && film_size(&box) == film_wanted(FILM_FILL, 240, 320));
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
    // Sizes that only a page that has broken out would write.
    for (const uint32_t *bad = (const uint32_t[]){ 0, 241, 65536, 0xffffffff, 1 }; *bad != 1; bad++) {
        picture(film, *bad, 10);
        assert(!lay(film, (struct film_box){ 0, 0, 240, 135, FILM_CONTAIN }, false));
        picture(film, 10, *bad == 241 ? 321 : *bad);
        assert(!lay(film, (struct film_box){ 0, 0, 240, 135, FILM_CONTAIN }, false));
    }
    puts("OPENFLIP_FILM_OK");
    return 0;
}
