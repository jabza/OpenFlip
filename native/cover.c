/* Select exactly one backend at compile time. No runtime fallback. */
#define _GNU_SOURCE
#include "cover.h"
#include <fcntl.h>
#include <stdbool.h>
#include <sys/ioctl.h>
#include <unistd.h>

#ifdef OPENFLIP_COVER_DRIVER
#if OPENFLIP_COVER_DRIVER != 1 || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "Use OPENFLIP_COVER_DRIVER=1 on a little-endian target"
#endif
#include "../board/nokia-beatles/cover-driver/openflip-cover.h"
#include <linux/major.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

_Static_assert(OPENFLIP_COVER_SIDE == 240 && OPENFLIP_COVER_BYTES == 115200,
               "The shell draws tightly packed 240x240 RGB565 frames");

static int lease = -1;
static bool asleep;

static int release_lease(void)
{
    int fd = lease;
    lease = -1;
    asleep = false;
    return close(fd); // Linux releases the fd even on EINTR. Never retry.
}

int cover_open(void)
{
    if (lease >= 0) return 3;
    int fd = open("/dev/openflip-cover", O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) return 14;
    struct stat st;
    if (fstat(fd, &st) || !S_ISCHR(st.st_mode) || major(st.st_rdev) != MISC_MAJOR) {
        close(fd);
        return 15;
    }
    struct openflip_cover_caps caps = {0};
    if (ioctl(fd, OPENFLIP_COVER_GET_CAPS, &caps) ||
        caps.version != OPENFLIP_COVER_ABI || caps.width != OPENFLIP_COVER_SIDE ||
        caps.height != OPENFLIP_COVER_SIDE || caps.fourcc != OPENFLIP_COVER_RGB565 ||
        caps.frame_bytes != OPENFLIP_COVER_BYTES) {
        close(fd);
        return 16;
    }
    lease = fd;
    return 0;
}

void cover_close(void)
{
    if (lease < 0) return;
    if (!asleep) ioctl(lease, OPENFLIP_COVER_SLEEP, 0);
    release_lease();
}

int cover_draw(const uint16_t *pixels)
{
    if (lease < 0) return -1;
    if (!pixels) {
        if (asleep) return 0;
        if (ioctl(lease, OPENFLIP_COVER_SLEEP, 0)) {
            release_lease();
            return -1;
        }
        // Keep the panel parked and main damage suppressed until lid-open
        // or the shell explicitly asks for a fresh wake (e.g. a volume key).
        asleep = true;
        return 0;
    }
    if (asleep && (release_lease() || cover_open())) return -1;
    // Every write is one frame. Never send a tail or retry a rejected lease.
    if (write(lease, pixels, OPENFLIP_COVER_BYTES) != OPENFLIP_COVER_BYTES) {
        cover_close();
        return -1;
    }
    return 0;
}

#else

/* Diagnostic Nokia 2720 Flip cover via the existing DRM MIPI DBI driver.
 * Wiring and timings checked against Bananarchy commit
 * 8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5, MANUAL.md (cover display),
 * overlay/rootfs/etc/bananarchy/cover-display.conf and the kernel backend
 * of src/bananarchy-daemons/bananarchy-cover-idle.c. No second SPI driver.
 * The external panel's vendor init file must be pinned by the image builder.
 */
#include "handset.h"
#include <errno.h>
#include <linux/fb.h>
#include <linux/gpio.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DT "/sys/firmware/devicetree/base/"
#define BL "/sys/class/backlight/backlight/"
#define CMD "/sys/kernel/debug/dri/0/command"
#define DPMS "/sys/class/drm/card0-SPI-1/dpms"
#define INIT "/lib/firmware/nokia,beatles-gc9305-ext-panel.bin"
enum { W = 240, INNER_H = 320, OUTER_H = 240, MUX = 13, RESET = 23 };
static int fb = -1, hall = -1, lines = -1;
static bool active, external;
static unsigned brightness, pixel_bytes;
static uint8_t firmware[49];
static void *frame;

static void delay_ms(unsigned ms)
{
    struct timespec t = {.tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000L};
    while (nanosleep(&t, &t) && errno == EINTR) {}
}

static ssize_t read_node(const char *path, void *out, size_t size)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, out, size);
    close(fd);
    return n;
}

static bool matches(const char *path, const char *value)
{
    char str[96];
    size_t n = strlen(value);
    return n < sizeof str && read_node(path, str, sizeof str) > (ssize_t)n &&
        !memcmp(str, value, n) && (str[n] == 0 || str[n] == '\n');
}

static int put(const char *path, const char *s)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;
    size_t n = strlen(s);
    ssize_t done = write(fd, s, n);
    close(fd);
    return done == (ssize_t)n ? 0 : -1;
}

static int light(bool on)
{
    char value[8];
    snprintf(value, sizeof value, "%u", on ? brightness : 0);
    int a = put(BL "brightness", value);
    int b = put(BL "bl_power", on ? "0" : "4");
    return a || b ? -1 : 0;
}

