// The film's scaler on pictures of many shapes. The sums that come out must be the same with NEON and without, so
// tests/web/film-scale.py builds this twice.
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "../../native/web/film-scale.h"

// Memory that ends right where a page does that nobody may read.
static uint8_t *at_the_edge(size_t size)
{
    size_t room = (size + 4095) / 4096 * 4096;
    uint8_t *m = mmap(NULL, room + 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(m != MAP_FAILED && !mprotect(m + room, 4096, PROT_NONE));
    return m + room - size;
}

static unsigned run(int w, int h, int ow, int oh, bool pairs, int look, double left, double top, double across, double down)
{
    int cw = (w + 1) / 2, ch = (h + 1) / 2, stride[3] = { w, pairs ? 2 * cw : cw, cw };
    uint8_t *plane[3] = { at_the_edge((size_t)(w * h)), at_the_edge((size_t)(stride[1] * ch)), at_the_edge((size_t)(cw * ch)) };
    unsigned seed = 1;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) plane[0][y * w + x] = look < 0 ? (uint8_t)((seed = seed * 1103515245 + 12345) >> 16) : (uint8_t)look;
    for (int i = 0; i < stride[1] * ch; i++) plane[1][i] = look < 0 ? (uint8_t)((seed = seed * 1103515245 + 12345) >> 16) : 128;
    for (int i = 0; i < cw * ch; i++) plane[2][i] = look < 0 ? (uint8_t)((seed = seed * 1103515245 + 12345) >> 16) : 128;
    struct film_scale how = { w, h, left, top, across, down, ow, oh, pairs, h > 576, false };
    struct film_scaler *s = film_scaler_new(&how);
    assert(s);
    uint16_t *out = (uint16_t *)(void *)at_the_edge((size_t)(ow * oh) * 2);
    film_scaler_run(s, (const uint8_t *const *)plane, stride, out);
    unsigned sum = 2166136261u;
    for (int i = 0; i < ow * oh; i++) sum = (sum ^ out[i]) * 16777619u;
    for (int i = 0; look == 235 && i < ow * oh; i++) assert(out[i] == 0xffff);
    film_scaler_free(s);
    return sum;
}

int main(void)
{
    static const int sizes[][4] = { { 426, 240, 240, 135 }, { 256, 144, 240, 135 }, { 640, 360, 240, 135 }, { 1280, 720, 240, 135 },
        { 1920, 1080, 240, 135 }, { 240, 426, 180, 320 }, { 160, 120, 240, 180 }, { 1, 1, 240, 135 }, { 7, 5, 3, 1 }, { 33, 17, 37, 19 },
        { 241, 135, 17, 240 }, { 16, 16, 1, 1 } };
    for (unsigned i = 0; i < sizeof sizes / sizeof *sizes; i++)
        for (int pairs = 0; pairs < 2; pairs++) {
            const int *z = sizes[i];
            printf("%d %d %d %d %d: %08x\n", z[0], z[1], z[2], z[3], pairs, run(z[0], z[1], z[2], z[3], pairs, -1, 0, 0, z[0], z[1]));
            run(z[0], z[1], z[2], z[3], pairs, 235, 0, 0, z[0], z[1]);     // white stays white
        }
    printf("middle: %08x\n", run(426, 240, 240, 200, true, -1, 69, 0, 288, 240));
    struct film_scale bad[] = { { 0, 1, 0, 0, 1, 1, 1, 1, 0, 0, 0 }, { 9999, 1, 0, 0, 1, 1, 1, 1, 0, 0, 0 }, { 10, 10, 5, 0, 6, 10, 1, 1, 0, 0, 0 },
                                { 10, 10, 0, 0, 10, 10, 0, 1, 0, 0, 0 }, { 10, 10, 0.0 / 1, -1, 10, 10, 1, 1, 0, 0, 0 } };
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) assert(!film_scaler_new(&bad[i]));
    return 0;
}
