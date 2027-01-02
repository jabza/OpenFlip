#include "film-scale.h"
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#if defined(__ARM_NEON) && !defined(FILM_PLAIN)
#include <arm_neon.h>
#define NEON 1
#else
#define NEON 0
#endif

// Every pixel is the sum of up to TAPS neighbours in a row, with weights that
// add up to ONE. The widest ones are for a picture of four times the size.
enum { TAPS = 8, ONE = 128, ROOM = 16, LARGEST = 4096 };

struct axis {
    int count, taps;                        // 4 or TAPS
    uint16_t *from;
    uint8_t *weight;                        // taps of them for each pixel
};

struct colours { uint8_t y, rv, bu, gy, gu, gv; uint16_t r, g, b; };

struct lines { int width, number[TAPS]; size_t pitch; uint8_t *data; };

struct film_scaler {
    struct film_scale how;
    struct lines lines[3];                  // the last rows of each plane
    struct axis x, y, colour_x, colour_y;
    struct colours colours;
    uint8_t *wide, *row, *part[2], *u, *v;  // rows before and after going across
};

static bool lines_make(struct lines *l, int width)
{
    l->width = width;
    l->pitch = ((size_t)width + ROOM + 63) & ~(size_t)63;
    return (l->data = calloc(TAPS, l->pitch));
}

static void axis_free(struct axis *a) { free(a->from); free(a->weight); }

// A triangle around the middle of each pixel, as wide as what it stands for.
static bool axis_make(struct axis *a, double from, double span, int size, int count)
{
    double ratio = span / count, half = fmin(fmax(ratio, 1), TAPS / 2);
    a->count = count;
    a->taps = half <= 2 ? 4 : TAPS;
    a->from = calloc((size_t)count + ROOM, sizeof *a->from);
    a->weight = calloc((size_t)(count + ROOM), (size_t)a->taps);
    if (!a->from || !a->weight) return false;
    for (int i = 0; i < count; i++) {
        double middle = from + (i + 0.5) * ratio - 0.5, part[TAPS] = { 0 }, sum = 0;
        int first = (int)floor(middle - half) + 1, base = first < 0 ? 0 : first;
        if (base > size - 1) base = size - 1;
        for (int k = 0; k < a->taps; k++) {
            int at = first + k;
            double w = 1 - fabs(at - middle) / half;
            if (w <= 0) continue;
            at = (at < 0 ? 0 : at > size - 1 ? size - 1 : at) - base;       // the edge goes on outside
            part[at] += w;
            sum += w;
        }
        uint8_t *weight = a->weight + i * a->taps;
        int left = ONE, most = 0;
        for (int k = 0; k < a->taps; k++) {
            weight[k] = (uint8_t)lround(part[k] / sum * ONE);
            left -= weight[k];
            if (weight[k] > weight[most]) most = k;
        }
        weight[most] = (uint8_t)(weight[most] + left);
        a->from[i] = (uint16_t)base;
    }
    return true;
}

static struct colours colours_for(bool hd, bool full)
{
    // In 64ths, and a little less than in the standards: red and blue end at 31
    // steps of 8 and green at 63 steps of 4, and the pattern in paint() adds the rest.
    static const uint8_t table[2][2][6] = {
        { { 73, 99, 126, 74, 25, 51 }, { 63, 87, 110, 64, 22, 45 } },
        { { 73, 112, 131, 74, 13, 34 }, { 63, 98, 115, 64, 12, 30 } },
    };
    const uint8_t *t = table[hd][full];
    int black = full ? 0 : 16;
    return (struct colours){ t[0], t[1], t[2], t[3], t[4], t[5], (uint16_t)(black * t[0] + 128 * t[1]),
                             (uint16_t)(128 * (t[4] + t[5]) - black * t[3]), (uint16_t)(black * t[0] + 128 * t[2]) };
}

