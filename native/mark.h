// Solid, integer-scaled version of the OpenFlip status mark from brand.h.
#ifndef OPENFLIP_MARK_H
#define OPENFLIP_MARK_H
#include <stdint.h>
#include "brand.h"

static inline void openflip_mark(uint16_t *frame, int width, int center_y, int scale, uint16_t color)
{
    int h = (int)(sizeof logo_rows / sizeof *logo_rows) * scale;
    int stroke = LOGO_STROKE * scale;
    int left = (width - LOGO_WIDTH * scale) / 2;
    for (int y = 0; y < h; ++y) {
        uint16_t *row = frame + (center_y - h / 2 + y) * width + left;
        int start = y < h / 2 ? y : h - 1 - y;
        for (int x = start; x < start + stroke; ++x) row[x] = color;
        if (y >= h - stroke)
            for (int x = LOGO_BAR * scale; x < LOGO_WIDTH * scale; ++x) row[x] = color;
    }
}
#endif
