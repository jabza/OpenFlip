// The film on a page takes a way of its own to the screen. WebKit paints every
// picture of a video together with the page, on the thread that also runs the
// page's script, and on a page like YouTube that thread is busy for seconds.
//
// So WebKit leaves the video's box clear. film-sink.c, a part of GStreamer inside
// the web process, scales each picture to the size of that box and puts it into a
// file in memory. The host lays the newest one behind the page, so that the site's
// own buttons, shades and subtitles stay on top.
//
// A page may take over its web process. All that the host reads from there is two
// sizes and pixels, and it checks the sizes.
#pragma once
#include <stdatomic.h>
#include <stdint.h>
#include "frame.h"

#define FILM_ENV "OPENFLIP_FILM"            // where the file is
#define FILM_PIPE ".new"                    // and behind that name, the pipe
#define FILM_PLUGIN "libgstopenflipfilm.so"

enum film_fit { FILM_CONTAIN = 1, FILM_COVER, FILM_FILL };   // as object-fit in CSS
enum { FILM_PICTURES = 3 };                 // the sink fills one while the host reads the newest

struct film {
    _Atomic uint32_t wanted;                // by the host: fit, height and width of the box
    _Atomic uint32_t owner;                 // of several videos the one that started last
    _Atomic uint32_t count;                 // the newest is at count % FILM_PICTURES, 0 for none
    struct film_picture {
        uint32_t width, height;
        uint16_t pixels[WEB_PIXELS];
    } picture[FILM_PICTURES];
};

// Makes the file and the pipe in a folder of the host's own. NULL if it can't. The
// sink writes to the pipe for each new picture.
struct film *film_open(const char *path, int *pipe);

static inline uint32_t film_wanted(enum film_fit fit, int width, int height)
{
    return (uint32_t)fit << 20 | (uint32_t)height << 10 | (uint32_t)width;
}

// The part of the screen that a page gives to its film, in pixels. It may lie
// outside, or be larger than the screen.
struct film_box { int x, y, width, height; enum film_fit fit; };

// "X Y WIDTH HEIGHT FIT" from film.js, in the page's own units. False for none.
bool film_box_parse(const char *text, double zoom, struct film_box *box);

// The size to ask the sink for, on a page of that many rows. It never has to make more
// than a screen.
uint32_t film_size(const struct film_box *box, int rows);

// WebKit on other machines leaves the box black and not clear. Until a page has had
// something clear, take what is black in it for that. Letters and shades then look
// worse, as a film shows through the black in them.
void film_clear(const uint16_t *page, uint8_t *clear, size_t pixels);

// Lays the newest picture behind the page, where it's clear and in the box. False if
// there is none.
bool film_lay(const struct film *film, const struct film_box *box, uint16_t *screen, const uint8_t *clear, int rows);
