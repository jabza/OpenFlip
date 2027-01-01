// Linux host test. No real device descriptors, panel commands or firmware.
#define _GNU_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static int fixture_open(const char *, int);
static ssize_t fixture_read(int, void *, size_t);
static ssize_t fixture_write(int, const void *, size_t);
static int fixture_ioctl(int, unsigned long, uintptr_t);
static off_t fixture_seek(int, off_t, int);
static int fixture_sync(int);
#define open fixture_open
#define read fixture_read
#define write fixture_write
#define ioctl(fd, req, arg) fixture_ioctl(fd, req, (uintptr_t)(arg))
#define close(fd) ((void)(fd))
#define lseek fixture_seek
#define fsync fixture_sync
#define nanosleep(req, rem) ((void)(req), (void)(rem), 0)
#define access(path, mode) (-1)
#include "../native/cover.c"

enum { FB = 101, HALL, CHIP, LINES, COMPAT, LIGHT, COMMAND, POWER };
static bool closed, mux, powered, interrupted, stall, wrong_seek;
static size_t offset, written, limit, block_size;
static unsigned syncs;
static uint8_t output[W * INNER_H * 4];

static int fixture_open(const char *path, int flags)
{
    if (!strcmp(path, "/sys/bus/gpio/devices/gpiochip0/of_node/compatible")) return COMPAT;
    if (!strcmp(path, DPMS)) return POWER;
    assert(flags & O_NOFOLLOW);
    if (!strcmp(path, "/dev/gpiochip0")) return CHIP;
    if (!strcmp(path, BL "brightness") || !strcmp(path, BL "bl_power")) return LIGHT;
    if (!strcmp(path, CMD)) return COMMAND;
    abort();
}

static ssize_t fixture_read(int fd, void *out, size_t size)
{
    assert(fd == COMPAT || fd == POWER);
    const char *s = fd == COMPAT ? "qcom,msm8909-tlmm" : powered ? "On" : "Off";
    assert(strlen(s) < size);
    memcpy(out, s, strlen(s)+1);
    return strlen(s)+1;
}

static int fixture_ioctl(int fd, unsigned long op, uintptr_t arg)
{
    if (fd == CHIP) {
        struct gpiohandle_request *r = (void *)arg;
        assert(op == GPIO_GET_LINEHANDLE_IOCTL && r->flags == GPIOHANDLE_REQUEST_OUTPUT);
        assert(r->lines == 2 && r->lineoffsets[0] == 13 && r->lineoffsets[1] == 23);
        assert(r->default_values[0] == 0 && r->default_values[1] == 1);
        r->fd = LINES;
    } else if (fd == LINES) {
        struct gpiohandle_data *d = (void *)arg;
        assert(op == GPIOHANDLE_SET_LINE_VALUES_IOCTL && d->values[1] == 1);
        mux = d->values[0];
    } else if (fd == HALL) {
        assert(op == EVIOCGSW(sizeof(unsigned long)));
        *(unsigned long *)arg = closed ? HANDSET_LID_MASK : 0;
    } else {
        assert(fd == FB && op == FBIOBLANK && !mux);
        powered = arg == FB_BLANK_UNBLANK;
    }
    return 0;
}

static off_t fixture_seek(int fd, off_t off, int whence)
{
    assert(fd == FB && whence == SEEK_SET && off >= 0 && (size_t)off == written);
    offset = (size_t)off;
    return wrong_seek ? off + 1 : off;
}

static ssize_t fixture_write(int fd, const void *data, size_t size)
{
    if (fd == LIGHT || fd == COMMAND) return size;
    assert(fd == FB && external == mux && size && offset + size == limit);
    if (stall) return 0;
    if (interrupted) { interrupted = false; errno = EINTR; return -1; }
    if (size > block_size) size = block_size;
    memcpy(output + offset, data, size);
    written += size; // Deliberately leave the file position unchanged.
    return size;
}

static int fixture_sync(int fd)
{
    assert(fd == FB && written == limit);
    ++syncs;
    return 0;
}

