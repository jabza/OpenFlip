// OpenFlip LVGL shell and framebuffer-only RAM development session.
#define _POSIX_C_SOURCE 200809L
#include "handset.h"
#include "cover.h"
#include "power.h"
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <linux/magic.h>
#include <errno.h>
#include <time.h>
#include <termios.h>
#include <unistd.h>
#include <lvgl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "brand.h"

LV_FONT_DECLARE(vt323_18)
LV_FONT_DECLARE(vt323_22)
LV_FONT_DECLARE(vt323_64)
LV_FONT_DECLARE(ink_16)
LV_FONT_DECLARE(ink_40)
LV_FONT_DECLARE(ink_60)

enum { WIDTH = 240, MAIN_H = 320, COVER_H = 240 };
enum page { HOME, TOOLS, CAMERA, TOOL, THEMES, SPLASH, PROBE, DIAL };
enum tool { STOPWATCH, MESSAGES, CONTACTS, RECENTS, WIKIPEDIA, BROWSER, THEME_PICKER, DEVICE_INFO };
enum call { IDLE, RINGING, CONNECTED };
enum key { OK, DOWN, UP, BACK, RIGHT_SOFT, FLIP, RING, ANSWER, END };
static const char *tools[] = {
    "Stopwatch", "Messages", "Contacts", "Recents",
    "Wikipedia", "Browser", "Themes", "Device info"
};
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
struct palette { const char *name; uint32_t bg, ink, accent, alert; };
static const struct palette palettes[] = {
    {"Matrix", 0x000000, 0xbcffba, 0x31ff48, 0xff3a32},
    {"One Bit", 0xefece2, 0x000000, 0x000000, 0x000000},
    {"Minimal", 0x101010, 0xf4f4f4, 0xe0e0e0, 0xffffff}
};
struct phone {
    enum page page;
    enum call call;
    int selection, theme, choice;
    bool closed, running;
    int64_t elapsed, started;
    char number[23];
    struct power_snapshot power;
};
static lv_display_t *display;
static uint16_t pixels[MAIN_H * WIDTH] __attribute__((aligned(8)));
static int flushes;
static const struct palette *colors;
static bool interactive;
static bool minimal;
static bool one_bit;
static bool rain_visible;
static bool splash;
static bool cursor_on;
static unsigned tick;

#include "rain.h"

// Stamp the same three-bit glyphs as the simulator directly into the full frame.
static void draw_splash(uint16_t *frame, int height)
{
    int dx = height == COVER_H ? 3 : 4;
    int dy = height == COVER_H ? 4 : 5;
    int left = (WIDTH - SPLASH_WIDTH * dx) / 2;
    int top = ((height == COVER_H ? 204 : 276) - COUNT(splash_rows) * dy) / 2;
    for (int j = 0; j < COUNT(splash_rows); j++) {
        for (int i = 0; splash_rows[j][i]; i++) {
            unsigned char ch = splash_rows[j][i];
            if (ch == ' ') continue;
            for (int y = 0; y < dy; y++) {
                uint16_t *dst = frame + (top + j * dy + y) * WIDTH + left + i * dx;
                for (int x = 0; x < dx; x++)
                    dst[x] = glyphs[ch].bits[y] & (4 >> x) ? glyphs[ch].ink : glyphs[ch].paper;
            }
        }
    }
}

static void flush(lv_display_t *d, const lv_area_t *area, uint8_t *data)
{
    (void)area;
    if (rain_visible) rain((uint16_t *)data, tick, lv_display_get_vertical_resolution(d) == COVER_H);
    if (splash) draw_splash((uint16_t *)data, lv_display_get_vertical_resolution(d));
    if (splash && cursor_on) {
        uint16_t *screen = (uint16_t *)data;
        int y0 = lv_display_get_vertical_resolution(d) - 32;
        for (int y = y0; y < y0+12; ++y)
            for (int x = 185; x < 192; ++x) screen[y*WIDTH+x] = 0xffff;
    }
    if (!splash && !(rain_visible && lv_display_get_vertical_resolution(d) == COVER_H)) {
        uint16_t *frame = (uint16_t *)data;
        int left = 3 + (24 - LOGO_WIDTH) / 2;
        int top = 5 + (16 - COUNT(logo_rows)) / 2;
        for (int y = 0; y < COUNT(logo_rows); y++)
            for (int x = 0; logo_rows[y][x]; x++)
                if (logo_rows[y][x] != ' ')
                    frame[(top+y)*WIDTH + left+x] = one_bit ? 0 : 0xffff;
        if (one_bit) {
            int h = lv_display_get_vertical_resolution(d);
            for (int x = 4; x < WIDTH-4; ++x) {
                frame[26*WIDTH+x] = 0;
                if (h == MAIN_H) frame[285*WIDTH+x] = 0;
            }
            for (int y = 8; y < 17; y++)
                for (int x = 45; x < 131; ++x)
                    if ((x+y)%2 == 0) frame[y*WIDTH+x] = 0;
        }
    }
    ++flushes;
    lv_display_flush_ready(d);
}

