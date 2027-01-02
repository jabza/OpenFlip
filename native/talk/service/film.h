// The phone's video chip, for films that come as a stream. Like the decoder's
// test in native/probe/v4l2-decode.c, but with a picture for each call.
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct film;
struct film_picture {
    const uint8_t *luma, *chroma;   // NV12. It lasts until film_give().
    int stride, width, height, index;
    int64_t when;                   // As it was given to film_put()
};

bool film_there(void);              // The chip is on and takes H.264
struct film *film_open(int width, int height);  // NULL if it can't
void film_close(struct film *f);
bool film_room(struct film *f);     // film_put() would take something
bool film_put(struct film *f, const uint8_t *data, unsigned bytes, int64_t when); // One whole coded picture
bool film_end(struct film *f);      // No more comes. The rest follows.
bool film_jump(struct film *f);     // Forgets everything and starts again at a key picture
int film_take(struct film *f, int timeout, struct film_picture *out); // 1, 0 for not yet, 2 for the end, -1 for a failure
void film_give(struct film *f, int index);
