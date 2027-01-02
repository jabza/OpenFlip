/* Direct I/O for the Nokia 2720 Flip (nokia,beatles). */
#define _GNU_SOURCE
#include "handset.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

enum { WIDTH = 240, HEIGHT = 320, INPUTS = 32 };
static struct pollfd inputs[INPUTS + 1 + HANDSET_SERVICES];
static bool gpio[INPUTS], dropped[INPUTS], closed, ready;
static bool monotonic[INPUTS];
static int64_t next_scan;
static int fb = -1;
static uint8_t *buffer;
static bool mapped, rgb565;
static size_t length, start, stride;
static unsigned bytes;
static uint32_t red[32], green[64], blue[32], opaque;
static uint16_t previous[WIDTH * HEIGHT];
static bool frame_valid, dark;

/* These keys act at once. Held for some time, they also give another one. The kernel
 * repeats only the keys of the matrix, so a held volume key gives itself again here. */
enum { TORCH_MS = 700, POWER_MS = 3000, VOLUME_MS = 400, VOLUME_AGAIN_MS = 120 };
static struct { int64_t at; unsigned source; enum handset_key key, gives; } hold;
static bool digit_holds;
static int64_t pressed;
static bool again;     // Not pressed, but still down
static unsigned presses;

void handset_digit_holds(bool enabled)
{
    if (digit_holds != enabled && hold.gives >= HS_HOLD_0 && hold.gives <= HS_HOLD_9) hold.at = 0;
    digit_holds = enabled;
}

int64_t handset_key_ms(void) { return pressed; }
bool handset_key_again(void) { return again; }
unsigned handset_presses(void) { return presses; }

static void cancel_source(unsigned source)
{
    if (hold.source == source) hold.at = 0;
}

static int key_wait(int wait, int64_t now)
{
    if (!hold.at) return wait;
    int64_t remaining = hold.at - now;
    if (remaining <= 0) return 0;
    return wait < 0 || remaining < wait ? (int)remaining : wait;
}

static bool is_volume(enum handset_key k) { return k == HS_VOLUME_UP || k == HS_VOLUME_DOWN; }

static enum handset_key take_hold(int64_t now)
{
    if (!hold.at || now < hold.at) return HS_NONE;
    pressed = hold.at;
    hold.at = 0;
    if (is_volume(hold.gives)) {
        again = true;
        hold.at = now + VOLUME_AGAIN_MS;
    }
    return hold.gives;
}

static enum handset_key key_event(unsigned source, enum handset_key k, int value, int64_t now)
{
    bool digit = k >= HS_DIGIT_0 && k <= HS_DIGIT_9;
    if (k == HS_NONE || (digit && digit_holds && closed)) return HS_NONE;
    if (!value && hold.source == source && hold.key == k) {
        // The times of both events count, however late they are read.
        enum handset_key held = take_hold(now);
        if (k == HS_SIDE && hold.at) held = HS_TAP;
        hold.at = 0;
        return held;
    }
    if (value != 1 && !(value == 2 && k >= HS_UP && k <= HS_RIGHT)) return HS_NONE;
    pressed = now;
    again = value == 2;
    presses += !again;
    hold.at = 0; // Another key went down before this one was up
    hold.source = source;
    hold.key = k;
    if (k == HS_SIDE) {
        hold.at = now + TORCH_MS;
        hold.gives = HS_TORCH;
    } else if (k == HS_END) {
        hold.at = now + POWER_MS;
        hold.gives = HS_POWER;
    } else if (is_volume(k)) {
        hold.at = now + VOLUME_MS;
        hold.gives = k;
    } else if (digit && digit_holds) {
        hold.at = now + KEY_HOLD_MS;
        hold.gives = HS_HOLD_0 + k - HS_DIGIT_0;
    }
    return k;
}

/* The board DT calls two keys KEY_POWER: the End key at the PMIC, which ends a
 * call and powers the phone, and the side button among the GPIO keys. It calls
 * the envelope KEY_CAMERA. All three were pressed on a TA-1168 to find out.
 * The matrix uses Compose/Back for the softkeys, plus a separate Backspace. */