static void input(struct phone *s, enum key k)
{
    if (k == FLIP) s->closed = !s->closed;
    else if (k == RING && !s->call) s->call = RINGING;
    else if (k == END && s->call) s->call = IDLE;
    else if (s->closed) return;
    else if (s->call) {
        if (k == ANSWER) s->call = CONNECTED;
        if (k == RIGHT_SOFT) s->call = IDLE;
    } else if (k == END) s->page = HOME;
    else if (k == BACK || k == RIGHT_SOFT) {
        if (s->page == HOME && k == RIGHT_SOFT) s->page = CAMERA;
        else s->page = s->page == TOOL || s->page == THEMES ? TOOLS : HOME;
    } else if (s->page == HOME && (k == OK || k == DOWN)) {
        s->page = TOOLS;
    } else if (s->page == TOOLS) {
        if (k == DOWN || k == UP)
            s->selection = (s->selection + (k == DOWN ? 1 : -1) + COUNT(tools)) % COUNT(tools);
        if (k == OK) {
            s->page = s->selection == THEME_PICKER ? THEMES : TOOL;
            s->choice = s->theme;
        }
    } else if (s->page == THEMES) {
        if (k == UP || k == DOWN)
            s->choice = (s->choice + (k == DOWN ? 1 : -1) + COUNT(palettes)) % COUNT(palettes);
        if (k == OK) {
            s->theme = s->choice;
            s->page = HOME;
        }
    }
}

static lv_obj_t *label(int x, int y, int width, lv_text_align_t align,
                       const char *str, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *obj = lv_label_create(lv_screen_active());
    if (!splash && minimal) font = font == &vt323_64 ? &lv_font_montserrat_40 : &lv_font_montserrat_14;
    if (!splash && !minimal)
        font = font == &vt323_64 ? (one_bit ? &ink_40 : &ink_60) : &ink_16;
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_width(obj, width);
    lv_obj_set_style_text_align(obj, align, 0);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_label_set_text(obj, str);
    return obj;
}

static void center(int y, const char *text, const lv_font_t *font, uint32_t ink)
{
    label(0, y, WIDTH, LV_TEXT_ALIGN_CENTER, text, font, ink);
}

static void row(int i, const char *text, bool selected)
{
    lv_obj_t *obj = label(5, 65 + i * 27, WIDTH - 10, LV_TEXT_ALIGN_LEFT, text,
                          &vt323_22, minimal ? (selected ? colors->ink : 0xababab) :
                          (selected ? colors->bg : colors->ink));
    lv_obj_set_style_pad_left(obj, 6, 0);
    if (!one_bit && !minimal) {
        lv_obj_set_style_pad_top(obj, 4, 0);
        lv_obj_set_style_pad_bottom(obj, 4, 0);
    }
    if (selected) {
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(obj, lv_color_hex(minimal ? 0x242424 : colors->accent), 0);
        if (minimal) {
            lv_obj_set_style_border_side(obj, LV_BORDER_SIDE_LEFT, 0);
            lv_obj_set_style_border_width(obj, 3, 0);
            lv_obj_set_style_border_color(obj, lv_color_hex(colors->ink), 0);
        }
    }
}

static void battery_level(char text[5], const struct power_snapshot *p)
{
    if (p->capacity < 0 || p->capacity > 100) strcpy(text, "--%");
    else snprintf(text, 5, "%u%%", (unsigned)p->capacity);
}

