#ifndef OPENFLIP_PORTAL_H
#define OPENFLIP_PORTAL_H

#include "client.h"

/* The QEMU probe and the handset use the same signature of the saved page.
 * Require dark text, light paper and the green strip at the end of one frame. */
static inline bool portal_painted(const uint16_t *pixels, int rows)
{
    unsigned ink = 0, paper = 0, strip = 0;
    for (int y = 0; y < rows; y++) {
        for (int x = 0; x < WEB_WIDTH; x++) {
            uint16_t rgb = pixels[y * WEB_WIDTH + x];
            if (y < rows - 35) {
                if ((rgb & 0x7e0) < 0x320) ink++;
                if ((rgb & 0x7e0) >= 0x720) paper++;
            } else if (rgb == 0x0204) strip++;
        }
    }
    return ink > 100 && paper > 4000 && strip > 500;
}
#endif
