// Scales a film's picture to the phone's screen and its colours. GStreamer's own
// converter takes ten times as long for it on ARM, as it can do so much more.
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct film_scale {
    int width, height;                      // of the whole picture, which has half of that in colour
    double left, top, across, down;         // the part of it to show
    int out_width, out_height;
    bool pairs;                             // NV12 has both colours in one plane, I420 has two
    bool hd, full;                          // BT.709 instead of BT.601, and 0 to 255 instead of 16 to 235
};

struct film_scaler;
struct film_scaler *film_scaler_new(const struct film_scale *how);   // NULL if it can't
void film_scaler_free(struct film_scaler *s);

// Brightness, then both colours. Rows of the RGB565 picture follow each other without a gap.
void film_scaler_run(struct film_scaler *s, const uint8_t *const plane[3], const int stride[3], uint16_t *out);