static enum handset_key keycode(unsigned code, bool gpio_keys)
{
    if (code >= KEY_1 && code <= KEY_9) return HS_DIGIT_1 + code - KEY_1;
    switch (code) {
    case KEY_0: return HS_DIGIT_0;
    case KEY_NUMERIC_STAR: return HS_STAR;
    case KEY_NUMERIC_POUND: return HS_HASH;
    case KEY_UP: return HS_UP;
    case KEY_DOWN: return HS_DOWN;
    case KEY_LEFT: return HS_LEFT;
    case KEY_RIGHT: return HS_RIGHT;
    case KEY_ENTER: return HS_OK;
    case KEY_BACKSPACE: return HS_BACK;
    case KEY_COMPOSE: return HS_LEFT_SOFT;
    case KEY_BACK: return HS_RIGHT_SOFT;
    case KEY_PICKUP_PHONE: return HS_CALL;
    case KEY_CAMERA: return HS_MESSAGES;
    case KEY_MEDIA: case KEY_PLAYPAUSE: return HS_MEDIA;
    case KEY_VOLUMEUP: return HS_VOLUME_UP;
    case KEY_VOLUMEDOWN: return HS_VOLUME_DOWN;
    case KEY_POWER: return gpio_keys ? HS_SIDE : HS_END;
    default: return HS_NONE;
    }
}

static bool lid_closed(int fd)
{
    unsigned long state = 0;
    if (ioctl(fd, EVIOCGSW(sizeof state), &state) < 0) return closed;
    return !!(state & HANDSET_LID_MASK);
}

static enum handset_key lid(bool value)
{
    if (closed == value) return HS_NONE;
    hold.at = 0;
    closed = value;
    return value ? HS_CLOSED : HS_OPENED;
}

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static enum handset_key event(unsigned i, const struct input_event *e)
{
    if (e->type == EV_SYN && e->code == SYN_DROPPED) {
        cancel_source(i);
        dropped[i] = true;
    }
    if (dropped[i]) {
        if (e->type == EV_SYN && e->code == SYN_REPORT) {
            dropped[i] = false;
            if (gpio[i]) return lid(lid_closed(inputs[i].fd));
        }
        return HS_NONE;
    }
    if (e->type == EV_SW && (e->code == SW_LID || e->code == SW_KEYPAD_SLIDE)) {
        // A release of one sensor alone must not reopen a still-closed lid.
        if (gpio[i]) return lid(lid_closed(inputs[i].fd));
        return lid(e->value != 0);
    }
    if (e->type != EV_KEY) return HS_NONE;
    return key_event(i, keycode(e->code, gpio[i]), e->value,
                     monotonic[i] ? (int64_t)e->input_event_sec * 1000 +
                                    e->input_event_usec / 1000 : now_ms());
}

