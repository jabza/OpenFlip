#ifndef OPENFLIP_QR_INTERNAL_H
#define OPENFLIP_QR_INTERNAL_H

#include "decoder.h"
#include <quirc.h>
#include <stdbool.h>
#include <string.h>

static inline bool qr_dimensions(unsigned width, unsigned height)
{
    return width >= 21 && height >= 21 && width <= 1280 && height <= 1280 &&
           width * height <= 1280 * 720;
}

// Also where nothing reads the memory afterwards, which a plain memset wouldn't.
static inline void qr_erase(void *ptr, size_t size)
{
    memset(ptr, 0, size);
    __asm__ volatile("" : : "r"(ptr) : "memory");
}

// Read what is in the reader's own picture, quirc_begin(). It's used up then.
int qr_read(struct quirc *reader, struct qr_result *out);
int qr_process(struct quirc *reader, const uint8_t *pixels, unsigned stride, struct qr_result *out);

#endif
