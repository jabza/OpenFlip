/* One-shot, little-endian RGB565 diagnostic screen. Never change the video mode. */
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

enum { W = 240, H = 320 };
static uint8_t screen[H][W][2];

/* The last visible byte must be inside video memory, even when panned. */
static size_t map_size(const struct fb_fix_screeninfo *f, const struct fb_var_screeninfo *v)
{
    if (f->type != FB_TYPE_PACKED_PIXELS || f->visual != FB_VISUAL_TRUECOLOR ||
        v->grayscale || v->nonstd || v->rotate || (v->vmode & FB_VMODE_YWRAP) ||
        v->xres != W || v->yres != H ||
        (v->bits_per_pixel != 16 && v->bits_per_pixel != 32))
        return 0;
    const struct fb_bitfield fields[] = {v->red, v->green, v->blue, v->transp};
    uint32_t used = 0;
    for (unsigned i = 0; i < 4; i++) {
        const struct fb_bitfield c = fields[i];
        if (i == 3 && !c.length) continue;
        if (!c.length || c.length > 16 || c.msb_right ||
            c.offset > v->bits_per_pixel - c.length) return 0;
        uint32_t mask = ((1u << c.length) - 1) << c.offset;
        if (used & mask) return 0;
        used |= mask;
    }
    uint64_t right = (uint64_t)v->xoffset + W;
    uint64_t bottom = (uint64_t)v->yoffset + H;
    if (right > v->xres_virtual || bottom > v->yres_virtual) return 0;
    uint64_t row_end = right * (v->bits_per_pixel / 8);
    if (row_end > f->line_length) return 0;
    uint64_t end = (bottom - 1) * f->line_length + row_end;
    return end <= f->smem_len ? (size_t)end : 0;
}

static uint32_t component(unsigned value, unsigned max, struct fb_bitfield c)
{
    if (!c.length) return 0;
    return ((value * ((1u << c.length) - 1) + max / 2) / max) << c.offset;
}

static void draw(uint8_t *out, const struct fb_fix_screeninfo *f,
                 const struct fb_var_screeninfo *v, unsigned bar)
{
    unsigned bytes = v->bits_per_pixel / 8;
    uint32_t r[32], g[64], b[32], opaque = component(1, 1, v->transp);
    for (unsigned i = 0; i < 32; i++) {
        r[i] = component(i, 31, v->red);
        b[i] = component(i, 31, v->blue);
    }
    for (unsigned i = 0; i < 64; i++) g[i] = component(i, 63, v->green);
    for (unsigned y = 0; y < H; y++) {
        uint8_t *row = out + (v->yoffset + y) * f->line_length + v->xoffset * bytes;
        for (unsigned x = 0; x < W; x++) {
            unsigned p = screen[y][x][0] | (screen[y][x][1] << 8);
            if (y < 4 && x < bar) p = 0xffff;
            uint32_t pixel = opaque | r[p >> 11] | g[(p >> 5) & 63] | b[p & 31];
            for (unsigned j = 0; j < bytes; j++) row[x * bytes + j] = (uint8_t)(pixel >> (8 * j));
        }
    }
}

