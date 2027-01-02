#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../../native/web/frame.h"

enum { STRIDE = WEB_WIDTH * 4 + 13, BYTES = STRIDE * (WEB_HEIGHT - 1) + WEB_WIDTH * 4 };
static uint8_t src[BYTES];
static uint16_t dst[WEB_PIXELS + 1];

int main(void)
{
    memset(dst, 0x5a, sizeof(dst));
    assert(!web_copy_rgb565(dst, WEB_PIXELS - 1, src, BYTES, 240, 320, STRIDE));
    assert(!web_copy_rgb565(dst, WEB_PIXELS, src, BYTES - 1, 240, 320, STRIDE));
    assert(!web_copy_rgb565(dst, WEB_PIXELS, src, BYTES, 240, 320, 959));
    assert(!web_copy_rgb565(dst, WEB_PIXELS, src, BYTES, 240, 320, SIZE_MAX));
    assert(!web_copy_rgb565(dst, WEB_PIXELS, src, BYTES, 239, 320, STRIDE));
    assert(!web_copy_rgb565(dst, WEB_PIXELS, src, BYTES, 240, 321, STRIDE));
    assert(!web_copy_rgb565(NULL, WEB_PIXELS, src, BYTES, 240, 320, STRIDE));
    assert(!web_copy_rgb565(dst, WEB_PIXELS, NULL, BYTES, 240, 320, STRIDE));
    for (size_t i = 0; i <= WEB_PIXELS; ++i) assert(dst[i] == 0x5a5a);
    const uint8_t colors[][4] = {
        {0, 0, 255, 255}, {0, 255, 0, 255}, {255, 0, 0, 255},
        {0, 0, 0, 0}, {255, 255, 255, 255}, {0x48, 0x80, 0x20, 0x80},
    };
    const uint16_t expected[] = {0xf800, 0x07e0, 0x001f, 0, 0xffff, 0x2409};
    for (size_t y = 0; y < WEB_HEIGHT; ++y)
        for (size_t x = 0; x < WEB_WIDTH; ++x)
            memcpy(src + y * STRIDE + 4 * x, colors[(x + y) % 6], 4);
    assert(web_copy_rgb565(dst, WEB_PIXELS, src, BYTES, 240, 320, STRIDE));
    for (size_t y = 0; y < WEB_HEIGHT; ++y)
        for (size_t x = 0; x < WEB_WIDTH; ++x)
            assert(dst[y * WEB_WIDTH + x] == expected[(x + y) % 6]);
    assert(dst[WEB_PIXELS] == 0x5a5a);
    enum { SKIP = 16 * WEB_WIDTH, ROWS = WEB_HEIGHT - 16 };
    memset(dst, 0x5a, sizeof(dst));
    assert(!web_copy_rows(dst + SKIP, NULL, WEB_PIXELS - SKIP, src, BYTES, 240, 320, STRIDE, ROWS));
    assert(!web_copy_rows(dst + SKIP, NULL, WEB_PIXELS - SKIP - 1, src, BYTES, 240, ROWS, STRIDE, ROWS));
    static uint8_t clear[WEB_PIXELS];
    assert(web_copy_rows(dst + SKIP, clear, WEB_PIXELS - SKIP, src, BYTES, 240, ROWS, STRIDE, ROWS));
    assert(dst[SKIP - 1] == 0x5a5a && dst[SKIP] == 0xf800 && dst[WEB_PIXELS] == 0x5a5a);
    assert(!clear[2] && clear[3] == 255 && !clear[4] && clear[5] == 127 && clear[ROWS * WEB_WIDTH - 1] == 255 - colors[(ROWS + 238) % 6][3]);
    assert(!clear[ROWS * WEB_WIDTH]);
    puts("OPENFLIP_WEB_RGB565_OK");
    return 0;
}
