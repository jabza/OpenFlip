#ifndef OPENFLIP_PORTAL_H
#define OPENFLIP_PORTAL_H

#include "client.h"

/* The QEMU probe and the handset use the same offline page signature.
 * Require dark text, light paper and the green strip in the same frame. */
static inline bool portal_painted(const uint16_t pixels[static WEB_PIXELS])
{
    unsigned ink = 0, paper = 0, strip = 0;
    for (int y = 0; y < 320; y++) {
        for (int x = 0; x < WEB_WIDTH; x++) {
            uint16_t rgb = pixels[y * WEB_WIDTH + x];
            if (y < 285) {
                if ((rgb & 0x7e0) < 0x320) ink++;
                if ((rgb & 0x7e0) >= 0x720) paper++;
            } else if (rgb == 0x0204) strip++;
        }
    }
    return ink > 100 && paper > 4000 && strip > 500;
}
#endif