static void power_details(const struct power_snapshot *p)
{
    char level[5], line[48];
    battery_level(level, p);
    const char *state = p->status == POWER_CHARGING ? "Charging" :
                        p->status == POWER_DISCHARGING ? "Discharging" :
                        p->status == POWER_NOT_CHARGING ? "Not charging" :
                        p->status == POWER_FULL ? "Full" : "Unknown";
    snprintf(line, sizeof line, "Battery %s / %s", level, state);
    center(218, p->present == 0 ? "No battery" : line, &vt323_18, colors->accent);
    const char *usb = p->usb_online == 1 ? "online" : p->usb_online == 0 ? "offline" : "unknown";
    if (p->voltage_uv > 0)
        snprintf(line, sizeof line, "%u mV / USB %s", ((unsigned)p->voltage_uv + 500) / 1000, usb);
    else snprintf(line, sizeof line, "-- mV / USB %s", usb);
    center(240, line, &vt323_18, colors->ink);
    if (p->limit_ua >= 0) {
        snprintf(line, sizeof line, "Charge limit %u mA", ((unsigned)p->limit_ua + 500) / 1000);
        center(262, line, &vt323_18, colors->ink);
    }
}

static void render(const struct phone *s, const char *time, const char *date)
{
    rain_visible = (s->page == HOME || s->closed) && s->page != SPLASH && !s->call && !s->theme;
    if (rain_visible) snprintf(rain_time, sizeof rain_time, "%.5s", time);
    colors = &palettes[s->theme];
    minimal = s->theme == 2;
    one_bit = s->theme == 1;
    splash = s->page == SPLASH;
    const int height = s->closed ? COVER_H : MAIN_H;
    if (lv_display_get_vertical_resolution(display) != height)
        lv_display_set_resolution(display, WIDTH, height);
    lv_obj_t *root = lv_screen_active();
    lv_obj_clean(root);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root, lv_color_hex(splash ? 0 : colors->bg), 0);
    const char *left = "", *right = "BACK";
    if (splash) {
        label(54, height-35, 160, LV_TEXT_ALIGN_LEFT, "OpenFlip " OPENFLIP_VERSION, &vt323_18, 0xb5b5b5);
        lv_obj_invalidate(root);
        lv_refr_now(display);
        return;
    }
    if (s->page == PROBE) {
        label(74, 5, 156, LV_TEXT_ALIGN_RIGHT, "RAM TEST   ", &vt323_18, colors->accent);
        center(61, "OpenFlip " OPENFLIP_VERSION, &vt323_22, colors->ink);
        center(96, "Nokia 2720 Flip", &vt323_18, colors->accent);
        center(152, "Press a key", &vt323_22, colors->ink);
        center(178, "Close and reopen lid", &vt323_22, colors->ink);
        center(216, "Watch the bar above", &vt323_18, colors->accent);
        center(274, "Power off after 2 min", &vt323_18, colors->ink);
        lv_obj_invalidate(root);
        lv_refr_now(display);
        return;
    }
    if (s->closed && rain_visible) {
        // The flush callback owns every pixel of the Matrix cover.
        lv_obj_invalidate(root);
        lv_refr_now(display);
        return;
    }
    const char *status = interactive ? "RAM / OFFLINE" : minimal ? "Simulation" : "SIMULATION";
    char battery[16];
    if (interactive && !s->closed && s->page == HOME) {
        // Twelve cells fit to the right of One Bit's stippled header.
        char level[5];
        battery_level(level, &s->power);
        snprintf(battery, sizeof battery, "RAM %s%s", level,
                 s->power.status == POWER_CHARGING ? " CHG" : "");
        status = s->power.present == 0 ? "RAM NO BATT" : battery;
    }
    label(99, 5, 133, LV_TEXT_ALIGN_RIGHT, status, &vt323_18, colors->accent);
    if (s->call) {
        center(height/2-36, s->call == RINGING ? "INCOMING CALL" : "IN CALL",
               &vt323_22, s->call == RINGING ? colors->alert : colors->accent);
        center(height/2, "Alex Morgan", &vt323_22, colors->ink);
        if (s->call == RINGING) left = "ANSWER";
        right = "END";
    } else if (s->closed || s->page == HOME) {
        if (rain_visible) {
            center(292, date, &ink_16, colors->accent);
        } else {
            if (*time) center(height/2-(minimal ? 35 : 48), time, &vt323_64, colors->ink);
            else center(height/2-25, "NO TIME", &vt323_18, colors->ink);
            center(height/2+22, date, &vt323_22, minimal ? 0xababab : colors->accent);
        }
        left = minimal ? "Tools" : "TOOLS";
        right = minimal ? "Camera" : "CAMERA";
    } else if (s->page == DIAL) {
        center(65, "DIALLER", &vt323_22, colors->accent);
        center(132, s->number, &vt323_22, colors->ink);
        center(180, "Radio offline", &vt323_18, colors->alert);
    } else if (s->page == TOOL && s->selection == STOPWATCH) {
        center(50, "STOPWATCH", &vt323_22, colors->accent);
        center(110, time, &vt323_64, colors->ink);
        center(180, date, &vt323_18, colors->accent);
        left = s->running ? "PAUSE" : s->elapsed ? "RESUME" : "START";
        if (!s->running && s->elapsed) right = "RESET";
    } else if (s->page == TOOL && s->selection == DEVICE_INFO) {
        center(58, "OpenFlip " OPENFLIP_VERSION, &vt323_22, colors->ink);
        center(100, "Nokia 2720 Flip", &vt323_18, colors->accent);
        center(126, "ARMv7 / 512 MB", &vt323_18, colors->ink);
        if (interactive) {
            center(164, "RAM test / 5 minutes", &vt323_18, colors->accent);
            center(190, "No storage writes", &vt323_18, colors->ink);
            power_details(&s->power);
        }
    } else if (s->page == TOOLS || s->page == THEMES) {
        bool themes = s->page == THEMES;
        label(10, 32, 215, LV_TEXT_ALIGN_LEFT, themes ? "THEMES" : "TOOLS", &vt323_22, colors->accent);
        for (int i = 0; i < (themes ? COUNT(palettes) : COUNT(tools)); ++i)
            row(i, themes ? palettes[i].name : tools[i], i == (themes ? s->choice : s->selection));
        left = "SELECT";
    } else {
        center(115, s->page == CAMERA ? "Camera" : tools[s->selection], &vt323_22, colors->ink);
        center(150, "Service unavailable", &vt323_18, colors->accent);
    }
    if (!s->closed) {
        label(8, 292, 110, LV_TEXT_ALIGN_LEFT, left, &vt323_22, colors->accent);
        label(122, 292, 110, LV_TEXT_ALIGN_RIGHT, right, &vt323_22, colors->accent);
    }
    lv_obj_invalidate(root);
    lv_refr_now(display);
}