// The weighted sum of some rows. Reads and writes up to 15 bytes more than asked.
static inline __attribute__((always_inline)) void blend(uint8_t *out, const uint8_t *const *row, const uint8_t *weight, int rows, int count)
{
#if NEON
    for (int x = 0; x < count; x += 16) {
        uint8x16_t in = vld1q_u8(row[0] + x);
        uint16x8_t low = vmull_u8(vget_low_u8(in), vdup_n_u8(weight[0]));
        uint16x8_t high = vmull_u8(vget_high_u8(in), vdup_n_u8(weight[0]));
        for (int k = 1; k < rows; k++) {
            in = vld1q_u8(row[k] + x);
            low = vmlal_u8(low, vget_low_u8(in), vdup_n_u8(weight[k]));
            high = vmlal_u8(high, vget_high_u8(in), vdup_n_u8(weight[k]));
        }
        vst1q_u8(out + x, vcombine_u8(vrshrn_n_u16(low, 7), vrshrn_n_u16(high, 7)));
    }
#else
    for (int x = 0; x < count; x++) {
        unsigned sum = ONE / 2;
        for (int k = 0; k < rows; k++) sum += row[k][x] * weight[k];
        out[x] = (uint8_t)(sum / ONE);
    }
#endif
}

// A row of the film, from a copy. A decoder's memory isn't cached and each row is needed
// for two or three rows of the screen. It may also end with the last row's last byte.
static const uint8_t *fetch(struct lines *l, int y, const uint8_t *plane, int stride)
{
    uint8_t *at = l->data + (size_t)(y % TAPS) * l->pitch;
    if (l->number[y % TAPS] != y) memcpy(at, plane + (ptrdiff_t)y * stride, (size_t)l->width);
    l->number[y % TAPS] = y;
    return at;
}

// Row y of the scaled picture, still as wide as the film.
static void down(const struct axis *a, int y, struct lines *l, const uint8_t *plane, int stride, uint8_t *out)
{
    const uint8_t *weight = a->weight + y * a->taps, *row[TAPS];
    uint8_t used[TAPS] = { 0 };
    int rows = 0;
    for (int k = 0; k < a->taps; k++) {
        if (!weight[k]) continue;
        row[rows] = fetch(l, a->from[y] + k, plane, stride);
        used[rows++] = weight[k];
    }
    switch (rows) {
    case 1: blend(out, row, used, 1, l->width); break;
    case 2: blend(out, row, used, 2, l->width); break;
    case 3: blend(out, row, used, 3, l->width); break;
    case 4: blend(out, row, used, 4, l->width); break;
    default: blend(out, row, used, rows, l->width);
    }
}

// Writes up to 7 bytes more than asked, and reads up to TAPS more.
static void across(const struct axis *a, const uint8_t *in, uint8_t *out)
{
    const uint16_t *from = a->from;
    const uint8_t *weight = a->weight;
#if NEON
    if (a->taps == 4) {
        for (int x = 0; x < a->count; x += 8, from += 8, weight += 32) {
            uint16x4_t sum[2];
            for (int k = 0; k < 2; k++) {
                const uint16_t *f = from + 4 * k;
                uint32x2_t one = vdup_n_u32(0), two = one;
                one = vld1_lane_u32((const uint32_t *)(const void *)(in + f[0]), one, 0);
                one = vld1_lane_u32((const uint32_t *)(const void *)(in + f[1]), one, 1);
                two = vld1_lane_u32((const uint32_t *)(const void *)(in + f[2]), two, 0);
                two = vld1_lane_u32((const uint32_t *)(const void *)(in + f[3]), two, 1);
                uint8x16_t w = vld1q_u8(weight + 16 * k);
                uint16x8_t a1 = vmull_u8(vreinterpret_u8_u32(one), vget_low_u8(w));
                uint16x8_t a2 = vmull_u8(vreinterpret_u8_u32(two), vget_high_u8(w));
                sum[k] = vpadd_u16(vpadd_u16(vget_low_u16(a1), vget_high_u16(a1)), vpadd_u16(vget_low_u16(a2), vget_high_u16(a2)));
            }
            vst1_u8(out + x, vrshrn_n_u16(vcombine_u16(sum[0], sum[1]), 7));
        }
        return;
    }
    for (int x = 0; x < a->count; x += 4, from += 4, weight += 32) {
        uint16x4_t pair[4];
        for (int k = 0; k < 4; k++) {
            uint16x8_t part = vmull_u8(vld1_u8(in + from[k]), vld1_u8(weight + 8 * k));
            pair[k] = vpadd_u16(vget_low_u16(part), vget_high_u16(part));
        }
        uint16x4_t sum = vpadd_u16(vpadd_u16(pair[0], pair[1]), vpadd_u16(pair[2], pair[3]));
        vst1_lane_u32((uint32_t *)(void *)(out + x), vreinterpret_u32_u8(vrshrn_n_u16(vcombine_u16(sum, sum), 7)), 0);
    }
#else
    for (int x = 0; x < a->count; x++, weight += a->taps) {
        unsigned sum = ONE / 2;
        for (int k = 0; k < a->taps; k++) sum += in[from[x] + k] * weight[k];
        out[x] = (uint8_t)(sum / ONE);
    }
#endif
}

