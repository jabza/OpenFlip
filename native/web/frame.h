#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

// WPE's little-endian ARGB8888 SHM holds premultiplied BGRA bytes. Copy
// synchronously into a caller-owned RGB565 phone surface before WPE reuses it.
// Flatten transparent content onto black, and say in `clear`, unless that's NULL,
// how much of each pixel was. Reject geometry changes and partial rows without
// ever displaying part of an untrusted or stale frame.
// The shell sends these on the same ordered socket as keypad packets.
// Neither value is a handset key or a URL.
enum { WEB_HIDE = 0xf0, WEB_SHOW = 0xf1 };
enum { WEB_WIDTH = 240, WEB_HEIGHT = 320, WEB_PIXELS = WEB_WIDTH * WEB_HEIGHT };

static inline void web_copy_row(uint16_t *dst, uint8_t *clear, const uint8_t *row)
{
    size_t x = 0;
#ifdef __ARM_NEON
    // What the GPU drew isn't cached, so read it once and in large pieces.
    for (; x + 16 <= WEB_WIDTH; x += 16) {
        uint8x16x4_t p = vld4q_u8(row + 4 * x);
        uint16x8_t low = vshll_n_u8(vget_low_u8(p.val[2]), 8), high = vshll_n_u8(vget_high_u8(p.val[2]), 8);
        low = vsriq_n_u16(low, vshll_n_u8(vget_low_u8(p.val[1]), 8), 5);
        high = vsriq_n_u16(high, vshll_n_u8(vget_high_u8(p.val[1]), 8), 5);
        vst1q_u16(dst + x, vsriq_n_u16(low, vshll_n_u8(vget_low_u8(p.val[0]), 8), 11));
        vst1q_u16(dst + x + 8, vsriq_n_u16(high, vshll_n_u8(vget_high_u8(p.val[0]), 8), 11));
        if (clear) vst1q_u8(clear + x, vmvnq_u8(p.val[3]));
    }
#endif
    for (; x < WEB_WIDTH; ++x) {
        const uint8_t *p = row + 4 * x;
        dst[x] = (uint16_t)((p[2] & 0xf8) << 8 | (p[1] & 0xfc) << 3 | p[0] >> 3);
        if (clear) clear[x] = 255 - p[3];
    }
}

static inline bool web_copy_rows(uint16_t *dst, uint8_t *clear, size_t pixels, const uint8_t *src,
                                 size_t bytes, int width, int height, size_t stride, int rows)
{
    if (!dst || !src || rows < 2 || rows > WEB_HEIGHT || pixels < (size_t)rows * WEB_WIDTH ||
        width != WEB_WIDTH || height != rows || stride < WEB_WIDTH * 4 ||
        bytes < WEB_WIDTH * 4 || stride > (bytes - WEB_WIDTH * 4) / (rows - 1))
        return false;

    for (size_t y = 0; y < (size_t)rows; ++y)
        web_copy_row(dst + y * WEB_WIDTH, clear ? clear + y * WEB_WIDTH : NULL, src + y * stride);
    return true;
}

static inline bool web_copy_rgb565(uint16_t *dst, size_t pixels, const uint8_t *src,
                                   size_t bytes, int width, int height, size_t stride)
{
    return web_copy_rows(dst, NULL, pixels, src, bytes, width, height, stride, WEB_HEIGHT);
}