// Physical-key navigation also runs in the ARM smoke test without opening devices.
static bool handle_key(struct phone *s, enum handset_key key, int64_t now)
{
    if (key == HS_NONE) return false;
    if (key == HS_CLOSED || key == HS_OPENED) {
        s->closed = key == HS_CLOSED;
        return true;
    }
    if (s->closed) return false;
    // A/B comparison for the development handset. Closed-lid volume wakes
    // the cover as usual. No preference is written to the handset.
    if (s->page == HOME && !s->theme && (key == HS_VOLUME_UP || key == HS_VOLUME_DOWN)) {
        falling = key == HS_VOLUME_UP;
        return false;
    }
    if (key == HS_END || key == HS_POWER) {
        input(s, END);
        return true;
    }
    if (s->page == HOME && ((key >= HS_DIGIT_0 && key <= HS_DIGIT_9) ||
                            key == HS_STAR || key == HS_HASH || key == HS_CALL)) {
        s->number[0] = 0;
        s->page = DIAL;
    }
    if (s->page == DIAL) {
        size_t len = strlen(s->number);
        if (key == HS_BACK && len) s->number[len-1] = 0;
        else if (key == HS_BACK || key == HS_RIGHT_SOFT) s->page = HOME;
        else if (len < sizeof s->number - 1 &&
                 ((key >= HS_DIGIT_0 && key <= HS_DIGIT_9) || key == HS_STAR || key == HS_HASH)) {
            s->number[len] = key == HS_STAR ? '*' : key == HS_HASH ? '#' : '0' + key - HS_DIGIT_0;
            s->number[len+1] = 0;
        }
        return true;
    }
    bool accept = key == HS_OK || key == HS_LEFT_SOFT;
    if (s->page == TOOL && s->selection == STOPWATCH) {
        if (accept) {
            if (s->running) s->elapsed += now - s->started;
            else s->started = now;
            s->running = !s->running;
            return true;
        }
        if (key == HS_RIGHT_SOFT && !s->running && s->elapsed) {
            s->elapsed = 0;
            return true;
        }
    }
    if (s->page == HOME && key == HS_RIGHT) {
        s->selection = CONTACTS;
        s->page = TOOL;
    } else if (accept) input(s, OK);
    else if (key == HS_BACK || key == HS_LEFT) input(s, BACK);
    else if (key == HS_RIGHT_SOFT) input(s, RIGHT_SOFT);
    else if (key == HS_DOWN) input(s, DOWN);
    else if (key == HS_UP) input(s, UP);
    else return false;
    return true;
}