static enum handset_key discover(void)
{
    enum handset_key pending = HS_NONE;
    for (int i = 0; i < INPUTS; i++) {
        if (inputs[i].fd >= 0) continue;
        char path[40];
        snprintf(path, sizeof path, "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) continue;
        unsigned long types = 0, switches = 0;
        if (ioctl(fd, EVIOCGBIT(0, sizeof types), &types) < 0 ||
            !(types & ((1UL << EV_KEY) | (1UL << EV_SW)))) {
            close(fd);
            continue;
        }
        inputs[i] = (struct pollfd){.fd = fd, .events = POLLIN};
        dropped[i] = false;
        /* Use the physical press/release times even across a slow redraw. */
        int clock_id = CLOCK_MONOTONIC;
        monotonic[i] = ioctl(fd, EVIOCSCLOCKID, &clock_id) == 0;
        gpio[i] = (types & (1UL << EV_SW)) &&
            ioctl(fd, EVIOCGBIT(EV_SW, sizeof switches), &switches) >= 0 &&
            (switches & HANDSET_LID_MASK);
        if (gpio[i]) pending = lid(lid_closed(fd));
    }
    return pending;
}

enum handset_key handset_poll(int timeout_ms)
{
    return handset_poll_with_fd(timeout_ms, -1);
}

enum handset_key handset_poll_with_fd(int timeout_ms, int peer)
{
    return handset_poll_with_peers(timeout_ms, peer, NULL, 0);
}

enum handset_key handset_poll_with_peers(int timeout_ms, int web, const struct pollfd *services, int services_count)
{
    if (!ready) return HS_NONE;
    int64_t now = now_ms(), until = now + timeout_ms;
    unsigned drains = 0;
    do {
        if (now >= next_scan) {
            next_scan = now + 3000;
            enum handset_key k = discover();
            if (k != HS_NONE) return k;
        }
        int wait = (int)(next_scan - now);
        if (timeout_ms >= 0 && until - now < wait)
            wait = now < until ? (int)(until - now) : 0;
        inputs[INPUTS] = (struct pollfd){ .fd = web, .events = POLLIN };
        int others = services_count < HANDSET_SERVICES ? services_count : HANDSET_SERVICES;
        for (int i = 0; i < others; ++i) inputs[INPUTS + 1 + i] = services[i];
        int count = poll(inputs, (nfds_t)(INPUTS + 1 + others), key_wait(wait, now));
        if (count < 0 && errno != EINTR) return HS_NONE;
        bool idle = !count;
        bool draining = false;
        for (unsigned i = 0; count > 0 && i < INPUTS; i++) {
            if (!inputs[i].revents) continue;
            --count;
            if ((inputs[i].revents & (POLLIN | POLLERR | POLLHUP | POLLNVAL)) == POLLIN) {
                /* One event at a time leaves subsequent keys queued in evdev. */
                struct input_event e;
                ssize_t got = read(inputs[i].fd, &e, sizeof e);
                if (got == sizeof e) {
                    enum handset_key k = event(i, &e);
                    if (k != HS_NONE) return k;
                    /* A release timestamped before the deadline may still
                     * be behind MSC_SCAN or SYN_REPORT on this device. */
                    if (hold.at && hold.source == i) draining = true;
                    continue;
                }
                if (got < 0 && (errno == EAGAIN || errno == EINTR)) continue;
            }
            cancel_source(i);
            close(inputs[i].fd);
            inputs[i].fd = -1;
        }
        now = now_ms();
        if (!draining) {
            enum handset_key k = take_hold(now);
            if (k != HS_NONE) return k;
        }
        /* If a peer is ready, drain only already-buffered key events
         * before handing control back to the caller. */
        if (count > 0 && !draining) return HS_NONE;
        if (idle && timeout_ms >= 0 && now >= until) return HS_NONE;
        /* A nonblocking poll during animation must get past MSC_SCAN, SYN
         * and release events to reach an already queued key press. */
        if (count > 0 || (timeout_ms >= 0 && now >= until)) {
            if (++drains >= 32) return HS_NONE;
            until = now;
            timeout_ms = 0;
        }
    } while (true);
}

static uint32_t channel(unsigned value, unsigned max, struct fb_bitfield c)
{
    if (!c.length) return 0;
    return ((value * ((1u << c.length) - 1) + max/2) / max) << c.offset;
}

/* Validate the complete visible region, including panning and scanline padding. */
static bool configure(const struct fb_fix_screeninfo *f, const struct fb_var_screeninfo *v)
{
    if (f->type != FB_TYPE_PACKED_PIXELS || f->visual != FB_VISUAL_TRUECOLOR ||
        v->grayscale || v->nonstd || v->rotate || (v->vmode & FB_VMODE_YWRAP) ||
        v->xres != WIDTH || v->yres != HEIGHT ||
        (v->bits_per_pixel != 16 && v->bits_per_pixel != 32)) return false;
    struct fb_bitfield fields[] = {v->red, v->green, v->blue, v->transp};
    uint32_t used = 0;
    for (int i = 0; i < 4; i++) {
        struct fb_bitfield c = fields[i];
        if (i == 3 && !c.length) continue;
        if (!c.length || c.length > 16 || c.msb_right ||
            c.offset > v->bits_per_pixel - c.length) return false;
        uint32_t mask = ((1u << c.length) - 1) << c.offset;
        if (mask & used) return false;
        used |= mask;
    }
    uint64_t right = (uint64_t)v->xoffset + WIDTH;
    uint64_t bottom = (uint64_t)v->yoffset + HEIGHT;
    if (right > v->xres_virtual || bottom > v->yres_virtual) return false;
    bytes = v->bits_per_pixel / 8;
    if (right * bytes > f->line_length) return false;
    uint64_t end = (bottom - 1) * f->line_length + right * bytes;
    if (end > f->smem_len) return false;
    length = (size_t)end;
    stride = f->line_length;
    start = v->yoffset * stride + v->xoffset * bytes;
    for (int i = 0; i < 32; i++) {
        red[i] = channel(i, 31, v->red);
        blue[i] = channel(i, 31, v->blue);
    }
    for (int i = 0; i < 64; i++) green[i] = channel(i, 63, v->green);
    opaque = channel(1, 1, v->transp);
    rgb565 = bytes == 2 && red[31] == 0xf800 && green[63] == 0x07e0 && blue[31] == 0x001f;
    return true;
}

static int map_fb(void)
{
    void *p = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
    if (p == MAP_FAILED) return -1;
    free(buffer);
    buffer = p;
    mapped = true;
    return 0;
}

static int prepare_buffer(void)
{
    if (!start && stride == WIDTH * bytes) {
        // The damage cache is already a packed RGB565 write buffer.
        if (rgb565) return 0;
        buffer = malloc(length);
        if (buffer) return 0;
    }
    return map_fb();
}

/* Half-open row interval. The first transfer after opening is always complete. */
static bool damage(const uint16_t *pixels, int *first, int *limit)
{
    static const uint16_t black[WIDTH];
    *first = 0;
    *limit = HEIGHT;
    if (!frame_valid) return true;
    while (*first < HEIGHT) {
        int offset = *first * WIDTH;
        if (memcmp(previous + offset, pixels ? pixels + offset : black, sizeof black)) break;
        ++*first;
    }
    if (*first == HEIGHT) return false;
    while (*limit > *first + 1) {
        int offset = (*limit - 1) * WIDTH;
        if (memcmp(previous + offset, pixels ? pixels + offset : black, sizeof black)) break;
        --*limit;
    }
    return true;
}

static void copy_rows(int first, int limit)
{
    for (int y = first; y < limit; y++) {
        uint8_t *row = buffer + start + y * stride;
        const uint16_t *pixels = previous + y * WIDTH;
        if (rgb565) {
            // The map may be panned or padded. Leave other bytes alone.
            memcpy(row, pixels, WIDTH * sizeof(*pixels));
            continue;
        }
        for (int x = 0; x < WIDTH; x++) {
            uint16_t p = pixels[x];
            uint32_t color = opaque | red[p >> 11] | green[(p >> 5) & 63] | blue[p & 31];
            if (bytes == 4) memcpy(row + x * 4, &color, 4);
            else memcpy(row + x * 2, &color, 2);
        }
    }
}

/* Only packed, unpanned framebuffers use write(). Re-seek on short writes so
 * drivers that don't advance file position cannot overwrite earlier rows. */
static bool transfer(size_t offset, size_t end)
{
    const uint8_t *src = rgb565 ? (const uint8_t *)previous : buffer;
    while (offset < end) {
        if (lseek(fb, (off_t)offset, SEEK_SET) != (off_t)offset) return false;
        ssize_t n = write(fb, src + offset, end - offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0 || (size_t)n > end - offset) return false;
        offset += (size_t)n;
    }
    return true;
}

// Only after the picture, so that the light never shows the one before.
static int light(void)
{
    if (!dark) return 0;
    if (ioctl(fb, FBIOBLANK, FB_BLANK_UNBLANK)) return -1;
    dark = false;
    return 0;
}

int handset_off(void)
{
    if (!ready || dark) return 0;
    if (handset_draw(NULL) || ioctl(fb, FBIOBLANK, FB_BLANK_POWERDOWN)) return -1;
    dark = true;
    return 0;
}

int handset_draw(const uint16_t *pixels)
{
    if (!ready) return -1;
    int first, limit;
    if (!damage(pixels, &first, &limit)) {
        if (!pixels) frame_valid = false;
        return light();
    }
    size_t offset = first * WIDTH, count = (limit - first) * WIDTH * sizeof(*pixels);
    if (pixels) memcpy(previous + offset, pixels + offset, count);
    else memset(previous + offset, 0, count);
    if (mapped || !rgb565) copy_rows(first, limit);
    if (!mapped && !transfer(first * stride, limit * stride)) {
        // A short transfer may leave any row stale. Repaint from the complete
        // cache or invalidate it so the next draw retries the full frame.
        frame_valid = false;
        if (map_fb()) return -1;
        copy_rows(0, HEIGHT);
    }
    // A blank hands fb0 to the cover driver. After the panel switches
    // back, even the black edge rows can contain stale console pixels.
    frame_valid = pixels != NULL;
    return light();
}

int handset_open(void)
{
    if (ready) return 0;
    frame_valid = false;
    for (int i = 0; i < INPUTS; i++) inputs[i].fd = -1;
    closed = false;
    next_scan = 0;
    fb = open("/dev/fb0", O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (fb < 0) return -1;
    struct fb_fix_screeninfo f;
    struct fb_var_screeninfo v;
    if (ioctl(fb, FBIOGET_FSCREENINFO, &f) || ioctl(fb, FBIOGET_VSCREENINFO, &v) ||
        !configure(&f, &v)) goto fail;
    // Without a text console nothing has set the screen's mode yet: it stays
    // dark until somebody asks for a picture.
    dark = true;
    if (light() || prepare_buffer()) goto fail;
    ready = true;
    return 0;
fail:
    close(fb);
    fb = -1;
    return -1;
}

void handset_close(void)
{
    handset_digit_holds(false);
    if (!ready) return;
    for (int i = 0; i < INPUTS; i++)
        if (inputs[i].fd >= 0) close(inputs[i].fd);
    if (mapped) munmap(buffer, length);
    else free(buffer);
    close(fb);
    fb = -1;
    buffer = NULL;
    frame_valid = ready = mapped = false;
}

int handset_self_test(void)
{
    if (ready) return 1;
    struct input_event e = {.type = EV_SW, .code = SW_LID, .value = 1};
    dropped[0] = closed = false;
    if (event(0, &e) != HS_CLOSED || event(0, &e) != HS_NONE) return 1;
    e.value = 0;
    if (event(0, &e) != HS_OPENED) return 1;
    e.code = SW_KEYPAD_SLIDE;
    e.value = 1;
    if (event(0, &e) != HS_CLOSED || event(0, &e) != HS_NONE) return 1;
    e.value = 0;
    if (event(0, &e) != HS_OPENED) return 1;
    e.value = 1;
    e.type = EV_KEY;
    e.code = KEY_ENTER;
    if (event(0, &e) != HS_OK) return 1;
    if (handset_key_again()) return 1;
    unsigned press = handset_presses();
    e.value = 2;
    if (event(0, &e) != HS_NONE) return 1;
    e.code = KEY_UP;
    if (event(0, &e) != HS_UP || !handset_key_again() || handset_presses() != press) return 1;
    e.value = 0;
    if (event(0, &e) != HS_NONE || keycode(KEY_POWER, true) != HS_SIDE ||
        keycode(KEY_POWER, false) != HS_END || keycode(KEY_0, false) != HS_DIGIT_0 ||
        keycode(KEY_9, false) != HS_DIGIT_9 || keycode(KEY_VOLUMEUP, true) != HS_VOLUME_UP ||
        keycode(KEY_VOLUMEDOWN, false) != HS_VOLUME_DOWN || keycode(KEY_CAMERA, false) != HS_MESSAGES) return 1;
    /* A held volume key goes on until it's let go or another one goes down. */
    if (key_event(0, HS_VOLUME_UP, 1, 100) != HS_VOLUME_UP || again || key_wait(5000, 100) != VOLUME_MS || take_hold(499) ||
        take_hold(500) != HS_VOLUME_UP || !again || take_hold(619) || take_hold(625) != HS_VOLUME_UP ||
        key_event(0, HS_VOLUME_UP, 2, 630) || key_event(0, HS_VOLUME_UP, 0, 700) || take_hold(9000)) return 1;
    if (key_event(0, HS_VOLUME_DOWN, 1, 100) != HS_VOLUME_DOWN || key_event(0, HS_VOLUME_DOWN, 0, 300) || take_hold(9000) ||
        key_event(0, HS_VOLUME_DOWN, 1, 9100) != HS_VOLUME_DOWN || key_event(0, HS_OK, 1, 9200) != HS_OK || again ||
        take_hold(9999) || key_event(0, HS_OK, 0, 9999) || key_event(0, HS_VOLUME_DOWN, 0, 9999)) return 1;
    if (key_event(0, HS_DIGIT_2, 1, 100) != HS_DIGIT_2 || take_hold(9000) ||
        key_event(0, HS_DIGIT_2, 0, 101) != HS_NONE) return 1;
    if (key_event(0, HS_SIDE, 1, 1000) != HS_SIDE || key_wait(5000, 1000) != TORCH_MS ||
        take_hold(1699) || key_event(0, HS_SIDE, 2, 1690) || take_hold(1700) != HS_TORCH || take_hold(9000) ||
        key_event(0, HS_SIDE, 0, 9001) || key_event(0, HS_SIDE, 1, 9100) != HS_SIDE ||
        key_event(0, HS_SIDE, 0, 9300) != HS_TAP || take_hold(9900) || key_wait(5000, 9900) != 5000) return 1;
    /* It's no tap once it was the torch, late or not, nor with another key in between. */
    if (key_event(0, HS_SIDE, 1, 10000) != HS_SIDE || key_event(0, HS_SIDE, 0, 10700) != HS_TORCH ||
        key_event(0, HS_SIDE, 1, 11000) != HS_SIDE || key_event(0, HS_OK, 1, 11100) != HS_OK ||
        key_event(0, HS_SIDE, 0, 11200) || key_event(0, HS_OK, 0, 11300)) return 1;
    /* End goes Home at once, and only asks about the power after a while, also if Home takes held digits. */
    if (key_event(0, HS_END, 1, 1000) != HS_END || key_wait(5000, 1000) != POWER_MS || take_hold(3999)) return 1;
    handset_digit_holds(true);
    if (take_hold(4000) != HS_POWER || take_hold(9000) || key_event(0, HS_END, 0, 9001) ||
        key_event(0, HS_END, 1, 10000) != HS_END || key_event(0, HS_END, 0, 12900) || take_hold(14000)) return 1;
    for (unsigned i = 0; i < 10; ++i) {
        enum handset_key digit = HS_DIGIT_0 + i;
        /* A tap acts on its press, and the release does nothing. */
        if (key_event(0, digit, 1, 1000) != digit || handset_key_ms() != 1000 || key_wait(50, 1000) != 50 ||
            key_wait(1000, 1001) != KEY_HOLD_MS - 1 || take_hold(999 + KEY_HOLD_MS) ||
            key_event(0, digit, 0, 999 + KEY_HOLD_MS) || take_hold(9000)) return 1;
        if (key_event(0, digit, 1, 2000) != digit || key_event(0, digit, 2, 2300) ||
            key_wait(100, 2000 + KEY_HOLD_MS) != 0 || take_hold(2000 + KEY_HOLD_MS) != HS_HOLD_0 + i ||
            key_event(0, digit, 2, 2600) || key_event(0, digit, 0, 2700) || take_hold(3000)) return 1;
        /* The same while a slow redraw kept both events waiting. */
        if (key_event(0, digit, 1, 4000) != digit || key_event(0, digit, 0, 4600) != HS_HOLD_0 + i ||
            take_hold(5000)) return 1;
    }
    /* Rolling taps, released in either order. Only the last key can be held. */
    if (key_event(0, HS_DIGIT_2, 1, 100) != HS_DIGIT_2 || key_event(0, HS_DIGIT_3, 1, 120) != HS_DIGIT_3 ||
        key_event(0, HS_DIGIT_2, 0, 140) || take_hold(119 + KEY_HOLD_MS) ||
        take_hold(120 + KEY_HOLD_MS) != HS_HOLD_3 || key_event(0, HS_DIGIT_3, 0, 900) ||
        key_event(0, HS_DIGIT_0, 1, 1000) != HS_DIGIT_0 || key_event(1, HS_HASH, 1, 1200) != HS_HASH ||
        key_event(0, HS_DIGIT_0, 0, 1900) || take_hold(2000)) return 1;
    if (key_event(0, HS_DIGIT_1, 1, 1000) != HS_DIGIT_1 || lid(true) != HS_CLOSED ||
        lid(false) != HS_OPENED || take_hold(1500)) return 1;
    e = (struct input_event){.type = EV_SYN, .code = SYN_DROPPED};
    if (key_event(0, HS_DIGIT_1, 1, 2000) != HS_DIGIT_1 || event(0, &e) || take_hold(2500)) return 1;
    e.code = SYN_REPORT;
    if (event(0, &e) || key_event(0, HS_DIGIT_1, 1, 3000) != HS_DIGIT_1) return 1;
    handset_digit_holds(false);
    if (take_hold(3500) || key_event(0, HS_DIGIT_1, 0, 3600)) return 1;
    struct fb_fix_screeninfo f = {.type = FB_TYPE_PACKED_PIXELS, .visual = FB_VISUAL_TRUECOLOR,
        .line_length = 4 * WIDTH, .smem_len = 4 * WIDTH * HEIGHT};
    struct fb_var_screeninfo v = {.xres = WIDTH, .yres = HEIGHT, .xres_virtual = WIDTH,
        .yres_virtual = HEIGHT, .bits_per_pixel = 32, .red = {16,8,0}, .green = {8,8,0},
        .blue = {0,8,0}, .transp = {24,8,0}};
    if (!configure(&f, &v) || red[31] != 0xff0000 || green[63] != 0xff00 ||
        blue[31] != 0xff || opaque != 0xff000000 || length != f.smem_len) return 1;
    f.smem_len--;
    if (configure(&f, &v)) return 1;
    f.smem_len++;
    v.blue.offset = v.green.offset;
    if (configure(&f, &v)) return 1;
    v.bits_per_pixel = 16;
    v.red = (struct fb_bitfield){11,5,0};
    v.green = (struct fb_bitfield){5,6,0};
    v.blue = (struct fb_bitfield){0,5,0};
    v.transp = (struct fb_bitfield){0};
    if (!configure(&f, &v) || (red[31] | green[63] | blue[31]) != 0xffff ||
        length != f.smem_len - WIDTH * 2) return 1;
    int first, limit;
    if (!damage(NULL, &first, &limit) || first != 0 || limit != HEIGHT) return 1;
    memset(previous, 0, sizeof previous);
    frame_valid = true;
    bool ok = !damage(NULL, &first, &limit);
    previous[WIDTH * 17 + WIDTH - 1] = 1;
    ok = ok && damage(NULL, &first, &limit) && first == 17 && limit == 18;
    previous[WIDTH * (HEIGHT - 1)] = 1;
    ok = ok && damage(NULL, &first, &limit) && first == 17 && limit == HEIGHT;
    frame_valid = false;
    if (!ok) return 1;
    return 0;
}
