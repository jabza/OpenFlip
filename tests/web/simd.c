/* The same four jobs, plain and by hand with WebAssembly's 128-bit SIMD: mix two pictures,
 * compare two, multiply two matrices, and turn two channels into colours. Both give the same
 * sums. simd.html has both programs in it as base64 and shows how long each job takes:
 *
 *   clang --target=wasm32 -O2 [-msimd128] -fno-vectorize -fno-slp-vectorize -nostdlib \
 *       -ffreestanding -Wl,--no-entry -Wl,--strip-all -o NAME.wasm simd.c */
typedef unsigned char u8; typedef signed short i16; typedef unsigned u32;
#define N 65536
static u8 a[N], b[N], c[N * 4];
static float m[1024], n[1024], o[1024];
#define OUT(name) __attribute__((export_name(name)))
OUT("fill") void fill(void) { u32 x = 1; for (int i = 0; i < N; i++) { x = x * 1103515245 + 12345; a[i] = x >> 16; b[i] = x >> 24; }
    for (int i = 0; i < 1024; i++) m[i] = (float)(i % 37) * .25f, n[i] = (float)(i % 29) * .5f; }
static u32 sum(const void *p, int size) { const u32 *w = p; u32 s = 0; for (int i = 0; i < size / 4; i++) s = s * 31 + w[i]; return s; }
#ifdef __wasm_simd128__
#include <wasm_simd128.h>
#define V v128_t
static void blend(void) { V half = wasm_i16x8_splat(128);
    for (int i = 0; i < N; i += 16) { V p = wasm_v128_load(a + i), q = wasm_v128_load(b + i), k = wasm_u16x8_splat(90), l = wasm_u16x8_splat(166);
        V lo = wasm_i16x8_add(wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(p), k), wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(q), l));
        V hi = wasm_i16x8_add(wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(p), k), wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(q), l));
        wasm_v128_store(c + i, wasm_u8x16_narrow_i16x8(wasm_u16x8_shr(wasm_i16x8_add(lo, half), 8), wasm_u16x8_shr(wasm_i16x8_add(hi, half), 8))); } }
static u32 sad(void) { V s = wasm_i32x4_splat(0);
    for (int i = 0; i < N; i += 16) { V p = wasm_v128_load(a + i), q = wasm_v128_load(b + i);
        V d = wasm_v128_or(wasm_u8x16_sub_sat(p, q), wasm_u8x16_sub_sat(q, p));
        s = wasm_i32x4_add(s, wasm_u32x4_extadd_pairwise_u16x8(wasm_u16x8_extadd_pairwise_u8x16(d))); }
    return wasm_i32x4_extract_lane(s, 0) + wasm_i32x4_extract_lane(s, 1) + wasm_i32x4_extract_lane(s, 2) + wasm_i32x4_extract_lane(s, 3); }
static void matrix(void) { for (int i = 0; i < 32; i++) for (int j = 0; j < 32; j += 4) { V s = wasm_f32x4_splat(0);
    for (int k = 0; k < 32; k++) s = wasm_f32x4_add(s, wasm_f32x4_mul(wasm_f32x4_splat(m[i * 32 + k]), wasm_v128_load(n + k * 32 + j)));
    wasm_v128_store(o + i * 32 + j, s); } }
static void colour(void) { V full = wasm_i8x16_splat(-1);
    for (int i = 0; i < N; i += 8) { V y = wasm_u16x8_load8x8(a + i), u = wasm_i16x8_sub(wasm_u16x8_load8x8(b + i), wasm_i16x8_splat(128));
        V r = wasm_i16x8_add(y, wasm_i16x8_shr(wasm_i16x8_mul(u, wasm_i16x8_splat(90)), 6)), g = wasm_i16x8_sub(y, wasm_i16x8_shr(wasm_i16x8_mul(u, wasm_i16x8_splat(46)), 6)), bl = wasm_i16x8_add(y, wasm_i16x8_shr(wasm_i16x8_mul(u, wasm_i16x8_splat(113)), 6));
        V rb = wasm_u8x16_narrow_i16x8(r, bl), gg = wasm_u8x16_narrow_i16x8(g, g);
        V rg = wasm_i8x16_shuffle(rb, gg, 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23), ba = wasm_i8x16_shuffle(rb, full, 8, 16, 9, 17, 10, 18, 11, 19, 12, 20, 13, 21, 14, 22, 15, 23);
        wasm_v128_store(c + i * 4, wasm_i16x8_shuffle(rg, ba, 0, 8, 1, 9, 2, 10, 3, 11)); wasm_v128_store(c + i * 4 + 16, wasm_i16x8_shuffle(rg, ba, 4, 12, 5, 13, 6, 14, 7, 15)); } }
#else
static u8 clip(int x) { return x < 0 ? 0 : x > 255 ? 255 : (u8)x; }
static void blend(void) { for (int i = 0; i < N; i++) c[i] = (u8)((a[i] * 90 + b[i] * 166 + 128) >> 8); }
static u32 sad(void) { u32 s = 0; for (int i = 0; i < N; i++) { int d = a[i] - b[i]; s += (u32)(d < 0 ? -d : d); } return s; }
static void matrix(void) { for (int i = 0; i < 32; i++) for (int j = 0; j < 32; j++) { float s = 0; for (int k = 0; k < 32; k++) s += m[i * 32 + k] * n[k * 32 + j]; o[i * 32 + j] = s; } }
static void colour(void) { for (int i = 0; i < N; i++) { int y = a[i], u = b[i] - 128; c[i * 4] = clip(y + (u * 90 >> 6)); c[i * 4 + 1] = clip(y - (u * 46 >> 6)); c[i * 4 + 2] = clip(y + (u * 113 >> 6)); c[i * 4 + 3] = 255; } }
#endif
OUT("run") u32 run(int job, int times) { u32 s = 0; while (times--) switch (job) { case 0: blend(); break; case 1: s = sad(); break; case 2: matrix(); break; default: colour(); }
    return job == 1 ? s : job == 2 ? sum(o, sizeof o) : sum(c, job ? N * 4 : N); }