static int64_t monotonic_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

// USB accepts one bounded display-clock sample per RAM boot. This never changes
// the RTC, writes storage, or sets system time for TLS or update verification.
static int64_t clock_base;
static bool parse_time(const char *line, int64_t now)
{
    if (strncmp(line, "OF_TIME ", 8) || strlen(line) != 21 ||
        strspn(line + 8, "0123456789") != 13) return false;
    int64_t sample = strtoll(line + 8, NULL, 10);
    if (sample < 1735689600000LL || sample >= 4102444800000LL) return false;
    clock_base = sample - now;
    return true;
}

static bool sync_clock(int fd, int64_t now)
{
    char line[48];
    ssize_t size = read(fd, line, sizeof line - 1);
    if (size <= 0 || line[size-1] != '\n') return false;
    line[size-1] = 0;
    return parse_time(line, now);
}

static int open_monitor(void)
{
    int fd = open("/dev/ttyGS0", O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    struct termios settings;
    if (fd < 0) return -1;
    if (tcgetattr(fd, &settings)) { close(fd); return -1; }
    settings.c_lflag &= ~(ECHO | ECHONL | ISIG | IEXTEN);
    settings.c_lflag |= ICANON;
    if (tcsetattr(fd, TCSANOW, &settings)) { close(fd); return -1; }
    return fd;
}

// A host that stops reading must never stall the UI. The gadget's last
// close may wait for a USB drain even with O_NONBLOCK. Keep the port open,
// discard stale samples and use a single bounded write for each new one.
static bool try_report(int fd, const char *buf, int length)
{
    int queued = 0;
    if (ioctl(fd, TIOCOUTQ, &queued) == 0 && queued) return false;
    return write(fd, buf, length) == length;
}

static void live_frame(struct phone *s, int64_t now)
{
    char clock_text[16], date[32];
    time_t wall = clock_base ? (time_t)((now + clock_base) / 1000) : time(NULL);
    struct tm t;
    if (gmtime_r(&wall, &t) && t.tm_year >= 125) {
        strftime(clock_text, sizeof clock_text, "%H:%M", &t);
        strftime(date, sizeof date, clock_base ? "%a %d %b" : "%a %d %b UTC", &t);
    } else {
        clock_text[0] = 0;
        strcpy(date, "CLOCK NOT SET");
    }
    if (!s->closed && s->page == TOOL && s->selection == STOPWATCH) {
        unsigned ds = (unsigned)((s->elapsed + (s->running ? now - s->started : 0))/100);
        snprintf(clock_text, sizeof clock_text, "%02u:%02u", ds/600 % 100, ds/10 % 60);
        snprintf(date, sizeof date, ".%u s", ds%10);
    }
    render(s, clock_text, date);
}

static int session(void)
{
    // Only the RAM init on the verified Nokia board produces this summary.
    char storage[64] = {0};
    FILE *summary = fopen("/openflip-storage", "r");
    if (summary) {
        if (!fgets(storage, sizeof storage, summary) ||
            storage[strspn(storage, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 ")] != '\n')
            storage[0] = 0;
        fclose(summary);
    }
    for (int i = 0; handset_open(); ++i) {
        if (i >= 50) return 1;
        nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
    }
    interactive = true;
    struct phone s = {.page = SPLASH};
    const int64_t start = monotonic_ms();
    int64_t next_frame = 0, next_report = 0, next_clock_poll = 0, rain_start = -1;
    int64_t next_power = 0;
    char power[POWER_REPORT_SIZE] = {0};
    int64_t last_minute = -1, first_frame = 0, last_frame = 0;
    int serial = -1, result = 0;
    unsigned keys = 0, switches = 0, frames = 0, draw_max_ms = 0;
    unsigned missed_reports = 0, max_gap_ms = 0;
    int64_t previous_start = 0;
    bool cached = false, cover_ready = false;
    int64_t cover_until = 0;
    unsigned cover_state = 0;
    bool managed = getppid() == 1 && !access("/run/systemd/system", F_OK);
    struct statfs usr;
    struct statvfs flags;
    bool compressed_usr = !statfs("/usr", &usr) && usr.f_type == SQUASHFS_MAGIC &&
                          !statvfs("/usr", &flags) && (flags.f_flag & ST_RDONLY);
    for (;;) {
        int64_t now = monotonic_ms(), age = now - start;
        if (age >= 300000) break;
        if (!clock_base && serial >= 0 && now >= next_clock_poll) {
            if (sync_clock(serial, now)) { cached = false; next_frame = 0; }
            next_clock_poll = now + 250;
        }
        if (s.page == SPLASH && age >= 1800) {
            s.page = HOME;
            next_frame = 0;
        }
        if (cover_until && now >= cover_until) {
            if (cover_draw(NULL)) {
                cover_close();
                cover_ready = false;
            }
            cover_until = 0;
            cover_state = cover_ready ? 2 : 3;
        }
        bool visible = !s.closed || (cover_ready && cover_until);
        bool matrix = visible && (s.closed || s.page == HOME) && !s.theme;
        if (!matrix) rain_start = -1;
        else if (rain_start < 0) {
            rain_start = now;
            raining = false;
            frames = draw_max_ms = 0;
        }
        if (visible && now >= next_frame) {
            cursor_on = (age / 450) % 2 == 0;
            bool animation = matrix;
            bool timing = !s.closed && s.page == TOOL && s.selection == STOPWATCH && s.running;
            tick = matrix ? (unsigned)(now - rain_start) : 0;
            int64_t minute = clock_base ? (now + clock_base)/60000 : time(NULL)/60;
            if (animation && cached && minute == last_minute) rain(pixels, tick, s.closed);
            else live_frame(&s, now);
            cached = animation;
            last_minute = minute;
            if (s.closed) {
                if (cover_draw(pixels)) {
                    cover_close();
                    cover_ready = false;
                    cover_state = 4;
                    cover_until = 0;
                    next_report = 0;
                    continue;
                }
                // Count the eight seconds from the first completed draw,
                // excluding panel startup. Animation must not extend wake.
                if (cover_state != 1) cover_until = monotonic_ms() + 8000;
                cover_state = 1;
            } else if (handset_draw(pixels)) { result = 1; break; }
            int64_t done = monotonic_ms();
            if (animation) {
                if (!frames) first_frame = now;
                else if (now - previous_start > max_gap_ms) max_gap_ms = now - previous_start;
                previous_start = now;
                last_frame = done;
                frames++;
                if (done - now > draw_max_ms) draw_max_ms = done - now;
            }
            // Deadlines are measured from the start of the frame, never the
            // end of a blocking SPI write. Poll input even when a frame is late.
            if (animation) next_frame = now + RAIN_MS;
            else if (timing) next_frame = now + 100;
            else if (s.page == SPLASH) next_frame = now + 450;
            else if (s.closed || s.page == HOME) {
                int64_t wall = clock_base ? now + clock_base : (int64_t)time(NULL)*1000;
                next_frame = now + 60000 - (wall % 60000);
            } else next_frame = start + 300000;
        }
        if (now >= next_report) {
            if (serial < 0) serial = open_monitor();
            unsigned fps10 = frames > 1 && last_frame > first_frame ?
                (unsigned)((frames-1) * 10000 / (last_frame-first_frame)) : 0;
            if (now >= next_power) {
                struct power_snapshot p = power_read();
                bool header_changed = p.status != s.power.status || p.capacity != s.power.capacity ||
                                      p.present != s.power.present;
                if (!s.closed && ((s.page == HOME && header_changed) ||
                    (s.page == TOOL && s.selection == DEVICE_INFO))) {
                    cached = false;
                    next_frame = 0;
                }
                s.power = p;
                int length = power_report(power, &s.power);
                if (length <= 0 || (size_t)length >= sizeof power) power[0] = 0;
                next_power = now + 10000;
            }
            char sample[512];
            int size = snprintf(sample, sizeof sample,
                "OPENFLIP_TIMING %u %u\n"
                "OPENFLIP_COVER %u\n"
                "OPENFLIP_UI %d %d %u %u %u %d\n"
                "%s%s%s"
                "OPENFLIP_RAM nokia-beatles modules_failed=0 display=1 key_presses=%u switches=%u remaining=%u\n",
                max_gap_ms, missed_reports, cover_state, managed, clock_base != 0, frames, fps10,
                draw_max_ms, compressed_usr, power, storage[0] ? "OPENFLIP_STORAGE " : "", storage,
                keys, switches, 300 - (unsigned)(age / 1000));
            if (serial >= 0 && size > 0 && size < (int)sizeof sample && !try_report(serial, sample, size))
                missed_reports++;
            next_report = now + 2000;
        }
        int64_t wake = !visible || next_report < next_frame ? next_report : next_frame;
        if (serial >= 0 && !clock_base && next_clock_poll < wake) wake = next_clock_poll;
        if (cover_until && cover_until < wake) wake = cover_until;
        int64_t delay = wake - monotonic_ms();
        enum handset_key key = handset_poll(delay > 0 ? (int)delay : 0);
        if (key == HS_NONE) continue;
        if (key == HS_CLOSED || key == HS_OPENED) switches++;
        else keys++;
        if (s.page == SPLASH) { s.page = HOME; next_frame = 0; }
        bool changed = handle_key(&s, key, monotonic_ms());
        if (key == HS_OPENED || key == HS_CLOSED) rain_start = -1;
        if (key == HS_OPENED) {
            cover_close();
            next_report = 0;
            cover_state = 0;
            cover_ready = false;
            cover_until = 0;
        }
        if (s.closed && (key == HS_CLOSED || key == HS_VOLUME_UP || key == HS_VOLUME_DOWN)) {
            if (!cover_ready) {
                if (handset_draw(NULL)) { result = 1; break; }
                cover_state = cover_open();
                cover_ready = !cover_state;
            }
            if (cover_ready) {
                cover_until = monotonic_ms() + 8000;
                changed = true;
            }
            next_report = 0;
        }
        if (changed) {
            cached = false;
            next_frame = 0;
        }
    }
    if (cover_ready) cover_close();
    handset_draw(NULL);
    handset_close();
    if (serial >= 0) {
        tcflush(serial, TCOFLUSH);
        close(serial);
    }
    return result;
}

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "Shell test failed: %s\n", #expr); exit(1); } } while (0)
static bool dump;
static unsigned frame(const struct phone *s, const char *name)
{
    int before = flushes;
    render(s, "09:41", "THU 31 DEC");
    CHECK(flushes > before);
    int count = WIDTH * (s->closed ? COVER_H : MAIN_H);
    unsigned hash = 2166136261u;
    int foreground = 0;
    for (int i = 0; i < count; ++i) {
        foreground += pixels[i] != pixels[0];
        hash = (hash ^ pixels[i]) * 16777619u;
    }
    CHECK(foreground > 400 && foreground < count/2);
    if (dump) {
        char path[80];
        snprintf(path, sizeof path, "%s.rgb565", name);
        FILE *file = fopen(path, "wb");
        CHECK(file && fwrite(pixels, sizeof(*pixels), count, file) == (size_t)count);
        CHECK(fclose(file) == 0);
    }
    printf("LVGL %s 240x%d %08x\n", name, count / WIDTH, hash);
    return hash;
}

int main(int argc, char **argv)
{
    dump = argc == 2 && !strcmp(argv[1], "--frames");
    bool live = argc == 2 && !strcmp(argv[1], "--handset");
    if (!live && !dump && !(argc == 2 && !strcmp(argv[1], "--self-test"))) {
        fprintf(stderr, "Usage: openflip-shell --self-test | --frames | --handset\n");
        return 2;
    }
    lv_init();
    display = lv_display_create(WIDTH, MAIN_H);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(display, flush);
    lv_display_set_buffers(display, pixels, NULL, sizeof pixels, LV_DISPLAY_RENDER_MODE_FULL);
    if (live) return session();
    if (getppid() == 1 && !access("/run/systemd/system", F_OK)) puts("OPENFLIP_SYSTEMD_OK");
    CHECK(handset_self_test() == 0);
    // Backpressure on a nonblocking monitor skips a report and the same
    // descriptor can be used immediately once the host resumes reading.
    int channel[2];
    char block[4096] = {0};
    CHECK(pipe(channel) == 0 && fcntl(channel[1], F_SETFL, O_NONBLOCK) == 0);
    while (write(channel[1], block, sizeof block) > 0) {}
    CHECK(errno == EAGAIN && !try_report(channel[1], "test", 4));
    CHECK(read(channel[0], block, sizeof block) == (ssize_t)sizeof block);
    CHECK(try_report(channel[1], "test", 4));
    close(channel[0]);
    close(channel[1]);
    CHECK(!parse_time("OF_TIME 0000000000000", 100));
    CHECK(!parse_time("OF_TIME 1798761600000x", 100));
    CHECK(parse_time("OF_TIME 1798761600000", 100) && clock_base == 1798761599900LL);
    clock_base = 0;
    struct phone test = {0};
    CHECK(!falling);
    CHECK(!handle_key(&test, HS_VOLUME_UP, 0) && falling);
    CHECK(!handle_key(&test, HS_VOLUME_DOWN, 0) && !falling);
    CHECK(handle_key(&test, HS_LEFT_SOFT, 0) && test.page == TOOLS);
    CHECK(handle_key(&test, HS_OK, 0) && test.page == TOOL);
    CHECK(handle_key(&test, HS_OK, 100) && test.running);
    CHECK(handle_key(&test, HS_CLOSED, 200) && test.closed);
    CHECK(!handle_key(&test, HS_OK, 300) && test.running);
    CHECK(handle_key(&test, HS_OPENED, 400) && !test.closed);
    CHECK(handle_key(&test, HS_LEFT_SOFT, 5100) && test.elapsed == 5000 && !test.running);
    CHECK(handle_key(&test, HS_RIGHT_SOFT, 5200) && !test.elapsed);
    CHECK(handle_key(&test, HS_END, 5300) && test.page == HOME);
    CHECK(handle_key(&test, HS_DIGIT_0, 5500) && test.page == DIAL);
    CHECK(handle_key(&test, HS_DIGIT_9, 5600) && !strcmp(test.number, "09"));
    CHECK(handle_key(&test, HS_BACK, 5700) && !strcmp(test.number, "0"));
    CHECK(handle_key(&test, HS_END, 5800) && test.page == HOME);
    CHECK(handle_key(&test, HS_RIGHT_SOFT, 5900) && test.page == CAMERA);
    puts("OPENFLIP_HANDSET_UI_OK");
    struct phone s = {.page = SPLASH};
    cursor_on = true;
    unsigned printed = frame(&s, "splash");
    cursor_on = false;
    CHECK(printed != frame(&s, "cursor-off"));
    cursor_on = true;
    s.closed = true;
    frame(&s, "cover-splash");
    s.closed = false;
    s.page = PROBE;
    frame(&s, "probe");
    s.page = HOME;
    unsigned home = frame(&s, "home");
    tick = 2442;
    CHECK(home != frame(&s, "rain"));
    s.closed = true;
    unsigned cover_home = frame(&s, "cover-home");
    tick += 132;
    CHECK(cover_home != frame(&s, "cover-rain"));
    s.closed = false;
    input(&s, RIGHT_SOFT);
    CHECK(s.page == CAMERA && home != frame(&s, "camera"));
    input(&s, BACK);
    input(&s, OK);
    input(&s, DOWN);
    CHECK(s.page == TOOLS && s.selection == 1);
    unsigned list = frame(&s, "tools");
    CHECK(home != list);
    input(&s, FLIP);
    input(&s, RING);
    input(&s, ANSWER);
    CHECK(s.closed && s.call == RINGING);
    frame(&s, "cover-call");
    input(&s, FLIP);
    input(&s, ANSWER);
    CHECK(s.call == CONNECTED);
    frame(&s, "call");
    input(&s, END);
    CHECK(!s.call && s.selection == 1 && frame(&s, "restored") == list);
    for (int i = 0; i < 5; ++i) input(&s, DOWN);
    input(&s, OK);
    CHECK(s.page == THEMES);
    input(&s, DOWN);
    input(&s, OK);
    CHECK(s.theme == 1 && frame(&s, "one-bit") != home);
    input(&s, OK);
    CHECK(s.page == TOOLS && s.selection == THEME_PICKER);
    input(&s, OK);
    input(&s, DOWN);
    input(&s, OK);
    CHECK(s.theme == 2 && frame(&s, "minimal") != home);
    input(&s, OK);
    frame(&s, "minimal-tools");
    input(&s, BACK);
    for (int i = 0; i < 20; ++i) {
        input(&s, FLIP);
        render(&s, "09:41", "THU 31 DEC");
    }
    CHECK(!s.closed && lv_mem_test() == LV_RESULT_OK);
    puts("OPENFLIP_LVGL_OK");
    return 0;
}