// The screen has 32 steps of red and blue and 64 of green. A fine pattern
// between two steps hides the edges that a sky would have otherwise.
static const uint8_t pattern[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };

// Each colour is for two pixels. Writes exactly count of them.
static void paint(const struct colours *c, const uint8_t *y, const uint8_t *u, const uint8_t *v, int line, int count, uint16_t *out)
{
    const uint8_t *bump = pattern[line & 3];
    int x = 0;
#if NEON
    uint8_t coarse[8], fine[8];
    for (int k = 0; k < 8; k++) {
        coarse[k] = bump[k & 3] / 2;
        fine[k] = bump[k & 3] / 4;
    }
    const uint8x8_t dither = vld1_u8(coarse), dither_g = vld1_u8(fine), cy = vdup_n_u8(c->y), cg = vdup_n_u8(c->gy);
    const uint16x8_t br = vdupq_n_u16(c->r), bg = vdupq_n_u16(c->g), bb = vdupq_n_u16(c->b);
    for (; x + 16 <= count; x += 16) {
        uint8x8_t u8 = vld1_u8(u + x / 2), v8 = vld1_u8(v + x / 2);
        uint16x8_t red = vmull_u8(v8, vdup_n_u8(c->rv)), blue = vmull_u8(u8, vdup_n_u8(c->bu));
        uint16x8_t green = vmlal_u8(vmull_u8(u8, vdup_n_u8(c->gu)), v8, vdup_n_u8(c->gv));
        uint16x8x2_t r2 = vzipq_u16(red, red), g2 = vzipq_u16(green, green), b2 = vzipq_u16(blue, blue);
        uint8x16_t luma = vld1q_u8(y + x);
        for (int k = 0; k < 2; k++) {
            uint8x8_t light = k ? vget_high_u8(luma) : vget_low_u8(luma);
            uint16x8_t l = vmull_u8(light, cy);
            uint8x8_t r = vqrshrn_n_u16(vqsubq_u16(vaddq_u16(l, r2.val[k]), br), 6);
            uint8x8_t g = vqrshrn_n_u16(vqsubq_u16(vmlal_u8(bg, light, cg), g2.val[k]), 6);
            uint8x8_t b = vqrshrn_n_u16(vqsubq_u16(vaddq_u16(l, b2.val[k]), bb), 6);
            uint16x8_t pixel = vshll_n_u8(vqadd_u8(r, dither), 8);
            pixel = vsriq_n_u16(pixel, vshll_n_u8(vqadd_u8(g, dither_g), 8), 5);
            pixel = vsriq_n_u16(pixel, vshll_n_u8(vqadd_u8(b, dither), 8), 11);
            vst1q_u16(out + x + 8 * k, pixel);
        }
    }
#endif
    for (; x < count; x++) {
        int l = y[x] * c->y, cu = u[x / 2], cv = v[x / 2];
        int rgb[3] = { l + cv * c->rv - c->r, y[x] * c->gy + c->g - cu * c->gu - cv * c->gv, l + cu * c->bu - c->b };
        for (int k = 0; k < 3; k++) {
            rgb[k] = rgb[k] < 0 ? 0 : (rgb[k] + 32) / 64;
            rgb[k] = (rgb[k] > 255 ? 255 : rgb[k]) + bump[x & 3] / (k == 1 ? 4 : 2);
            if (rgb[k] > 255) rgb[k] = 255;
        }
        out[x] = (uint16_t)(rgb[0] >> 3 << 11 | rgb[1] >> 2 << 5 | rgb[2] >> 3);
    }
}