static void reset_io(size_t total, size_t step)
{
    memset(output, 0x5a, sizeof output);
    offset = written = syncs = 0;
    limit = total;
    block_size = step;
}

static void exercise(unsigned bytes)
{
    struct fb_fix_screeninfo f = {.type = FB_TYPE_PACKED_PIXELS, .visual = FB_VISUAL_TRUECOLOR,
        .line_length = W * bytes, .smem_len = W * INNER_H * bytes};
    struct fb_var_screeninfo v = {.xres = W, .xres_virtual = W, .yres = INNER_H, .yres_virtual = INNER_H,
        .bits_per_pixel = bytes * 8, .red = {11,5,0}, .green = {5,6,0}, .blue = {0,5,0}};
    if (bytes == 4) {
        v.red = (struct fb_bitfield){16,8,0};
        v.green = (struct fb_bitfield){8,8,0};
        v.blue.length = 8;
    }
    assert(format_bytes(&f, &v) == bytes);
    --f.smem_len;
    assert(!format_bytes(&f, &v));
    f.smem_len += 4096;
    assert(format_bytes(&f, &v) == bytes);
    ++f.line_length;
    assert(!format_bytes(&f, &v));
    --f.line_length;
#define REJECT(field, value) do { struct fb_var_screeninfo bad = v; bad.field = value; \
                                  assert(!format_bytes(&f, &bad)); } while (0)
    REJECT(bits_per_pixel, 24); REJECT(blue.offset, 1); REJECT(green.length, 5);
    REJECT(red.msb_right, 1); REJECT(transp.length, 8); REJECT(red.offset, 0);
    REJECT(xoffset, 1); REJECT(yoffset, 1); REJECT(yres_virtual, 239);
    REJECT(grayscale, 1); REJECT(rotate, 1); REJECT(vmode, FB_VMODE_YWRAP);

    pixel_bytes = format_bytes(&f, &v);
    frame = calloc(W * INNER_H, pixel_bytes);
    lines = claim_lines();
    assert(frame && lines == LINES);
    hall = HALL;
    fb = FB;
    closed = powered = active = true;
    reset_io(W * INNER_H * bytes, 1111);
    assert(present(frame, OUTER_H) == -1 && !written);
    assert(!present(frame, INNER_H) && syncs == 1);
    for (size_t j = 0; j < limit; ++j) assert(!output[j]);
    assert(!select_panel(true, false) && mux);
    assert(present(frame, INNER_H) == -1 && syncs == 1);

    static uint16_t input[W * OUTER_H];
    static const uint16_t rgb[] = {0, 0xffff, 0xf800, 0x07e0, 0x001f, 0x8410};
    static const uint32_t expanded[] = {0, 0xffffff, 0xff0000, 0xff00, 0xff, 0x848284};
    for (size_t i = 0; i < W * OUTER_H; ++i) input[i] = rgb[i % 6];
    for (int short_write = 0; short_write <= 1; ++short_write) {
        reset_io(sizeof input / 2 * bytes, short_write ? 449 : sizeof output);
        interrupted = short_write;
        assert(!cover_draw(input) && syncs == 1 && written == limit);
        for (size_t i = 0; i < W * OUTER_H; ++i) {
            uint32_t color = 0;
            memcpy(&color, output + i*bytes, bytes);
            assert(color == (bytes == 2 ? input[i] : expanded[i % 6]));
        }
        for (size_t i = limit; i < sizeof output; ++i) assert(output[i] == 0x5a);
    }
    reset_io(W * OUTER_H * bytes, 500);
    wrong_seek = true;
    assert(present(frame, OUTER_H) == -1 && !written);
    wrong_seek = false;
    stall = true;
    assert(cover_draw(input) == -1 && !written && !mux && !powered && !active);
    stall = false;
    closed = false;
    assert(cover_draw(input) == -1 && !mux);
    cover_close();
    assert(powered && !mux && !pixel_bytes && !frame);
}

int main(void)
{
    exercise(2);
    exercise(4);
    puts("OPENFLIP_COVER_FORMATS_OK");
    return 0;
}
