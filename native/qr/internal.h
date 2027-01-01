#ifndef OPENFLIP_QR_INTERNAL_H
#define OPENFLIP_QR_INTERNAL_H

#include "decoder.h"
#include <quirc.h>
#include <stdbool.h>

static inline bool qr_dimensions(unsigned width, unsigned height)
{
    return width >= 21 && height >= 21 && width <= 1280 && height <= 1280 &&
           width * height <= 1280 * 720;
}

static inline void qr_erase(void *ptr, size_t size)
{
    volatile uint8_t *p = ptr;
    while (size--) *p++ = 0;
}

int qr_process(struct quirc *reader, const uint8_t *pixels, unsigned stride, struct qr_result *out);

#endif
