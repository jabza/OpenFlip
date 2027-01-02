// The rear camera driver's own tone and exposure code against a made-up sensor.
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define clamp(v, low, high) min(max(v, low), high)
#include "msm8905-cam-tone.h"

#ifdef WITH_QR
#include "internal.h"
#include "qrcodegen.h"
static const char text[] = "WIFI:T:SAE;S:OpenFlip test;P:correct horse;;";
#define HAVE_QR 1
#else
#define HAVE_QR 0
#endif

enum { W = 800, H = 600, STRIDE = 2000, FRAMES = 40, SETTLED = 30, STOPS = 8 };
enum kind { ROOM, PAPER, SCREEN, KINDS };
static const char *const names[KINDS] = { "room", "QR code on paper", "QR code on a screen in the dark" };

static float scene[H][W]; // light from each point, 1 is white paper
static u8 raw[2][STRIDE], rgb[H][W * 3];

static uint32_t noise_state = 1;
static float noise(void) // about normal, deviation 1
{
    float sum = 0;
    for (int i = 0; i < 4; i++) {
        noise_state = noise_state * 1664525u + 1013904223u;
        sum += (float)(noise_state >> 16) / 65536 - 0.5f;
    }
    return sum * 1.73f;
}

static void draw(enum kind kind)
{
    static float sharp[H][W];
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            sharp[y][x] = kind == SCREEN ? 0.002f : kind == PAPER ? 0.25f :
                (x / 100 + y / 100) % 5 ? 0.05f + 0.3f * (float)x / W : y < 150 ? 0.9f : 0.02f;
#ifdef WITH_QR
    if (kind != ROOM) {
        u8 temp[qrcodegen_BUFFER_LEN_MAX], qr[qrcodegen_BUFFER_LEN_MAX];
        assert(qrcodegen_encodeText(text, temp, qr, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true));
        int size = qrcodegen_getSize(qr), module = 340 / (size + 8), side = module * (size + 8);
        for (int y = 0; y < side; y++)
            for (int x = 0; x < side; x++)
                sharp[(H - side) / 2 + y][(W - side) / 2 + x] =
                    qrcodegen_getModule(qr, x / module - 4, y / module - 4) ?
                    (kind == PAPER ? 0.05f : 0.01f) : (kind == PAPER ? 0.85f : 1.0f);
    }
#else
    if (kind != ROOM)
        for (int y = 130; y < 470; y++)
            for (int x = 230; x < 570; x++) sharp[y][x] = (x / 9 + y / 9) % 2 ? 0.03f : 0.9f;
#endif
    for (int y = 0; y < H; y++) // a lens isn't perfect
        for (int x = 0; x < W; x++) {
            float sum = 0;
            for (int v = -1; v <= 1; v++)
                for (int u = -1; u <= 1; u++)
                    sum += sharp[clamp(y + v, 0, H - 1)][clamp(x + u, 0, W - 1)];
            scene[y][x] = sum / 9;
        }
}

#ifdef CAM_ANALOG_STEPS // the handset's driver also uses the sensor's amplifier
enum { LIGHT_TIMES = 8, LEAST = 90, MOST = 145 };
static u32 told(const struct cam_tone *t) { return cam_tone_sensor(t); }
static float amplifier(u32 set) { return (const float[]){ 1, 1.43f, 1.99f, 2.86f }[set >> 16]; }
static float analog(const struct cam_tone *t) { return amplifier(told(t)); }
#else
enum { LIGHT_TIMES = 4, LEAST = 80, MOST = 125 };
static u32 told(const struct cam_tone *t) { return t->lines; }
static float amplifier(u32 set) { (void)set; return 1; }
static float analog(const struct cam_tone *t) { (void)t; return 1; }
#endif

// `bright` is white paper's value above black at the mode table's 1152 lines.
// What the amplifier adds to the light it adds to its noise, but not to the reader's.
static u32 sensor(float light, float colour, float bright, u32 set, u32 black)
{
    float value = light * colour * bright * (float)(set & 0xffff) / 1152, times = amplifier(set);
    value = value * times + noise() * sqrtf(1.5f + value * 0.25f * times * times) + (float)black;
    return value < 0 ? 0 : value > 1023 ? 1023 : (u32)(value + 0.5f);
}

static void expose_rows(int y, float bright, u32 set, u32 black)
{
    static const float colour[2][2] = { { 0.5f, 1 }, { 1, 0.6f } }; // blue, green; green, red
    for (int row = 0; row < 2; row++)
        for (int group = 0; group < W / 2; group++) {
            u8 *out = raw[row] + group * 5;
            out[4] = 0;
            for (int i = 0; i < 4; i++) {
                u32 v = sensor(scene[y][group * 2 + i / 2], colour[row][i & 1], bright, set, black);
                out[i] = v >> 2;
                out[4] |= (u8)((v & 3) << (2 * i));
            }
        }
}

static u32 picture_mean(void) // as the driver weighs it, without the extra for bright parts
{
    uint64_t sum = 0, weight = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            u32 w = y >= H / 4 && y < H - H / 4 && x >= W / 4 && x < W - W / 4 ? 4 : 1;
            sum += w * (rgb[y][x * 3] + 2u * rgb[y][x * 3 + 1] + rgb[y][x * 3 + 2]) / 4;
            weight += w;
        }
    return (u32)(sum / weight);
}

