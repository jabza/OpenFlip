/* Offline: cc -std=c11 -Wall -Wextra -Werror tests/handset-draw.c -o /tmp/handset-draw */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <linux/fb.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <unistd.h>

static unsigned writes, fail_on, lights;
static int blanked = -1;

/* Simulate short writes on a driver that does not advance its file position. */
static ssize_t frame_write(int fd, const void *src, size_t size)
{
    if (++writes == fail_on) { errno = EIO; return -1; }
    return pwrite(fd, src, size > 733 ? 733 : size, lseek(fd, 0, SEEK_CUR));
}

#define write frame_write
// Notes how many writes had gone to the panel when its light changed.
static int panel_ioctl(int fd, unsigned long op, int value)
{
    (void)fd;
    if (op != FBIOBLANK) return -1;
    blanked = value;
    lights++;
    return 0;
}
#define ioctl(fd, op, arg) panel_ioctl(fd, op, (int)(intptr_t)(arg))
#include "../native/handset.c"
#undef ioctl
#undef write

static uint16_t image[WIDTH * HEIGHT];
static uint8_t screen[sizeof image * 2];
static struct fb_var_screeninfo mode = {
    .xres = WIDTH, .yres = HEIGHT, .bits_per_pixel = 16,
    .red = {11,5,0}, .green = {5,6,0}, .blue = {0,5,0}
};

static void begin(unsigned pitch)
{
    struct fb_fix_screeninfo f = {
        .type = FB_TYPE_PACKED_PIXELS, .visual = FB_VISUAL_TRUECOLOR,
        .line_length = pitch, .smem_len = sizeof screen
    };
    mode.xres_virtual = WIDTH + mode.xoffset;
    mode.yres_virtual = HEIGHT + mode.yoffset;
    assert(configure(&f, &mode));
    fb = memfd_create("handset-test", MFD_CLOEXEC);
    assert(fb >= 0);
    memset(screen, 0xa5, sizeof screen);
    assert(write(fb, screen, sizeof screen) == sizeof screen);
    assert(prepare_buffer() == 0);
    writes = fail_on = 0;
    ready = true;
}

static void check_screen(void)
{
    assert(pread(fb, screen, sizeof screen, 0) == sizeof screen);
    assert(!memcmp(screen, image, sizeof image));
}

int main(void)
{
    assert(!handset_self_test());
    for (int i = 0; i < INPUTS; i++) inputs[i].fd = -1;
    for (int i = 0; i < WIDTH * HEIGHT; i++) image[i] = i * 37 + 1;
    begin(2 * WIDTH);
    assert(rgb565 && !buffer && !mapped);
    assert(!handset_draw(image));
    check_screen();
    writes = 0;
    assert(!handset_draw(image) && !writes);
    image[18 * WIDTH - 1] ^= 0xffff;
    assert(!handset_draw(image) && writes == 1);
    check_screen();
    assert(!handset_draw(NULL) && !frame_valid);
    memset(image, 0, sizeof image);
    check_screen();
    // Off is black first. Then the next picture is complete before the light.
    image[5] = 0x4321;
    assert(!handset_draw(image) && !lights);
    assert(!handset_off() && lights == 1 && blanked == FB_BLANK_POWERDOWN);
    image[5] = 0;
    check_screen();
    assert(!handset_off() && lights == 1);
    writes = 0;
    image[7] = 0x1234;
    assert(!handset_draw(image) && writes && lights == 2 && blanked == FB_BLANK_UNBLANK);
    check_screen();
    assert(!handset_off() && !handset_draw(NULL) && lights == 4 && blanked == FB_BLANK_UNBLANK);
    memset(image, 0, sizeof image);
    // The cover can leave stale pixels even in the next frame's black rows.
    assert(pwrite(fb, "x", 1, 0) == 1);
    image[WIDTH] = 0x1234;
    assert(!handset_draw(image));
    check_screen();
    // A mid-transfer error must remap and repaint even undamaged rows.
    assert(pwrite(fb, "x", 1, 0) == 1);
    image[5 * WIDTH] = 1;
    image[6 * WIDTH] = 2;
    fail_on = writes + 2;
    assert(!handset_draw(image) && mapped);
    check_screen();
    handset_close();

    mode.xoffset = 2;
    mode.yoffset = 1;
    begin(2 * WIDTH + 13);
    assert(rgb565 && mapped);
    assert(!handset_draw(image));
    // Ensure partial damage touches only the final visible row, even with
    // odd pitch, panning in both directions and an intentionally stale row.
    buffer[start] = 0x5a;
    image[WIDTH * HEIGHT - 1] = 0xabcd;
    assert(!handset_draw(image) && !writes);
    assert(buffer[start] == 0x5a);
    buffer[start] = 0;
    assert(pread(fb, screen, sizeof screen, 0) == sizeof screen);
    for (size_t i = 0; i < sizeof screen; i++) {
        size_t y = i / stride, x = i % stride;
        uint8_t expected = 0xa5;
        if (y >= 1 && y <= HEIGHT && x >= 4 && x < 4 + WIDTH * 2)
            expected = ((uint8_t *)image)[(y - 1) * WIDTH * 2 + x - 4];
        assert(screen[i] == expected);
    }
    handset_close();

    mode.xoffset = mode.yoffset = 0;
    mode.red.offset = 0;
    mode.blue.offset = 11;
    image[0] = 0xf800;
    image[1] = 0x07e0;
    image[2] = 0x001f;
    begin(2 * WIDTH);
    assert(!rgb565 && !mapped && buffer && !handset_draw(image));
    uint16_t bgr[3];
    assert(pread(fb, bgr, sizeof bgr, 0) == sizeof bgr);
    assert(bgr[0] == 0x001f && bgr[1] == 0x07e0 && bgr[2] == 0xf800);
    handset_close();

    mode.bits_per_pixel = 32;
    mode.red = (struct fb_bitfield){16,8,0};
    mode.green = (struct fb_bitfield){8,8,0};
    mode.blue = (struct fb_bitfield){0,8,0};
    mode.transp = (struct fb_bitfield){24,8,0};
    begin(4 * WIDTH);
    assert(!rgb565 && !mapped && buffer && !handset_draw(image));
    uint32_t argb[3];
    assert(pread(fb, argb, sizeof argb, 0) == sizeof argb);
    assert(argb[0] == 0xffff0000 && argb[1] == 0xff00ff00 && argb[2] == 0xff0000ff);
    assert(!handset_draw(NULL));
    assert(pread(fb, argb, sizeof argb, 0) == sizeof argb && argb[1] == 0xff000000);
    handset_close();
    puts("OPENFLIP_HANDSET_DRAW_OK");
}