static int power(bool on)
{
    if (ioctl(fb, FBIOBLANK, on ? FB_BLANK_UNBLANK : FB_BLANK_POWERDOWN)) return -1;
    for (int i = 0; i < 10; i++) {
        if (matches(DPMS, on ? "On" : "Off")) return 0;
        delay_ms(10);
    }
    return -1;
}

static int find_hall(void)
{
    for (int i = 0; i < 32; i++) {
        char path[40];
        snprintf(path, sizeof path, "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
        if (fd < 0) continue;
        unsigned long sw = 0;
        if (ioctl(fd, EVIOCGBIT(EV_SW, sizeof sw), &sw) >= 0 &&
            (sw & (1UL << SW_LID)) && (sw & (1UL << SW_KEYPAD_SLIDE))) return fd;
        close(fd);
    }
    return -1;
}

static bool shut(void)
{
    unsigned long sw = 0;
    return ioctl(hall, EVIOCGSW(sizeof sw), &sw) >= 0 && (sw & HANDSET_LID_MASK);
}

static int claim_lines(void)
{
    /* Match the SoC controller's OF node. Never assume a gpiochip number.
     * D/C (110) remains kernel-owned. GPIO21 is the tearing-effect signal. */
    for (int i = 0; i < 32; i++) {
        char path[96];
        snprintf(path, sizeof path, "/sys/bus/gpio/devices/gpiochip%d/of_node/compatible", i);
        if (!matches(path, "qcom,msm8909-tlmm")) continue;
        snprintf(path, sizeof path, "/dev/gpiochip%d", i);
        int chip = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (chip < 0) return -1;
        struct gpiohandle_request request = {
            .lineoffsets = { MUX, RESET }, .default_values = {0, 1},
            .flags = GPIOHANDLE_REQUEST_OUTPUT, .lines = 2,
            .consumer_label = "OpenFlip cover"
        };
        int rc = ioctl(chip, GPIO_GET_LINEHANDLE_IOCTL, &request);
        close(chip);
        return rc ? -1 : request.fd;
    }
    return -1;
}

static int select_panel(bool outer, bool reset)
{
    struct gpiohandle_data values = {.values = {outer, !reset}};
    if (ioctl(lines, GPIOHANDLE_SET_LINE_VALUES_IOCTL, &values)) return -1;
    external = outer;
    return 0;
}

/* The MIPI DBI file is supplied separately, never copied into this source.
 * Accept only the pinned 240x240 panel's format and record lengths. */
static bool load_init(void)
{
    uint8_t raw[sizeof firmware + 1];
    if (read_node(INIT, raw, sizeof raw) != (ssize_t)sizeof firmware ||
        memcmp(raw, "MIPI DBI\0\0\0\0\0\0\0\1", 16)) return false;
    static const uint8_t op[] = {0xfe,0xef,0x3a,0x35,0x2a,0x2b,0x2c,0,0x11,0x29,0x2c};
    static const uint8_t len[] = {0,0,1,1,4,4,0,1,0,0,0};
    size_t p = 16;
    for (size_t i = 0; i < sizeof op; i++) {
        if (raw[p] != op[i] || raw[p+1] != len[i]) return false;
        p += 2 + len[i];
    }
    if (p != sizeof firmware || raw[22] != 5 || raw[25] != 0 || raw[42] != 120 ||
        memcmp(raw+28, "\0\0\0\xef", 4) || memcmp(raw+34, "\0\0\0\xef", 4)) return false;
    memcpy(firmware, raw, sizeof firmware);
    return true;
}

static int init_outer(void)
{
    if (select_panel(true, false)) return -1;
    delay_ms(1);
    if (select_panel(true, true)) return -1;
    delay_ms(10);
    if (select_panel(true, false)) return -1;
    delay_ms(10);
    for (size_t i = 16; i < sizeof firmware;) {
        unsigned cmd = firmware[i++], n = firmware[i++];
        if (!cmd) {
            delay_ms(firmware[i++]);
            continue;
        }
        char line[16];
        snprintf(line, sizeof line, "%02x", cmd);
        for (unsigned j = 0; j < n; j++)
            snprintf(line+2+3*j, 4, " %02x", firmware[i++]);
        if (put(CMD, line)) return -1;
    }
    delay_ms(80);
    return 0;
}

/* These are the two packed DRM fbdev layouts for the single-panel tree.
 * The backing memory may be page-rounded, but neither row may be padded. */
static unsigned format_bytes(const struct fb_fix_screeninfo *f, const struct fb_var_screeninfo *v)
{
    if (f->type != FB_TYPE_PACKED_PIXELS || f->visual != FB_VISUAL_TRUECOLOR ||
        v->xres != W || v->yres != INNER_H || v->xres_virtual != W || v->yres_virtual != INNER_H ||
        v->xoffset || v->yoffset || v->rotate || v->nonstd || v->grayscale || v->vmode ||
        v->red.msb_right || v->green.msb_right || v->blue.msb_right ||
        v->transp.msb_right || v->transp.length || v->blue.offset) return 0;
    bool rgb565 = v->bits_per_pixel == 16 && v->red.offset == 11 && v->green.offset == 5 &&
                  v->red.length == 5 && v->green.length == 6 && v->blue.length == 5;
    bool xrgb = v->bits_per_pixel == 32 && v->red.offset == 16 && v->green.offset == 8 &&
                v->red.length == 8 && v->green.length == 8 && v->blue.length == 8;
    if (!rgb565 && !xrgb) return 0;
    unsigned bytes = rgb565 ? 2 : 4;
    return f->line_length == W * bytes && f->smem_len >= W * INNER_H * bytes ? bytes : 0;
}

static int present(const void *image, unsigned height)
{
    /* Never let a full-height transfer reach the 240-row outer controller. */
    if (!image || !pixel_bytes || height != (external ? OUTER_H : INNER_H)) return -1;
    size_t total = W * height * pixel_bytes;
    const uint8_t *src = image;
    for (size_t off = 0; off < total;) {
        if (off && external && !shut()) return -1;
        if (lseek(fb, (off_t)off, SEEK_SET) != (off_t)off) return -1;
        ssize_t n = write(fb, src + off, total - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0 || (size_t)n > total - off) return -1;
        off += (size_t)n;
    }
    int rc;
    do rc = fsync(fb); while (rc && errno == EINTR);
    return rc && errno != EINVAL ? -1 : 0;
}

static int sleep_panels(void)
{
    if (!active) return 0;
    int error = light(false);
    if (external) {
        if (put(CMD, "28")) error = -1;
        delay_ms(120);
        if (put(CMD, "10")) error = -1;
    }
    if (select_panel(false, false)) return -1;
    if (power(false)) return -1;
    active = false;
    return error;
}

void cover_close(void)
{
    if (lines >= 0) {
        sleep_panels();
        if (!select_panel(false, false)) {
            /* Restore both settings even if a stale DPMS readback caused
             * activation to fail. Never relight while the mux is unknown. */
            power(true);
            light(true);
        }
        close(lines);
    }
    if (fb >= 0) close(fb);
    if (hall >= 0) close(hall);
    free(frame);
    frame = NULL;
    pixel_bytes = 0;
    fb = hall = lines = -1;
    active = external = false;
}

int cover_open(void)
{
    if (lines >= 0) return 3;
    if (!matches(DT "compatible", "nokia,beatles") ||
        !matches(DT "soc@0/spi@78b9000/display@0/compatible", "nokia,beatles-gc9305-panel")) return 5;
    if (!matches(BL "max_brightness", "14")) return 6;
    if (!matches(DPMS, "On") || !access("/dev/fb1", F_OK)) return 7;
    if (access(CMD, W_OK)) return 8;
    if (!load_init()) return 9;
    char level[8] = {0};
    if (read_node(BL "brightness", level, sizeof level - 1) <= 0) return 6;
    brightness = (unsigned)strtoul(level, NULL, 10);
    if (!brightness || brightness > 14) return 6;
    int reason = 10;
    hall = find_hall();
    if (hall < 0 || !shut()) goto fail;
    delay_ms(20);
    if (!shut()) goto fail;
    reason = 11;
    fb = open("/dev/fb0", O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    struct fb_fix_screeninfo f;
    struct fb_var_screeninfo v;
    if (fb < 0 || ioctl(fb, FBIOGET_FSCREENINFO, &f) || ioctl(fb, FBIOGET_VSCREENINFO, &v) ||
        !(pixel_bytes = format_bytes(&f, &v))) goto fail;
    reason = 12;
    frame = calloc(W * INNER_H, pixel_bytes);
    if (!frame || (lines = claim_lines()) < 0) goto fail;
    reason = 13;
    if (light(false) || power(false) || !shut()) goto fail;
    return 0;
fail:
    cover_close();
    return reason;
}

int cover_draw(const uint16_t *pixels)
{
    if (lines < 0) return -1;
    if (!pixels) return sleep_panels();
    if (!shut()) goto fail;
    bool waking = !active;
    if (waking) {
        active = true;
        /* The normally-white main LCD must scan black while the external
         * panel uses the shared backlight. Keep the mux low until the main
         * DRM power transition and deferred full-frame update have settled. */
        if (select_panel(false, false) || power(true) || light(false)) goto fail;
        if (pixel_bytes == 4) memset(frame, 0, W * INNER_H * pixel_bytes);
        if (present(frame, INNER_H)) goto fail;
        delay_ms(100);
        if (!shut() || init_outer()) goto fail;
    }
    /* Native RGB565 needs no conversion. Its blank frame stays zero. */
    const void *image = pixels;
    if (pixel_bytes == 4) {
        uint32_t *expanded = frame;
        for (unsigned i = 0; i < W * OUTER_H; i++) {
            unsigned p = pixels[i], r = p >> 11, g = (p >> 5) & 63, b = p & 31;
            expanded[i] = ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
        }
        image = frame;
    }
    if (!shut() || present(image, OUTER_H)) goto fail;
    if (waking) {
        delay_ms(20);
        if (!shut() || put(CMD, "29") || light(true)) goto fail;
    }
    return 0;
fail:
    sleep_panels();
    return -1;
}

#endif
