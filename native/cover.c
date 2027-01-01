/* Opt-in Nokia 2720 Flip cover via the existing DRM MIPI DBI driver.
 * Wiring and timings checked against Bananarchy commit
 * 8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5, MANUAL.md (cover display),
 * overlay/rootfs/etc/bananarchy/cover-display.conf and the kernel backend
 * of src/bananarchy-daemons/bananarchy-cover-idle.c. No second SPI driver.
 * The external panel's vendor init file must be pinned by the image builder.
 */
#define _GNU_SOURCE
#include "cover.h"
#include "handset.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/gpio.h>
#include <linux/input.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define DT "/sys/firmware/devicetree/base/"
#define BL "/sys/class/backlight/backlight/"
#define CMD "/sys/kernel/debug/dri/0/command"
#define DPMS "/sys/class/drm/card0-SPI-1/dpms"
#define INIT "/lib/firmware/nokia,beatles-gc9305-ext-panel.bin"
enum { W = 240, INNER_H = 320, OUTER_H = 240, MUX = 13, RESET = 23 };
static int fb = -1, hall = -1, lines = -1;
static bool active, external;
static unsigned brightness;
static uint8_t firmware[49];
static uint32_t *frame;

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

static int present(unsigned height)
{
    size_t n = W * height * sizeof(*frame);
    /* Only the top 240 rows are valid with the external panel selected. */
    if (lseek(fb, 0, SEEK_SET) != 0 || write(fb, frame, n) != (ssize_t)n) return -1;
    if (fsync(fb) && errno != EINVAL) return -1;
    return 0;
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
        f.type != FB_TYPE_PACKED_PIXELS || f.visual != FB_VISUAL_TRUECOLOR ||
        f.line_length != W*4 || f.smem_len < W*INNER_H*4 ||
        v.xres != W || v.yres != INNER_H || v.bits_per_pixel != 32 ||
        v.xoffset || v.yoffset || v.rotate || v.nonstd || v.grayscale ||
        v.red.offset != 16 || v.green.offset != 8 || v.blue.offset != 0 ||
        v.red.length != 8 || v.green.length != 8 || v.blue.length != 8) goto fail;
    reason = 12;
    frame = malloc(W * INNER_H * sizeof(*frame));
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
        memset(frame, 0, W * INNER_H * sizeof(*frame));
        if (present(INNER_H)) goto fail;
        delay_ms(100);
        if (!shut() || init_outer()) goto fail;
    }
    for (unsigned i = 0; i < W * OUTER_H; i++) {
        unsigned p = pixels[i], r = p >> 11, g = (p >> 5) & 63, b = p & 31;
        frame[i] = ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
    }
    if (!shut() || present(OUTER_H)) goto fail;
    if (waking) {
        delay_ms(20);
        if (!shut() || put(CMD, "29") || light(true)) goto fail;
    }
    return 0;
fail:
    sleep_panels();
    return -1;
}
