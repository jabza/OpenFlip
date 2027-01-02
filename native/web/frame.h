#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// WPE's little-endian ARGB8888 SHM holds premultiplied BGRA bytes. Copy
// synchronously into a caller-owned RGB565 phone surface before WPE reuses it.
// Flatten transparent content onto black, and say in `clear`, unless that's NULL,
// how much of each pixel was. Reject geometry changes and partial rows without
// ever displaying part of an untrusted or stale frame.
// The shell sends these on the same ordered socket as keypad packets.
// Neither value is a handset key or a URL.
enum { WEB_HIDE = 0xf0, WEB_SHOW = 0xf1 };
enum { WEB_WIDTH = 240, WEB_HEIGHT = 320, WEB_PIXELS = WEB_WIDTH * WEB_HEIGHT };

static inline bool web_copy_rows(uint16_t *dst, uint8_t *clear, size_t pixels, const uint8_t *src,
                                 size_t bytes, int width, int height, size_t stride, int rows)
{
    if (!dst || !src || rows < 2 || rows > WEB_HEIGHT || pixels < (size_t)rows * WEB_WIDTH ||
        width != WEB_WIDTH || height != rows || stride < WEB_WIDTH * 4 ||
        bytes < WEB_WIDTH * 4 || stride > (bytes - WEB_WIDTH * 4) / (rows - 1))
        return false;

    for (size_t y = 0; y < (size_t)rows; ++y) {
        const uint8_t *row = src + y * stride;
        for (size_t x = 0; x < WEB_WIDTH; ++x) {
            const uint8_t *p = row + 4 * x;
            *dst++ = ((uint16_t)(p[2] & 0xf8) << 8) |
                     ((uint16_t)(p[1] & 0xfc) << 3) | (p[0] >> 3);
        }
        for (size_t x = 0; clear && x < WEB_WIDTH; ++x) *clear++ = 255 - row[4 * x + 3];
    }
    return true;
}

static inline bool web_copy_rgb565(uint16_t *dst, size_t pixels, const uint8_t *src,
                                   size_t bytes, int width, int height, size_t stride)
{
    return web_copy_rows(dst, NULL, pixels, src, bytes, width, height, stride, WEB_HEIGHT);
}