static int self_test(void)
{
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "display test failed: %s\n", #expr); return 1; } } while (0)
    struct fb_fix_screeninfo f = {.type = FB_TYPE_PACKED_PIXELS, .visual = FB_VISUAL_TRUECOLOR,
        .line_length = 486, .smem_len = 486 * (H + 1)};
    struct fb_var_screeninfo v = {.xres = W, .yres = H, .xres_virtual = W + 1,
        .yres_virtual = H + 1, .xoffset = 1, .yoffset = 1, .bits_per_pixel = 16,
        .red = {11,5,0}, .green = {5,6,0}, .blue = {0,5,0}};
    uint8_t *fake = malloc(4 * W * H);
    CHECK(fake);
    memset(fake, 0x5a, 4 * W * H);
    screen[0][0][1] = 0xf8;
    screen[0][1][0] = 0xe0;
    screen[0][1][1] = 7;
    screen[H-1][W-1][0] = 31;
    size_t end = map_size(&f, &v);
    CHECK(end == f.smem_len - 4);
    draw(fake, &f, &v, 0);
    CHECK(fake[487] == 0x5a && !memcmp(fake + 488, "\x00\xf8\xe0\x07", 4));
    CHECK(fake[968] == 0x5a && fake[end-2] == 31 && fake[end] == 0x5a);
    f.smem_len = (uint32_t)end - 1;
    CHECK(!map_size(&f, &v));
    v.xoffset = v.yoffset = 0;
    v.bits_per_pixel = 32;
    v.red.offset = 0; v.green.offset = 8; v.blue.offset = 16;
    v.red.length = v.green.length = v.blue.length = 8;
    v.transp = (struct fb_bitfield){24,8,0};
    f.line_length = W * 4;
    f.smem_len = H * f.line_length;
    CHECK(map_size(&f, &v) == f.smem_len);
    draw(fake, &f, &v, 0);
    CHECK(!memcmp(fake, "\xff\x00\x00\xff\x00\xff\x00\xff", 8));
    CHECK(!memcmp(fake + f.smem_len - 4, "\x00\x00\xff\xff", 4));
    draw(fake, &f, &v, 8);
    CHECK(fake[31] == 255 && fake[30] == 255 && fake[32] == 0 && fake[4*W*4] == 0);
    free(fake);
    f.line_length--;
    CHECK(!map_size(&f, &v));
    f.line_length++;
    v.xoffset = UINT32_MAX;
    CHECK(!map_size(&f, &v));
    v.xoffset = 0;
    v.blue.offset = 8;
    CHECK(!map_size(&f, &v));
    v.blue.offset = 30;
    CHECK(!map_size(&f, &v));
    v.blue.offset = 16;
    v.yres = 240;
    CHECK(!map_size(&f, &v));
    puts("OPENFLIP_DISPLAY_OK");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--self-test")) return self_test();
    if (argc < 2 || argc > 3) {
        fputs("Usage: openflip-display FILE.rgb565 [EVENT_COUNT] | --self-test\n", stderr);
        return 2;
    }
    unsigned bar = 0;
    if (argc == 3) {
        errno = 0;
        char *end;
        unsigned long n = strtoul(argv[2], &end, 10);
        if (errno || *end || argv[2][0] < '0' || argv[2][0] > '9' || n > UINT32_MAX) {
            fputs("Expected an unsigned event count\n", stderr);
            return 2;
        }
        bar = 8 * (1 + n % 30);
    }
    FILE *src = fopen(argv[1], "rb");
    if (!src) { perror("screen file"); return 10; }
    int valid = fread(screen, 1, sizeof screen, src) == sizeof screen &&
                fgetc(src) == EOF && !ferror(src);
    fclose(src);
    if (!valid) { fputs("Expected exactly 153600 RGB565 bytes\n", stderr); return 11; }
    int fd = open("/dev/fb0", O_RDWR);
    if (fd < 0) { perror("/dev/fb0"); return 12; }
    struct fb_fix_screeninfo f;
    struct fb_var_screeninfo v;
    if (ioctl(fd, FBIOGET_FSCREENINFO, &f) || ioctl(fd, FBIOGET_VSCREENINFO, &v)) {
        perror("framebuffer query");
        close(fd);
        return 13;
    }
    size_t length = map_size(&f, &v);
    if (!length) {
        fprintf(stderr, "Unsupported framebuffer %ux%u, %u bpp, stride %u\n",
                v.xres, v.yres, v.bits_per_pixel, f.line_length);
        close(fd);
        return 14;
    }
    // fbdev write() reports damaged rows to deferred-I/O SPI displays. Use
    // one complete frame when no panning, row padding or conversion is needed.
    if (!v.xoffset && !v.yoffset && f.line_length == W * v.bits_per_pixel / 8) {
        uint8_t *frame = malloc(length);
        if (frame) {
            draw(frame, &f, &v, bar);
            ssize_t written = write(fd, frame, length);
            free(frame);
            if (written == (ssize_t)length) {
                close(fd);
                return 0;
            }
        }
    }
    void *out = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (out == MAP_FAILED) { perror("framebuffer mmap"); return 15; }
    draw(out, &f, &v, bar);
    if (munmap(out, length)) { perror("framebuffer munmap"); return 16; }
    return 0;
}