static bool readable(void)
{
#ifdef WITH_QR
    static u8 gray[H * W];
    struct qr_result result;
    for (int i = 0; i < H * W; i++) { // as native/qr/camera.c makes it
        const u8 *p = rgb[0] + i * 3;
        gray[i] = (u8)((77u * p[0] + 150u * p[1] + 29u * p[2] + 128u) >> 8);
    }
    return qr_decode_gray(gray, W, H, W, &result) == 1 && result.length == strlen(text) &&
           !memcmp(result.data, text, result.length);
#else
    return true;
#endif
}

static void tables(void)
{
    static struct cam_tone t;
    cam_tone_reset(&t);
    assert(t.lines == 0x480 && cam_tone_blank(&t) == 0x200); // nothing changes until measured
    assert(t.table[1][184] >= 112 && t.table[1][184] <= 122); // an 18 percent grey card
    for (t.black = 0; t.black <= CAM_BLACK_MAX; t.black += 16)
        for (t.red = 256; t.red <= CAM_WB_MAX; t.red += 64)
            for (t.gain = 256; t.gain <= CAM_GAIN_MAX; t.gain += 128) {
                cam_tone_tables(&t);
                for (int c = 0; c < 3; c++) {
                    assert(t.table[c][0] == 0 && t.table[c][t.black] == 0);
                    assert(t.table[c][1023] >= 254); // burnt out is white, not a colour
                    for (int v = 1; v < 1024; v++) assert(t.table[c][v] >= t.table[c][v - 1]);
                }
            }
}

// `delay` is how many pictures late the sensor takes a new exposure.
static u32 run(enum kind kind, float bright, u32 black, int delay, bool report)
{
    static struct cam_tone t;
    u32 past[FRAMES + 1], moved = 0;
    cam_tone_reset(&t);
    for (int n = 0; n < FRAMES; n++) {
        u32 lines = t.lines, gain = t.gain, blank = cam_tone_blank(&t);
        assert(lines >= 4 && lines <= 4512 && blank >= 512 && blank <= 3328);
        assert(lines + 16 <= 1200 + blank && gain >= 256 && gain <= CAM_GAIN_MAX);
        assert(lines == 4512 || (gain <= 256 + 256 / lines && analog(&t) == 1)); // exposure first, gain for parts of a line
        assert(t.red >= 256 && t.red <= 640 && t.blue >= 256 && t.blue <= 640 && t.black <= 64);
        past[n] = told(&t);
        bool last = n == FRAMES - 1;
        for (int y = H; y--;) {
            if (!last && y % 8) continue;
            expose_rows(y, bright, past[max(n - delay, 0)], black);
            if (last) cam_tone_row(&t, raw[0], raw[1], rgb[H - 1 - y], W);
            if (y % 8 == 0) cam_tone_meter(&t, raw[0], raw[1], (u32)y, W, H);
        }
        cam_tone_update(&t);
        if (t.lines != lines || t.gain != gain) moved = (u32)n + 1;
    }
    u32 mean = picture_mean();
    if (moved > SETTLED) {
        fprintf(stderr, "%s at %g, delay %d: still moving at picture %u\n", names[kind], bright, delay, moved);
        exit(1);
    }
    bool darkest = t.lines == 4512 && (float)t.gain * analog(&t) > 256 * LIGHT_TIMES * 0.98f, brightest = t.lines == 4 && t.gain == 256;
    // Bright parts count for more, so a picture with many may end a little lower.
    if (!darkest && !brightest && (mean < LEAST || mean > MOST)) {
        fprintf(stderr, "%s at %g, delay %d: ends at %u\n", names[kind], bright, delay, mean);
        exit(1);
    }
    if (report) {
        bool now = kind == ROOM || readable();
        u32 lines = t.lines, gain = (u32)((float)t.gain * analog(&t));
        for (int y = H; y--;) { // what the old driver showed: 1152 lines, high bits as they are
            expose_rows(y, bright, 1152, black);
            for (int x = 0; x < W / 2; x++) {
                const u8 *a = raw[0] + x * 5, *b = raw[1] + x * 5;
                u8 *p = rgb[H - 1 - y] + (W / 2 - 1 - x) * 6;
                p[0] = b[3], p[1] = (u8)((a[3] + b[2]) >> 1), p[2] = a[2];
                p[3] = b[1], p[4] = (u8)((a[1] + b[0]) >> 1), p[5] = a[0];
            }
        }
        u32 old = picture_mean();
        bool before = kind == ROOM || readable();
        printf("%-32s white %7.1f: average %3u -> %3u, %4u lines, gain %.2f, settled after %2u%s\n",
               names[kind], bright, old, mean, lines, gain / 256.0, moved,
               kind == ROOM || !HAVE_QR ? "" : now ? before ? ", read before and now" : ", read now, not before" :
               before ? ", READ BEFORE, NOT NOW" : ", not read");
        // From a dim room upwards a code must be readable, and never be lost.
        assert(now || (bright < 16 && !before));
    }
    return mean;
}

int main(void)
{
    tables();
    for (int kind = 0; kind < KINDS; kind++) {
        draw((enum kind)kind);
        float bright = 4; // nearly nothing, up to sunlight
        // No screen is as bright as paper in the sun.
        for (int i = 0; i <= (kind == SCREEN ? 6 : STOPS); i++, bright *= 4)
            for (int delay = 0; delay < 3; delay++)
                run((enum kind)kind, bright, i % 2 ? 64 : 16, delay, delay == 1);
    }
    puts("OPENFLIP_CAMERA_EXPOSURE_OK");
}