// Writes up to 15 bytes more than asked.
static void part_colours(const uint8_t *in, int count, uint8_t *u, uint8_t *v)
{
    int x = 0;
#if NEON
    for (; x < count; x += 16) {
        uint8x16x2_t both = vld2q_u8(in + 2 * x);
        vst1q_u8(u + x, both.val[0]);
        vst1q_u8(v + x, both.val[1]);
    }
#endif
    for (; x < count; x++) {
        u[x] = in[2 * x];
        v[x] = in[2 * x + 1];
    }
}

struct film_scaler *film_scaler_new(const struct film_scale *how)
{
    int half_width = (how->width + 1) / 2, half_height = (how->height + 1) / 2;
    if (how->width < 1 || how->height < 1 || how->width > LARGEST || how->height > LARGEST ||
        how->out_width < 1 || how->out_height < 1 || how->out_width > LARGEST || how->out_height > LARGEST ||
        !(how->left >= 0 && how->top >= 0 && how->across > 0 && how->down > 0) ||
        how->left + how->across > how->width + 0.01 || how->top + how->down > how->height + 0.01) return NULL;
    struct film_scaler *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->how = *how;
    s->colours = colours_for(how->hd, how->full);
    size_t in = (size_t)how->width + 2 * ROOM, out = (size_t)how->out_width + 2 * ROOM;
    s->wide = calloc(1, in);
    s->part[0] = calloc(1, in);
    s->part[1] = calloc(1, in);
    s->row = calloc(1, out);
    s->u = calloc(1, out);
    s->v = calloc(1, out);
    int colour = how->pairs ? 2 * half_width : half_width;
    if (lines_make(&s->lines[0], how->width) && lines_make(&s->lines[1], colour) && lines_make(&s->lines[2], colour) &&
        s->wide && s->part[0] && s->part[1] && s->row && s->u && s->v &&
        axis_make(&s->x, how->left, how->across, how->width, how->out_width) &&
        axis_make(&s->y, how->top, how->down, how->height, how->out_height) &&
        axis_make(&s->colour_x, how->left / 2, how->across / 2, half_width, (how->out_width + 1) / 2) &&
        axis_make(&s->colour_y, how->top / 2, how->down / 2, half_height, (how->out_height + 1) / 2)) return s;
    film_scaler_free(s);
    return NULL;
}

void film_scaler_free(struct film_scaler *s)
{
    if (!s) return;
    axis_free(&s->x);
    axis_free(&s->y);
    axis_free(&s->colour_x);
    axis_free(&s->colour_y);
    for (int i = 0; i < 3; i++) free(s->lines[i].data);
    free(s->wide);
    free(s->part[0]);
    free(s->part[1]);
    free(s->row);
    free(s->u);
    free(s->v);
    free(s);
}

void film_scaler_run(struct film_scaler *s, const uint8_t *const plane[3], const int stride[3], uint16_t *out)
{
    const struct film_scale *how = &s->how;
    int half = (how->width + 1) / 2;
    for (int i = 0; i < 3 * TAPS; i++) s->lines[i / TAPS].number[i % TAPS] = -1;
    for (int y = 0; y < how->out_height; y++) {
        if (!(y & 1)) {
            if (how->pairs) {
                down(&s->colour_y, y / 2, &s->lines[1], plane[1], stride[1], s->wide);
                part_colours(s->wide, half, s->part[0], s->part[1]);
            } else for (int k = 0; k < 2; k++)
                down(&s->colour_y, y / 2, &s->lines[1 + k], plane[1 + k], stride[1 + k], s->part[k]);
            across(&s->colour_x, s->part[0], s->u);
            across(&s->colour_x, s->part[1], s->v);
        }
        down(&s->y, y, &s->lines[0], plane[0], stride[0], s->wide);
        across(&s->x, s->wide, s->row);
        paint(&s->colours, s->row, s->u, s->v, y, how->out_width, out + (size_t)y * (size_t)how->out_width);
    }
}
