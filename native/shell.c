// OpenFlip LVGL shell and framebuffer-only RAM development session.
#define _POSIX_C_SOURCE 200809L
#include "handset.h"
#include "cover.h"
#include "power.h"
#include "phone/client.h"
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <linux/magic.h>
#include <errno.h>
#include <limits.h>
#include <time.h>
#include <termios.h>
#include <unistd.h>
#include <lvgl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mark.h"
#include "app.h"
#include "ui.h"

enum { TEST_SECONDS = 300, QUICK_SECONDS = 45, TRIAL_REMAINING = 999, REPORT_MAX = 999999 };
#include "web/tool.h"
#include "web/client.h"
#ifdef OPENFLIP_WIFI
#include "wifi-setup.h"
#include "qr/scan.h"
static struct scanner qr_tool;
// The centre key freezes the visible view in RAM only. Release the sensor
// during review and erase this copy on Back, a lid close or an interruption.
enum { CAMERA_TOP = 28, CAMERA_HEIGHT = 256 };
static struct {
    struct qr_camera *source;
    enum { CAMERA_IDLE, CAMERA_OPENING, CAMERA_LIVE, CAMERA_REVIEW, CAMERA_ERROR } state;
    uint16_t frame[CAMERA_HEIGHT * WIDTH];
} camera;

static void camera_reset(void)
{
    if (camera.source) qr_camera_close(camera.source);
    scan_clear(&camera, sizeof camera);
}

static void camera_update(void)
{
    if (camera.state == CAMERA_IDLE) {
        camera.source = qr_camera_open();
        camera.state = camera.source ? CAMERA_OPENING : CAMERA_ERROR;
    }
    if (!camera.source) return;
    if (qr_camera_step(camera.source, 0, NULL) < 0) {
        camera_reset();
        camera.state = CAMERA_ERROR;
    } else if (qr_camera_color(camera.source, camera.frame, WIDTH, CAMERA_HEIGHT)) {
        camera.state = CAMERA_LIVE;
    }
}
#endif
#ifdef OPENFLIP_WEB_RAM
#include "web/portal.h"
#include "probe/voltage.h"
#ifdef OPENFLIP_WIFI
#include "probe/web-memory.h"
#endif
#endif
_Static_assert(sizeof(uint16_t) * WIDTH * MAIN_H == WEB_FRAME_BYTES, "web frame alignment");
#include "web-tools.h"

enum page { HOME, TOOLS, CAMERA, TOOL, THEMES, SPLASH, PROBE, DIAL, CONFIRM_OFF, APP };
enum tool { STOPWATCH, MESSAGES, CONTACTS, RECENTS, FIRST_WEB,
            BROWSER = FIRST_WEB + COUNT(web_tools), THEME_PICKER, DEVICE_INFO, QR_READER };
enum call { IDLE, RINGING, CONNECTED };
enum key { OK, DOWN, UP, BACK, RIGHT_SOFT, FLIP, RING, ANSWER, END };
static const char *const tools[] = {
    [MESSAGES] = "Messages", "Contacts", "Recents",
    [BROWSER] = "Browser", "Themes", "Device info",
#ifdef OPENFLIP_WIFI
    [QR_READER] = "Scan QR code",
#endif
};
static const struct app *const apps[COUNT(tools)] = { [STOPWATCH] = &stopwatch_app };
static const char *tool_name(int i)
{
    if (apps[i]) return apps[i]->name;
    return tools[i] ? tools[i] : web_tools[i - FIRST_WEB].name;
}

struct phone {
    enum page page;
    enum call call;
    int selection, theme, choice;
    bool closed, web_open, monitor_cell;
    bool trial, quick, confirmed_off;
    int64_t end_guard;
    const struct app *app[4]; // Foreground first. Back returns to the next.
    enum page app_origin;
    char number[23];
    struct power_snapshot power;
    struct phone_snapshot cell;
};

// Derive the current intent from the foreground route. Never queue URL opens
// across calls, lid events or Back, and never give Browser a site's identity.
struct web_intent {
    enum { WEB_NONE, WEB_STANDALONE, WEB_BROWSER } mode;
    const struct web_tool *profile;
};
static struct web_intent web_intent(const struct phone *s)
{
    if (s->page == TOOL && !s->closed && !s->call) {
        if (s->selection == BROWSER) return (struct web_intent){WEB_BROWSER, NULL};
        if (s->selection >= FIRST_WEB && s->selection < BROWSER)
            return (struct web_intent){WEB_STANDALONE, &web_tools[s->selection - FIRST_WEB]};
    }
    return (struct web_intent){0};
}

static lv_display_t *display;
static uint16_t pixels[MAIN_H * WIDTH] __attribute__((aligned(8)));
static unsigned flushes;
static bool interactive;
static bool rain_visible;
#define SPLASH_TEXT "OpenFlip " OPENFLIP_VERSION
enum { TYPE_STEP_MS = 34, CURSOR_HALF_MS = 540, SPLASH_MS = 1800,
       CAPTION_LEN = sizeof(SPLASH_TEXT)-1, TYPE_MS = TYPE_STEP_MS*CAPTION_LEN };
_Static_assert(CAPTION_LEN <= 30, "splash caption must fit the display");
static char caption[] = SPLASH_TEXT;
static int cursor_x;
static bool cursor_on;

// One timer per character or blink edge. Avoid continuous early-boot redraws.
static int splash_step(int age)
{
    int n = age < TYPE_MS ? age / TYPE_STEP_MS : CAPTION_LEN;
    memcpy(caption, SPLASH_TEXT, n);
    caption[n] = 0;
    cursor_x = (WIDTH - CAPTION_LEN*7 - 6)/2 + n*7 + 5;
    cursor_on = age < TYPE_MS || ((age - TYPE_MS) / CURSOR_HALF_MS) % 2 == 0;
    int next = age < TYPE_MS ? (n+1) * TYPE_STEP_MS :
        TYPE_MS + ((age - TYPE_MS) / CURSOR_HALF_MS + 1)*CURSOR_HALF_MS;
    return next < SPLASH_MS ? next : SPLASH_MS;
}
static unsigned tick;
static const uint64_t *web_icon;

#include "rain.h"

// Enlarge the status mark with one continuous stroke per scanline.
static void draw_splash(uint16_t *frame, int height)
{
    bool cover = height == COVER_H;
    openflip_mark(frame, WIDTH, cover ? 102 : 138, cover ? 3 : 4, 0xffff);
}

static void flush(lv_display_t *d, const lv_area_t *area, uint8_t *data)
{
    (void)area;
    if (rain_visible) rain((uint16_t *)data, tick, lv_display_get_vertical_resolution(d) == COVER_H);
    if (splash) draw_splash((uint16_t *)data, lv_display_get_vertical_resolution(d));
    if (web_icon) {
        // The registry compiler packs each row of the badge in one word.
        uint16_t accent = lv_color_to_u16(lv_color_hex(colors->accent));
        for (int y = 0; y < 42; ++y) {
            uint16_t *line = (uint16_t *)data + (82 + y)*WIDTH + (WIDTH-63)/2;
            for (int x = 0; x < 63; ++x)
                if (web_icon[y] & (UINT64_C(1) << (62 - x))) line[x] = accent;
        }
    }
    if (splash && cursor_on) {
        uint16_t *screen = (uint16_t *)data;
        int y0 = lv_display_get_vertical_resolution(d) - 32;
        for (int y = y0; y < y0+12; ++y)
            for (int x = cursor_x; x < cursor_x+7; ++x) screen[y*WIDTH+x] = 0xffff;
    }
    if (!splash && !(rain_visible && lv_display_get_vertical_resolution(d) == COVER_H)) {
        uint16_t *frame = (uint16_t *)data;
        uint16_t mark = lv_color_to_u16(lv_color_hex(colors->accent));
        int left = 3 + (24 - LOGO_WIDTH) / 2;
        int top = 5 + (16 - COUNT(logo_rows)) / 2;
        for (int y = 0; y < COUNT(logo_rows); y++)
            for (int x = 0; logo_rows[y][x]; x++)
                if (logo_rows[y][x] != ' ')
                    frame[(top+y)*WIDTH + left+x] = mark;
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

static const struct app *requested;
void app_go(const struct app *app) { requested = app; }

static void app_leave(struct phone *s, int keep)
{
    int open = 0;
    while (open < COUNT(s->app) && s->app[open]) ++open;
    for (; open > keep; --open) {
        if (s->app[0]->close) s->app[0]->close();
        memmove(s->app, s->app + 1, sizeof s->app - sizeof *s->app);
        s->app[COUNT(s->app)-1] = NULL;
    }
    if (!open && s->page == APP) s->page = s->app_origin;
}

static void app_open(struct phone *s, const struct app *app, int64_t now)
{
    if (s->page != APP) {
        app_leave(s, 0);
        s->app_origin = s->page;
    } else if (s->app[COUNT(s->app)-1]) return; // Too deep to return from.
    memmove(s->app + 1, s->app, sizeof s->app - sizeof *s->app);
    s->app[0] = app;
    s->page = APP;
    if (app->open) app->open(now);
}

static bool app_key(struct phone *s, enum handset_key key, int64_t now)
{
    requested = NULL;
    enum app_action action = s->app[0]->key(key, now);
    if (action == APP_BACK) {
        int open = 0;
        while (open < COUNT(s->app) && s->app[open]) ++open;
        app_leave(s, open - 1);
    }
    if (requested) app_open(s, requested, now);
    return action != APP_IGNORED || requested;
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
    else if (k == RIGHT_SOFT && s->page == HOME) s->page = CAMERA;
    else if (k == BACK) {
        s->page = s->page == TOOL || s->page == THEMES ? TOOLS : HOME;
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

static void power_details(const struct power_snapshot *p)
{
    struct power_display d = power_format(p);
    center(218, d.battery, &vt323_18, d.above_design ? colors->alert : colors->accent);
    center(240, d.source, &vt323_18, colors->ink);
    if (d.limits[0]) center(262, d.limits, &vt323_18, colors->ink);
}

struct cell_display { const char *state; char details[28]; };
static struct cell_display cell_format(const struct phone_snapshot *p)
{
    static const char *const modem[] = {
        "No modem detected", "Modem disabled", "Modem transitioning",
        "Modem locked", "Network unknown", "Modem failed"
    };
    // Preserve restricted registration states. Network registration alone
    // does not establish that calls are supported.
    static const char *const network[] = {
        "Network idle", "Home network", "Searching", "Registration denied",
        "Network unknown", "Roaming", "Home / SMS only", "Roaming / SMS only",
        "Emergency only", "Home / reg. 9", "Roaming / reg. 10", "Restricted / reg. 11"
    };
    static const char *const sim[] = { "No SIM", "SIM locked", "SIM ready" };
    struct cell_display d = { .state = "Phone status unknown" };
    if (!p->known) return d;
    if (!p->available) {
        d.state = "Modem service offline";
        return d;
    }
    if (p->modem >= 0 && p->modem < COUNT(modem)) d.state = modem[p->modem];
    if (p->modem == PHONE_MODEM_ABSENT) return d;
    if (p->modem == PHONE_MODEM_ENABLED && p->registration >= 0 &&
        p->registration < COUNT(network)) d.state = network[p->registration];
    char signal[5] = "--";
    if (p->signal >= 0 && p->signal <= 100)
        snprintf(signal, sizeof signal, "%u%%", (unsigned)p->signal);
    const char *card = p->sim >= 0 && p->sim < COUNT(sim) ? sim[p->sim] : "SIM --";
    snprintf(d.details, sizeof d.details, "%s / Signal %s", card, signal);
    return d;
}

static void render(const struct phone *s, const char *time, const char *date, int64_t now)
{
    struct web_intent web = web_intent(s);
    web_icon = NULL;
    rain_visible = (s->page == HOME || s->closed) && s->page != SPLASH && !s->call && !s->theme;
    if (rain_visible) snprintf(rain_time, sizeof rain_time, "%.5s", time);
    ui_theme(s->theme);
    splash = s->page == SPLASH;
    const int height = s->closed ? COVER_H : MAIN_H;
    if (lv_display_get_vertical_resolution(display) != height)
        lv_display_set_resolution(display, WIDTH, height);
    lv_obj_t *root = lv_screen_active();
    lv_obj_clean(root);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root, lv_color_hex(splash ? 0 : colors->bg), 0);
    const char *left = minimal ? "Back" : "BACK", *right = "";
    if (splash) {
        label((WIDTH - CAPTION_LEN*7 - 6)/2, height-35, CAPTION_LEN*7+10, LV_TEXT_ALIGN_LEFT, caption, &vt323_18, 0xb5b5b5);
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
    const char *status = s->trial ? "TRIAL" : interactive ? "RAM / OFFLINE" : minimal ? "Simulation" : "SIMULATION";
    char battery[16];
    bool warning = false;
    if (interactive && !s->closed) {
        // Twelve cells fit to the right of One Bit's stippled header.
        struct power_display d = power_format(&s->power);
        warning = d.above_design;
        if (warning)
            status = s->power.usb_online == 1 ? "UNPLUG USB" : "HIGH VOLTAGE";
        else if (s->page == HOME) {
            snprintf(battery, sizeof battery, "%s %s", s->trial ? "TRIAL" : "RAM", d.badge);
            status = battery;
        } else if (!s->trial && s->page == TOOL && s->selection == DEVICE_INFO && s->cell.available)
            status = "RAM TEST";
    }
    label(99, 5, 133, LV_TEXT_ALIGN_RIGHT, status, &vt323_18, warning ? colors->alert : colors->accent);
    if (s->call) {
        center(height/2-36, s->call == RINGING ? "INCOMING CALL" : "IN CALL",
               &vt323_22, s->call == RINGING ? colors->alert : colors->accent);
        center(height/2, "Alex Morgan", &vt323_22, colors->ink);
        left = s->call == RINGING ? "DECLINE" : "END";
        if (s->call == RINGING) right = "ANSWER";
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
    } else if (s->page == CONFIRM_OFF) {
        center(114, "Power off OpenFlip?", &vt323_22, colors->ink);
        center(155, "Power off", &vt323_22, colors->accent);
    } else if (s->page == DIAL) {
        center(65, "DIALLER", &vt323_22, colors->accent);
        center(132, s->number, &vt323_22, colors->ink);
        center(180, "Radio offline", &vt323_18, colors->alert);
        if (*s->number) right = "DELETE";
    } else if (s->page == APP) {
        ui_keys(left, NULL, "");
        s->app[0]->draw(now);
        left = softkeys.left ? softkeys.left : "";
        right = softkeys.right ? softkeys.right : "";
    } else if (s->page == TOOL && s->selection == DEVICE_INFO) {
        // Reserve the same rows while the service is starting or restarting.
        bool cellular = interactive && s->monitor_cell;
        center(cellular ? 38 : 58, "OpenFlip " OPENFLIP_VERSION, &vt323_22, colors->ink);
        center(cellular ? 60 : 100, "Nokia 2720 Flip", &vt323_18, colors->accent);
        center(cellular ? 82 : 126, "ARMv7 / 512 MB", &vt323_18, colors->ink);
        if (interactive) {
            const char *trial = cellular ? "Untimed trial" : "Untimed trial / Offline";
            center(cellular ? 104 : 164, s->trial ? trial : s->quick ? "RAM test / 45 seconds" : "RAM test / 5 minutes", &vt323_18, colors->accent);
            if (!s->trial) center(cellular ? 126 : 190, "No storage writes", &vt323_18, colors->ink);
            if (cellular) {
                struct cell_display d = cell_format(&s->cell);
                center(154, d.state, &vt323_18, colors->accent);
                if (*d.details) center(176, d.details, &vt323_18, colors->ink);
            }
            power_details(&s->power);
        }
#ifdef OPENFLIP_WIFI
    } else if (s->page == CAMERA && interactive) {
        if (camera.state == CAMERA_ERROR) {
            center(142, "Camera unavailable", &vt323_22, colors->ink);
            right = "RETRY";
        } else if (camera.state == CAMERA_LIVE) right = "CAPTURE";
        else if (camera.state == CAMERA_REVIEW) right = "RETAKE";
        else center(142, "Opening camera", &vt323_22, colors->ink);
    } else if (s->page == TOOL && s->selection == QR_READER) {
        label(8, 32, 225, LV_TEXT_ALIGN_LEFT, "SCAN QR CODE", &vt323_22, colors->accent);
        scan_content(&qr_tool, false);
        if (!qr_tool.camera) right = "RESCAN";
#endif
    } else if (web.mode != WEB_NONE) {
        // Ordinary RAM sessions have no socket. Show the same offline
        // state on a failed launch rather than simulating a loaded site.
        web_icon = web.profile ? web.profile->icon : web_icon_globe;
        center(144, tool_name(s->selection), &vt323_22, colors->ink);
        if (web.profile) center(168, web.profile->host, &vt323_18, colors->accent);
        center(214, s->web_open ? "Opening..." : "Web access unavailable", &vt323_18, colors->ink);
    } else if (s->page == TOOLS || s->page == THEMES) {
        bool themes = s->page == THEMES;
        label(10, 32, 215, LV_TEXT_ALIGN_LEFT, themes ? "THEMES" : "TOOLS", &vt323_22, colors->accent);
        int selected = themes ? s->choice : s->selection;
        int first = selected < 8 ? 0 : selected - 7;
        for (int i = first; i < first + 8 && i < (themes ? COUNT(palettes) : COUNT(tools)); ++i)
            row(i - first, themes ? palettes[i].name : tool_name(i), i == selected);
        right = "SELECT";
    } else {
        center(115, s->page == CAMERA ? "Camera" : tool_name(s->selection), &vt323_22, colors->ink);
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
        if (s->page == CONFIRM_OFF) s->page = HOME;
        return true;
    }
    if (s->closed) return false;
#ifdef OPENFLIP_WIFI
    if (!s->call && s->page == CAMERA && (key == HS_OK || key == HS_RIGHT_SOFT)) {
        if (camera.state == CAMERA_LIVE) {
            qr_camera_close(camera.source);
            camera.source = NULL;
            camera.state = CAMERA_REVIEW;
        } else if (camera.state == CAMERA_REVIEW || camera.state == CAMERA_ERROR) {
            camera_reset();
        }
        return true;
    }
    if (!s->call && s->page == TOOL && s->selection == QR_READER &&
        (key == HS_RIGHT_SOFT || key == HS_OK) && !qr_tool.camera) {
        scan_start(&qr_tool);
        return true;
    }
#endif
    if (s->call) {
        if (key == HS_LEFT_SOFT || key == HS_END || key == HS_POWER) input(s, END);
        else if (s->call == RINGING && (key == HS_RIGHT_SOFT || key == HS_CALL || key == HS_OK))
            input(s, ANSWER);
        else return false;
        return true;
    }
    if (s->trial && s->page == CONFIRM_OFF) {
        if (key == HS_BACK || key == HS_LEFT_SOFT || key == HS_LEFT) s->page = HOME;
        else if (key == HS_OK && !s->call) s->confirmed_off = true;
        else return false; // Only the center key can confirm.
        return true;
    }
    // A/B comparison for the development handset. Closed-lid volume wakes
    // the cover as usual. No preference is written to the handset.
    if (s->page == HOME && !s->theme && (key == HS_VOLUME_UP || key == HS_VOLUME_DOWN)) {
        falling = key == HS_VOLUME_UP;
        return false;
    }
    if (key == HS_END || key == HS_POWER) {
        if (s->trial) {
            // The GPIO End and PMIC power inputs can report the same press.
            if (now < s->end_guard) return false;
            s->end_guard = now + 400;
            if (s->page == HOME && !s->call) {
                s->page = CONFIRM_OFF;
                return true;
            }
        }
        input(s, END);
        app_leave(s, 0);
        return true;
    }
    if (s->page == APP) return app_key(s, key, now);
    if (s->page == HOME && ((key >= HS_DIGIT_0 && key <= HS_DIGIT_9) ||
                            key == HS_STAR || key == HS_HASH || key == HS_CALL)) {
        s->number[0] = 0;
        s->page = DIAL;
    }
    if (s->page == DIAL) {
        size_t len = strlen(s->number);
        if ((key == HS_BACK || key == HS_RIGHT_SOFT) && len) s->number[len-1] = 0;
        else if (key == HS_BACK || key == HS_LEFT_SOFT) s->page = HOME;
        else if (len < sizeof s->number - 1 &&
                 ((key >= HS_DIGIT_0 && key <= HS_DIGIT_9) || key == HS_STAR || key == HS_HASH)) {
            s->number[len] = key == HS_STAR ? '*' : key == HS_HASH ? '#' : '0' + key - HS_DIGIT_0;
            s->number[len+1] = 0;
        }
        return true;
    }
    bool accept = key == HS_OK || (s->page == HOME ? key == HS_LEFT_SOFT : key == HS_RIGHT_SOFT);
    if (web_intent(s).mode != WEB_NONE &&
        key != HS_BACK && key != HS_LEFT && key != HS_LEFT_SOFT) return false;
    if (s->page == TOOLS && accept && apps[s->selection]) {
        app_open(s, apps[s->selection], now);
        return true;
    }
    if (s->page == HOME && key == HS_RIGHT) {
        s->selection = CONTACTS;
        s->page = TOOL;
    } else if (accept) input(s, OK);
    else if (key == HS_BACK || key == HS_LEFT || key == HS_LEFT_SOFT) input(s, BACK);
    else if (key == HS_RIGHT_SOFT) input(s, RIGHT_SOFT);
    else if (key == HS_DOWN) input(s, DOWN);
    else if (key == HS_UP) input(s, UP);
    else return false;
    return true;
}

enum { COVER_AWAKE_MS = 6000 };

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
    render(s, clock_text, date, now);
}

static int poll_delay(int64_t wake, int64_t now)
{
    if (wake <= now) return 0;
    return wake - now > INT_MAX ? INT_MAX : (int)(wake - now);
}

static unsigned rate_tenths(unsigned frames, int64_t duration)
{
    if (frames < 2 || duration <= 0) return 0;
    uint64_t rate = (frames - 1) * UINT64_C(10000) / (uint64_t)duration;
    return rate > 9999 ? 9999 : (unsigned)rate;
}

// The native event loop owns the panel and can drop the host at any time.
// Even a slow or stopped WebProcess cannot keep End or the lid from working.
enum { WEB_START_MS = 30000 };
struct foreground {
    int fd;
    const struct web_tool *profile;
    int64_t deadline;
    bool painted, hidden, resuming;
    const char *socket_path;
    int64_t retry_at;
    unsigned retries;
};

static void web_stop(struct foreground *w, struct phone *s)
{
    if (w->fd >= 0) close(w->fd);
    *w = (struct foreground){ .fd = -1 };
    s->web_open = false;
}

static bool web_interrupted(struct foreground *w, struct phone *s, int64_t now)
{
    if (w->fd < 0 && !w->retry_at) return false;
    struct web_intent route = web_intent(s);
    bool safe = !s->closed && !s->call && !power_above_design(&s->power);
    if (safe && w->hidden && now < w->deadline && route.mode == WEB_NONE &&
        s->page != DIAL && s->page != CONFIRM_OFF) return false;
    if (safe && !w->hidden && route.mode != WEB_NONE && route.profile == w->profile &&
        (w->painted || now < w->deadline)) {
        if (!w->retry_at || now < w->retry_at) return false;
        // Re-enter only the route that still owns the screen. Never replay
        // keys or a previous site's navigation after a failed connection.
        w->retry_at = 0;
        w->fd = web_connect(w->socket_path, w->profile ? w->profile->id : "browser");
        if (w->fd >= 0) return false;
    }
    if (!w->hidden && s->page == TOOL && (s->closed || s->call)) s->page = TOOLS;
    web_stop(w, s);
    return true;
}

static bool dispatch(struct phone *s, struct foreground *w, const char *socket_path,
                     enum handset_key key, int64_t now)
{
    bool interrupted = web_interrupted(w, s, now);
    if (w->hidden && (key == HS_END || key == HS_POWER)) web_stop(w, s);
    if (w->fd >= 0 && w->painted) {
        if (key == HS_LEFT_SOFT && w->profile) {
            // Return to the native launcher. The host can decline to keep
            // the page at any time by closing its end of the connection.
            if (web_visibility(w->fd, false)) {
                w->painted = false;
                w->hidden = true;
                w->deadline = now + WEB_WARM_MS;
                s->web_open = false;
            } else web_stop(w, s);
            return handle_key(s, key, now);
        }
        if (web_input_key(key) || (!w->profile && (key == HS_RIGHT_SOFT || key == HS_LEFT_SOFT))) {
            if (web_send_key(w->fd, key)) return false;
            web_stop(w, s);
            return true;
        }
    }
    bool launch = socket_path && !power_above_design(&s->power) && s->page == TOOLS && !s->closed && !s->call &&
                  (key == HS_OK || key == HS_RIGHT_SOFT);
    bool changed = handle_key(s, key, now);
    if (launch && changed) {
        struct web_intent route = web_intent(s);
        const struct web_tool *tool = route.profile;
        if (route.mode != WEB_NONE) {
            if (w->hidden && w->profile == tool && web_visibility(w->fd, true)) {
                w->hidden = false;
                w->resuming = true;
                w->deadline = now + WEB_START_MS;
                s->web_open = true;
                return true;
            }
            bool switching = w->hidden;
            web_stop(w, s);
            // Give systemd a moment to release its single activation slot.
            // The UI loop keeps processing native input throughout.
            *w = (struct foreground){ .fd = -1, .profile = tool, .socket_path = socket_path,
                                      .deadline = now + WEB_START_MS };
            if (switching) w->retry_at = now + 150;
            else w->fd = web_connect(socket_path, tool ? tool->id : "browser");
            s->web_open = w->fd >= 0 || w->retry_at;
            return true;
        }
    }
    if (web_interrupted(w, s, now)) return true;
    return changed || interrupted;
}

static enum web_read_result web_update(struct foreground *w, struct phone *s)
{
    if (w->hidden) {
        // Drop any already queued frame without overwriting native pixels.
        uint8_t discard;
        ssize_t n = recv(w->fd, &discard, 1, MSG_TRUNC | MSG_DONTWAIT);
        if (n == WEB_FRAME_BYTES || (n < 0 && (errno == EAGAIN || errno == EINTR))) return WEB_WAIT;
        web_stop(w, s);
        return WEB_EOF;
    }
    enum web_read_result status = web_receive(w->fd, pixels);
    if (status == WEB_FRAME) {
        w->painted = true;
        w->resuming = false;
    } else if (status != WEB_WAIT) {
        // Teardown can race an immediate relaunch. A refused activation
        // or an expired warm view can retry only before the first frame.
        if (!w->painted && w->socket_path && w->retries < 3 &&
            ((status == WEB_ERROR && errno == ECONNRESET) ||
             (status == WEB_EOF && w->resuming))) {
            close(w->fd);
            w->fd = -1;
            w->resuming = false;
            w->retry_at = monotonic_ms() + (200 << w->retries++);
            return WEB_WAIT;
        }
        if (status == WEB_EOF && w->painted) s->page = TOOLS;
        web_stop(w, s);
    }
    return status;
}

#ifdef OPENFLIP_WEB_RAM
static bool open_trial(struct phone *s, struct foreground *w, const char *path, int64_t now, bool online)
{
    if (s->page != HOME || s->closed || s->call || s->power.present == 0 ||
        s->power.voltage_uv < 3400000 || power_above_design(&s->power)) return false;
    if (online) {
        s->page = TOOLS;
        s->selection = BROWSER;
        return dispatch(s, w, path, HS_OK, now) && s->web_open;
    }
    for (int i = 0; i < COUNT(web_tools); ++i) {
        if (strcmp(web_tools[i].id, "wikipedia")) continue;
        s->page = TOOLS;
        s->selection = FIRST_WEB + i;
        return dispatch(s, w, path, HS_OK, now) && s->web_open;
    }
    return false;
}
#endif

static int session(bool trial, bool quick, const char *socket_path)
{
    // Only the RAM init on the verified Nokia board produces this summary.
    char storage[64] = {0};
    char radio[128] = {0};
    struct utsname os;
    const char *release = "unknown";
    if (!uname(&os) && (!strcmp(os.release, "6.18.71-openflip") ||
                        !strcmp(os.release, "6.12.1-msm8916"))) release = os.release;
    FILE *inventory = fopen("/openflip-radio", "r");
    if (inventory) {
        if (!fgets(radio, sizeof radio, inventory) || strncmp(radio, "OPENFLIP_RADIO ", 15) ||
            radio[15 + strspn(radio + 15, "0123456789 ")] != '\n') radio[0] = 0;
        fclose(inventory);
    }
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
    struct phone s = {.page = SPLASH, .trial = trial, .quick = quick, .cell = PHONE_SNAPSHOT_UNKNOWN};
#ifndef OPENFLIP_NO_SYSTEM_BUS
    struct phone_client *phone = phone_client_open();
    s.monitor_cell = true;
#endif
    struct foreground web = { .fd = -1 };
    unsigned duration = quick ? QUICK_SECONDS : TEST_SECONDS;
#ifdef OPENFLIP_WEB_RAM
    const bool wiki_trial = socket_path && !trial;
#ifdef OPENFLIP_WIFI
    const bool online = wiki_trial && !access("/openflip-online", F_OK);
#else
    const bool online = false;
#endif
    if (wiki_trial) duration = online ? 600 : 60;
    int64_t wiki_start = -1;
    int first_paint_ms = -1;
    unsigned wiki_frames = 0;
#endif
    const int64_t start = monotonic_ms();
#if defined(OPENFLIP_WIFI) && defined(OPENFLIP_WEB_RAM)
    if (wiki_trial) {
        // Early init already showed the splash and first-run UI. Skip goes
        // straight to Home. The offline Wikipedia Tool is still available.
        s.page = HOME;
    }
#endif
    const int64_t deadline = trial ? INT64_MAX : start + duration * 1000;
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
        if (now >= deadline) break;
#ifndef OPENFLIP_NO_SYSTEM_BUS
        if (phone_client_update(phone, &s.cell) && !s.closed && !s.call &&
            s.page == TOOL && s.selection == DEVICE_INFO) {
            cached = false;
            next_frame = 0;
        }
#endif
        if (web_interrupted(&web, &s, now)) { cached = false; next_frame = 0; }
        if (!clock_base && serial >= 0 && now >= next_clock_poll) {
            if (sync_clock(serial, now)) { cached = false; next_frame = 0; }
            next_clock_poll = now + 250;
        }
        if (s.page == SPLASH && age >= SPLASH_MS) {
            s.page = HOME;
#ifdef OPENFLIP_WEB_RAM
            if (wiki_trial && open_trial(&s, &web, socket_path, now, online)) wiki_start = now;
#endif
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
        bool visible = !web.painted && (!s.closed || (cover_ready && cover_until));
#ifdef OPENFLIP_WIFI
        if ((s.closed || s.call) && s.page == CAMERA) s.page = HOME;
        bool viewfinder = visible && !s.closed && !s.call && s.page == CAMERA;
        if (!viewfinder && camera.state != CAMERA_IDLE) camera_reset();
        bool scanning = visible && !s.closed && !s.call && s.page == TOOL && s.selection == QR_READER;
        if (!scanning && qr_tool.status != SCAN_IDLE) scan_end(&qr_tool);
        if (scanning && qr_tool.status == SCAN_IDLE) scan_start(&qr_tool);
#endif
        bool matrix = visible && (s.closed || s.page == HOME) && !s.theme;
        if (!matrix) rain_start = -1;
        else if (rain_start < 0) {
            rain_start = now;
            raining = false;
            frames = draw_max_ms = 0;
        }
        if (visible && now >= next_frame) {
            int splash_next = s.page == SPLASH ? splash_step((int)age) : 0;
            bool animation = matrix;
            tick = matrix ? (unsigned)(now - rain_start) : 0;
            int64_t minute = clock_base ? (now + clock_base)/60000 : time(NULL)/60;
#ifdef OPENFLIP_WIFI
            if (viewfinder) camera_update();
            if (scanning) scan_step(&qr_tool, false);
#endif
            if (animation && cached && minute == last_minute) rain(pixels, tick, s.closed);
            else live_frame(&s, now);
#ifdef OPENFLIP_WIFI
            if (viewfinder && (camera.state == CAMERA_LIVE || camera.state == CAMERA_REVIEW))
                memcpy(pixels + CAMERA_TOP * WIDTH, camera.frame, sizeof camera.frame);
            if (scanning) scan_preview(&qr_tool, pixels);
#endif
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
                // Count the wake interval from the first completed draw,
                // excluding panel startup. Animation must not extend wake.
                if (cover_state != 1) cover_until = monotonic_ms() + COVER_AWAKE_MS;
                cover_state = 1;
            } else if (handset_draw(pixels)) { result = 1; break; }
            int64_t done = monotonic_ms();
            if (animation) {
                // Restart the sample window before the six-digit monitor
                // field overflows. Rain itself keeps its wrap-safe clock.
                if (frames == REPORT_MAX) frames = 0;
                if (!frames) first_frame = now;
                else if (now - previous_start > max_gap_ms)
                    max_gap_ms = now - previous_start > REPORT_MAX ? REPORT_MAX : (unsigned)(now - previous_start);
                previous_start = now;
                last_frame = done;
                frames++;
                if (done - now > draw_max_ms)
                    draw_max_ms = done - now > REPORT_MAX ? REPORT_MAX : (unsigned)(done - now);
            }
            // Deadlines are measured from the start of the frame, never the
            // end of a blocking SPI write. Poll input even when a frame is late.
            if (animation) next_frame = now + RAIN_MS;
#ifdef OPENFLIP_WIFI
            else if (viewfinder && camera.source) next_frame = now + 66;
            else if (scanning && qr_tool.camera) next_frame = now + 80;
#endif
            else if (!s.closed && s.page == APP)
                next_frame = s.app[0]->next ? s.app[0]->next(now) : APP_IDLE;
            else if (s.page == SPLASH) next_frame = start + splash_next;
            else if (s.closed || s.page == HOME) {
                int64_t wall = clock_base ? now + clock_base : (int64_t)time(NULL)*1000;
                next_frame = now + 60000 - (wall % 60000);
            } else next_frame = deadline; // Static pages redraw on input or data changes.
        }
        if (now >= next_report) {
            if (serial < 0) serial = open_monitor();
            unsigned fps10 = rate_tenths(frames, last_frame - first_frame);
            char diagnostics[288] = {0}, memory[128] = {0};
            if (now >= next_power) {
                struct power_snapshot p;
#ifdef OPENFLIP_WEB_RAM
                if (wiki_trial) {
                    char pair[64];
                    int status = web_voltage(pair, &p);
                    char bms[BMS_RECORD_SIZE];
                    web_bms_record(bms, &p);
                    if (status != VOLT_OK) {
                        web_stop(&web, &s);
                        int n = snprintf(diagnostics, sizeof diagnostics, "%sOPENFLIP_WEB_POWER_STOP %d %d %d\n",
                                         bms, status, p.voltage_uv, p.usb_online);
                        if (serial >= 0 && n > 0 && n < (int)sizeof diagnostics) try_report(serial, diagnostics, n);
                        if (!s.closed && power_above_design(&p)) {
                            s.power = p;
                            s.page = TOOLS;
                            live_frame(&s, now);
                            handset_draw(pixels);
                        }
                        nanosleep(&(struct timespec){.tv_sec = 1}, NULL);
                        result = 1;
                        break;
                    }
#ifdef OPENFLIP_WIFI
                    if (online) web_memory_report(memory);
#endif
                    snprintf(diagnostics, sizeof diagnostics, "%s%s\n%s %d %d %u %d\n",
                             bms, pair, online ? "OPENFLIP_BROWSER" : "OPENFLIP_WIKI",
                             s.web_open, web.painted, wiki_frames, first_paint_ms);
                } else
#endif
                    p = power_read();
                bool header_changed = p.status != s.power.status || p.capacity != s.power.capacity ||
                                      p.present != s.power.present || p.voltage_uv != s.power.voltage_uv;
                bool high = power_above_design(&p);
                bool warning_changed = high != power_above_design(&s.power) ||
                    (high && p.usb_online != s.power.usb_online);
                if (!s.closed && (warning_changed || (s.page == HOME && header_changed) ||
                    (s.page == TOOL && s.selection == DEVICE_INFO))) {
                    cached = false;
                    next_frame = 0;
                }
                s.power = p;
#if defined(OPENFLIP_WIFI) && defined(OPENFLIP_WEB_RAM)
                // The initial paired reading must pass before the live launch.
                if (!next_power && online && open_trial(&s, &web, socket_path, now, true)) {
                    wiki_start = now;
                    next_frame = 0;
                    cached = false;
                }
#endif
                if (high && web.fd >= 0) {
                    web_stop(&web, &s);
                    s.page = TOOLS;
                    cached = false;
                    next_frame = 0;
                }
                int length = power_report(power, &s.power);
                if (length <= 0 || (size_t)length >= sizeof power) power[0] = 0;
                next_power = now + 10000;
#ifdef OPENFLIP_WEB_RAM
                if (wiki_trial) next_power = now + 1000;
#endif
            }
            char sample[1056];
            int size = snprintf(sample, sizeof sample,
                "OPENFLIP_TIMING %u %u\n"
                "OPENFLIP_COVER %u\n"
                "OPENFLIP_UI %d %d %u %u %u %d\n"
                "OPENFLIP_KERNEL %s\n"
                "%s%s%s%s%s%s"
                "OPENFLIP_RAM nokia-beatles modules_failed=0 display=1 key_presses=%u switches=%u remaining=%u\n",
                max_gap_ms, missed_reports, cover_state, managed, clock_base != 0, frames, fps10,
                draw_max_ms, compressed_usr, release,
                radio, power, diagnostics, memory, storage[0] ? "OPENFLIP_STORAGE " : "", storage,
                keys, switches, trial ? TRIAL_REMAINING : duration - (unsigned)(age / 1000));
            if (serial >= 0 && size > 0 && size < (int)sizeof sample && !try_report(serial, sample, size) &&
                missed_reports < REPORT_MAX)
                missed_reports++;
            next_report = now + 2000;
            if (next_power < next_report) next_report = next_power;
        }
        int64_t wake = !visible || next_report < next_frame ? next_report : next_frame;
        if (serial >= 0 && !clock_base && next_clock_poll < wake) wake = next_clock_poll;
        if (cover_until && cover_until < wake) wake = cover_until;
        if (wake > deadline) wake = deadline;
        if (web.retry_at && wake > web.retry_at) wake = web.retry_at;
        if (web.fd >= 0 && !web.painted && wake > web.deadline) wake = web.deadline;
        int wait = poll_delay(wake, monotonic_ms());
        struct pollfd peer = { .fd = -1 };
#ifndef OPENFLIP_NO_SYSTEM_BUS
        wait = phone_client_poll(phone, &peer, wait);
#endif
        handset_digit_holds(!s.closed && !s.call && (web.painted ||
            (s.page == APP && s.app[0]->typing && s.app[0]->typing())));
        enum handset_key key = handset_poll_with_peers(wait, web.fd, peer);
        if (key == HS_NONE) {
            if (web.fd < 0) continue;
            if (web_interrupted(&web, &s, monotonic_ms())) {
                cached = false;
                next_frame = 0;
                continue;
            }
            enum web_read_result status = web_update(&web, &s);
            if (status == WEB_FRAME) {
                if (handset_draw(pixels)) { result = 1; break; }
#ifdef OPENFLIP_WEB_RAM
                if (wiki_trial && (online ? !web.profile : web.profile && !strcmp(web.profile->id, "wikipedia"))) {
                    wiki_frames++;
                    if (first_paint_ms < 0 && wiki_start >= 0 && (online || portal_painted(pixels)))
                        first_paint_ms = (int)(monotonic_ms() - wiki_start);
                }
#endif
            } else if (status != WEB_WAIT) {
                cached = false;
                next_frame = 0;
            }
            continue;
        }
        unsigned *counter = key == HS_CLOSED || key == HS_OPENED ? &switches : &keys;
        if (*counter < UINT_MAX) ++*counter;
        if (s.page == SPLASH) {
            s.page = HOME;
            next_frame = 0;
            if (trial && (key == HS_END || key == HS_POWER)) {
                s.end_guard = monotonic_ms() + 400;
                continue;
            }
        }
        bool changed = dispatch(&s, &web, socket_path, key, monotonic_ms());
        if (s.confirmed_off) break; // The trial service handles shutdown on clean exit.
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
                cover_until = monotonic_ms() + COVER_AWAKE_MS;
                changed = true;
            }
            next_report = 0;
        }
        if (changed) {
            cached = false;
            next_frame = 0;
        }
    }
    web_stop(&web, &s);
#ifdef OPENFLIP_WIFI
    camera_reset();
    scan_end(&qr_tool);
#endif
#ifndef OPENFLIP_NO_SYSTEM_BUS
    phone_client_close(phone);
#endif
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
static void check_phone_info(void)
{
    struct phone s = { .page = TOOL, .selection = DEVICE_INFO, .trial = true, .monitor_cell = true,
        .cell = PHONE_SNAPSHOT_UNKNOWN,
        .power = { .voltage_uv = 5000000, .usb_online = 1, .limit_ua = 540000 } };
    CHECK(!*cell_format(&s.cell).details);
    CHECK(!strcmp(cell_format(&s.cell).state, "Phone status unknown"));
    s.cell.known = true;
    CHECK(!strcmp(cell_format(&s.cell).state, "Modem service offline"));
    s.cell = (struct phone_snapshot){true, true, PHONE_MODEM_ENABLED, PHONE_SIM_READY, 5, 0};
    CHECK(!strcmp(cell_format(&s.cell).state, "Roaming"));
    CHECK(!strcmp(cell_format(&s.cell).details, "SIM ready / Signal 0%"));
    s.cell.signal = -1;
    CHECK(!strcmp(cell_format(&s.cell).details, "SIM ready / Signal --"));
    s.cell.signal = 100;
    s.cell.registration = 7;
    interactive = true;
    for (s.theme = 0; s.theme < COUNT(palettes); ++s.theme) {
        render(&s, "", "", 0);
        lv_obj_t *root = lv_screen_active();
        bool warning = false, voltage = false, details = false, network = false;
        for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
            lv_obj_t *obj = lv_obj_get_child(root, i);
            const char *text = lv_label_get_text(obj);
            CHECK(lv_obj_get_height(obj) <= 22);
            warning |= !strcmp(text, "UNPLUG USB");
            voltage |= !strcmp(text, "Above design voltage");
            details |= !strcmp(text, "SIM ready / Signal 100%");
            network |= !strcmp(text, "Roaming / SMS only");
        }
        CHECK(warning && voltage && details && network);
    }
    interactive = false;
}

static void check_foreground(void)
{
    struct phone s = { .page = TOOLS, .selection = FIRST_WEB, .trial = true };
    struct foreground w = { .fd = -1 };
    CHECK(dispatch(&s, &w, NULL, HS_OK, 0) && !s.web_open);
    CHECK(dispatch(&s, &w, NULL, HS_BACK, 1) && s.page == TOOLS);
    // A real local seqpacket listener proves the launcher sends only the ID.
    // A private path is created for this process and removed before any checks.
    char dir[] = "/tmp/of-web-XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    int listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK, 0);
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s/s", dir);
    CHECK(listener >= 0 && !bind(listener, (struct sockaddr *)&addr, sizeof addr) && !listen(listener, 1));
    // Browser is a distinct socket identity and has no registry profile.
    s.selection = BROWSER;
    CHECK(dispatch(&s, &w, addr.sun_path, HS_OK, 2));
    int generic = accept(listener, NULL, NULL);
    CHECK(generic >= 0 && w.fd >= 0 && s.web_open && !w.profile);
    char first[33] = {0};
    CHECK(recv(generic, first, sizeof first, MSG_DONTWAIT) == 7 && !strcmp(first, "browser"));
    w.painted = true;
    CHECK(!dispatch(&s, &w, NULL, HS_RIGHT_SOFT, 3));
    CHECK(recv(generic, first, sizeof first, MSG_DONTWAIT) == 1 && first[0] == HS_RIGHT_SOFT);
    CHECK(!dispatch(&s, &w, NULL, HS_HOLD_3, 3));
    CHECK(recv(generic, first, sizeof first, MSG_DONTWAIT) == 1 && first[0] == HS_HOLD_3);
    CHECK(dispatch(&s, &w, NULL, HS_CLOSED, 4) && w.fd == -1 && s.page == TOOLS);
    CHECK(dispatch(&s, &w, NULL, HS_OPENED, 5) && !s.web_open);
    close(generic);
#ifdef OPENFLIP_WEB_RAM
    struct phone snapshot = { .page = HOME, .power = { .present = 1, .voltage_uv = 4200000 } };
    struct foreground probe = { .fd = -1 };
    CHECK(open_trial(&snapshot, &probe, addr.sun_path, 6, false));
    int wiki = accept(listener, NULL, NULL);
    char requested[33] = {0};
    CHECK(wiki >= 0 && recv(wiki, requested, sizeof requested, MSG_DONTWAIT) == 9 &&
          !strcmp(requested, "wikipedia"));
    web_stop(&probe, &snapshot);
    close(wiki);
    snapshot.page = HOME;
    CHECK(open_trial(&snapshot, &probe, addr.sun_path, 7, true));
    int live = accept(listener, NULL, NULL);
    memset(requested, 0, sizeof requested);
    CHECK(live >= 0 && recv(live, requested, sizeof requested, MSG_DONTWAIT) == 7 &&
          !strcmp(requested, "browser"));
    probe.painted = true;
    CHECK(!dispatch(&snapshot, &probe, addr.sun_path, HS_LEFT_SOFT, 8));
    CHECK(recv(live, requested, sizeof requested, MSG_DONTWAIT) == 1 && requested[0] == HS_LEFT_SOFT);
    CHECK(!dispatch(&snapshot, &probe, addr.sun_path, HS_RIGHT_SOFT, 9));
    CHECK(recv(live, requested, sizeof requested, MSG_DONTWAIT) == 1 && requested[0] == HS_RIGHT_SOFT);
    web_stop(&probe, &snapshot);
    close(live);
    puts("OPENFLIP_WIKI_LAUNCH_OK");
#endif
    s.selection = FIRST_WEB;
    CHECK(dispatch(&s, &w, addr.sun_path, HS_RIGHT_SOFT, 10));
    int peer = accept(listener, NULL, NULL);
    close(listener);
    CHECK(!unlink(addr.sun_path) && !rmdir(dir));
    CHECK(peer >= 0 && w.fd >= 0 && s.web_open && !w.painted);
    char id[33] = {0};
    CHECK(recv(peer, id, sizeof id, MSG_DONTWAIT) == 8 && !strcmp(id, "whatsapp"));
    CHECK(web_update(&w, &s) == WEB_WAIT);
    CHECK(!dispatch(&s, &w, NULL, HS_DIGIT_1, 11));
    CHECK(recv(peer, id, sizeof id, MSG_DONTWAIT) < 0 && errno == EAGAIN);
    int capacity = WEB_FRAME_BYTES;
    CHECK(!setsockopt(peer, SOL_SOCKET, SO_SNDBUF, &capacity, sizeof capacity));
    memset(pixels, 0x5a, sizeof pixels);
    CHECK(send(peer, pixels, sizeof pixels, MSG_DONTWAIT) == (ssize_t)sizeof pixels);
    memset(pixels, 0, sizeof pixels);
    CHECK(web_update(&w, &s) == WEB_FRAME && w.painted);
    CHECK(pixels[0] == 0x5a5a && pixels[WEB_PIXELS-1] == 0x5a5a);
    CHECK(!dispatch(&s, &w, NULL, HS_DOWN, 12));
    CHECK(recv(peer, id, sizeof id, MSG_DONTWAIT) == 1 && id[0] == HS_DOWN);
    CHECK(dispatch(&s, &w, NULL, HS_CLOSED, 13) && w.fd == -1 && s.page == TOOLS);
    CHECK(!s.web_open && recv(peer, id, sizeof id, MSG_DONTWAIT) == 0);
    close(peer);
    CHECK(dispatch(&s, &w, addr.sun_path, HS_OPENED, 14) && w.fd == -1 && s.page == TOOLS);

    for (int test = 0; test < 14; test++) {
        int pair[2];
        CHECK(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair));
        s = (struct phone){ .page = TOOL, .selection = test < 7 ? FIRST_WEB : BROWSER, .web_open = true };
        w = (struct foreground){ .fd = pair[0], .profile = web_intent(&s).profile, .deadline = WEB_START_MS };
        if (test % 7 == 0) {
            CHECK(!web_interrupted(&w, &s, WEB_START_MS - 1));
            CHECK(web_interrupted(&w, &s, WEB_START_MS));
        } else if (test % 7 == 1) {
            CHECK(send(pair[1], id, 1, MSG_DONTWAIT) == 1);
            CHECK(web_update(&w, &s) == WEB_ERROR);
        } else if (test % 7 == 2) {
            w.painted = true;
            CHECK(dispatch(&s, &w, NULL, HS_END, 0) && s.page == HOME);
        } else if (test % 7 == 3) {
            w.painted = true;
            input(&s, RING);
            CHECK(web_interrupted(&w, &s, 1) && s.page == TOOLS && s.call == RINGING);
        } else if (test % 7 == 4) {
            CHECK(dispatch(&s, &w, NULL, HS_LEFT_SOFT, 1) && s.page == TOOLS);
        } else if (test % 7 == 5) {
            w.painted = true;
            s.power.voltage_uv = 4482000;
            CHECK(web_interrupted(&w, &s, 1));
        } else {
            w.painted = true;
            CHECK(!shutdown(pair[1], SHUT_WR));
            CHECK(web_update(&w, &s) == WEB_EOF && s.page == TOOLS);
        }
        CHECK(w.fd == -1 && !s.web_open);
        close(pair[1]);
    }
    for (int i = 0; i < 8; ++i) {
        int pair[2];
        CHECK(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair));
        s = (struct phone){ .page = TOOL, .selection = i == 1 ? FIRST_WEB + 1 : FIRST_WEB, .web_open = true };
        w = (struct foreground){ .fd = pair[0], .profile = web_intent(&s).profile,
                                 .socket_path = addr.sun_path, .painted = true };
        CHECK(dispatch(&s, &w, addr.sun_path, HS_LEFT_SOFT, 100));
        CHECK(w.hidden && !w.painted && !s.web_open && s.page == TOOLS);
        CHECK(recv(pair[1], id, sizeof id, MSG_DONTWAIT) == 1 && (uint8_t)id[0] == WEB_HIDE);
        CHECK(!web_interrupted(&w, &s, 101));
        if (i < 2) {
            pixels[0] = 0x4321;
            CHECK(send(pair[1], pixels, sizeof pixels, MSG_DONTWAIT) == sizeof pixels);
            pixels[0] = 0x9876;
            CHECK(web_update(&w, &s) == WEB_WAIT && pixels[0] == 0x9876);
            CHECK(dispatch(&s, &w, addr.sun_path, HS_OK, 102));
            CHECK(w.fd == pair[0] && !w.hidden && w.resuming && s.web_open);
            CHECK(recv(pair[1], id, sizeof id, MSG_DONTWAIT) == 1 && (uint8_t)id[0] == WEB_SHOW);
            CHECK(send(pair[1], pixels, sizeof pixels, MSG_DONTWAIT) == sizeof pixels);
            CHECK(web_update(&w, &s) == WEB_FRAME && w.painted && !w.resuming);
            CHECK(dispatch(&s, &w, addr.sun_path, HS_END, 103) && s.page == HOME);
        } else if (i == 2) {
            CHECK(!web_interrupted(&w, &s, 99 + WEB_WARM_MS));
            CHECK(web_interrupted(&w, &s, 100 + WEB_WARM_MS));
        } else if (i == 3) {
            CHECK(dispatch(&s, &w, addr.sun_path, HS_DOWN, 101) && w.hidden);
            CHECK(dispatch(&s, &w, addr.sun_path, HS_OK, 102));
            CHECK(w.fd == -1 && w.retry_at > 102 && w.profile == &web_tools[1]);
            CHECK(dispatch(&s, &w, addr.sun_path, HS_CLOSED, 103) && !w.retry_at);
        } else if (i == 4) {
            input(&s, RING);
            CHECK(web_interrupted(&w, &s, 102) && s.call == RINGING);
        } else if (i == 5) {
            CHECK(dispatch(&s, &w, addr.sun_path, HS_CLOSED, 102) && s.closed);
        } else if (i == 6) {
            CHECK(!shutdown(pair[1], SHUT_WR));
            CHECK(web_update(&w, &s) == WEB_EOF && s.page == TOOLS);
        } else {
            CHECK(dispatch(&s, &w, addr.sun_path, HS_OK, 102) && w.resuming);
            CHECK(!shutdown(pair[1], SHUT_WR));
            CHECK(web_update(&w, &s) == WEB_WAIT && w.retry_at);
            CHECK(dispatch(&s, &w, addr.sun_path, HS_END, 103) && !w.retry_at);
        }
        CHECK(w.fd == -1 && !s.web_open);
        close(pair[1]);
    }
    puts("OPENFLIP_WEB_WARM_OK");
    puts("OPENFLIP_WEB_FOREGROUND_OK");
}

static bool save_frame(const char *name, int count)
{
    char path[80];
    snprintf(path, sizeof path, "%s.rgb565", name);
    FILE *file = fopen(path, "wb");
    if (!file) return false;
    bool ok = fwrite(pixels, sizeof *pixels, count, file) == (size_t)count;
    return fclose(file) == 0 && ok;
}

static bool dump;
static unsigned frame(const struct phone *s, const char *name)
{
    unsigned before = flushes;
    render(s, "09:41", "THU 31 DEC", 0);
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
        CHECK(save_frame(name, count));
    }
    printf("LVGL %s 240x%d %08x\n", name, count / WIDTH, hash);
    return hash;
}

#ifdef OPENFLIP_PC
// Press keys on a virtual clock and save the real screens, for example
//   --keys ok ok +1500 =stopwatch. +n waits n ms and =name writes a frame.
static int press_keys(char **word)
{
    static const char *const names[] = {
        [HS_UP] = "up", [HS_DOWN] = "down", [HS_LEFT] = "left", [HS_RIGHT] = "right",
        [HS_OK] = "ok", [HS_BACK] = "back", [HS_LEFT_SOFT] = "menu-left",
        [HS_RIGHT_SOFT] = "menu-right", [HS_END] = "end", [HS_CALL] = "call",
        [HS_CLOSED] = "close", [HS_OPENED] = "open", [HS_STAR] = "*", [HS_HASH] = "#",
        [HS_VOLUME_UP] = "vol+", [HS_VOLUME_DOWN] = "vol-"
    };
    struct phone s = { .page = HOME };
    int64_t now = 1000;
    for (; *word; ++word) {
        enum handset_key key = HS_NONE;
        if (**word == '+') now += strtol(*word + 1, NULL, 10);
        else if (**word == '=') {
            live_frame(&s, now);
            if (!save_frame(*word + 1, WIDTH * (s.closed ? COVER_H : MAIN_H))) return 1;
        } else if (!strncmp(*word, "theme-", 6)) s.theme = (*word)[6] - '0';
        else if (**word >= '0' && **word <= '9') key = HS_DIGIT_0 + **word - '0';
        else if (!strncmp(*word, "hold-", 5)) key = HS_HOLD_0 + (*word)[5] - '0';
        else {
            for (int i = 0; i < COUNT(names); ++i)
                if (names[i] && !strcmp(names[i], *word)) key = (enum handset_key)i;
            if (key == HS_NONE) {
                fprintf(stderr, "Unknown key %s\n", *word);
                return 2;
            }
        }
        if (key == HS_NONE) continue;
        handle_key(&s, key, now);
        now += 100;
    }
    return 0;
}
#endif

int main(int argc, char **argv)
{
    dump = argc == 2 && !strcmp(argv[1], "--frames");
    bool web_handset = argc == 2 && !strcmp(argv[1], "--web-handset");
    bool web_trial = argc == 2 && !strcmp(argv[1], "--web-trial");
    bool with_web = web_handset || web_trial;
    bool trial = web_trial || (argc == 2 && !strcmp(argv[1], "--trial"));
    bool quick = argc == 2 && !strcmp(argv[1], "--quick");
    bool live = trial || quick || web_handset || (argc == 2 && !strcmp(argv[1], "--handset"));
    bool setup = false;
#ifdef OPENFLIP_WIFI
    bool first_run = argc == 2 && !strcmp(argv[1], "--first-run");
    setup = first_run || (argc == 2 && !strcmp(argv[1], "--wifi-setup"));
#endif
    bool keys = false;
#ifdef OPENFLIP_PC
    keys = argc > 2 && !strcmp(argv[1], "--keys");
#endif
    if (!live && !setup && !dump && !keys && !(argc == 2 && !strcmp(argv[1], "--self-test"))) {
        fprintf(stderr, "Usage: openflip-shell --self-test | --frames | --handset | --quick | --trial | --web-trial | --web-handset\n");
        return 2;
    }
    lv_init();
    display = lv_display_create(WIDTH, MAIN_H);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(display, flush);
    lv_display_set_buffers(display, pixels, NULL, sizeof pixels, LV_DISPLAY_RENDER_MODE_FULL);
#ifdef OPENFLIP_WIFI
    if (first_run) return wifi_first_run();
    if (setup) return wifi_setup();
#endif
#ifdef OPENFLIP_PC
    if (keys) return press_keys(argv + 2);
#endif
    if (live) return session(trial, quick, with_web ? WEB_SOCKET_PATH : NULL);
    if (getppid() == 1 && !access("/run/systemd/system", F_OK)) puts("OPENFLIP_SYSTEMD_OK");
    CHECK(handset_self_test() == 0);
    check_foreground();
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
    CHECK(handle_key(&test, HS_OK, 0) && test.page == APP && test.app[0] == &stopwatch_app);
    CHECK(stopwatch_app.next(0) == APP_IDLE);
    CHECK(handle_key(&test, HS_OK, 100) && stopwatch_app.next(100) == 200);
    CHECK(handle_key(&test, HS_CLOSED, 200) && test.closed);
    CHECK(!handle_key(&test, HS_OK, 300) && stopwatch_app.next(300) == 400);
    CHECK(handle_key(&test, HS_OPENED, 400) && !test.closed);
    CHECK(handle_key(&test, HS_RIGHT_SOFT, 5100) && stopwatch_app.next(5100) == APP_IDLE);
    unsigned paused = frame(&test, "stopwatch");
    CHECK(handle_key(&test, HS_HASH, 5200) && frame(&test, "stopwatch-zero") != paused);
    CHECK(!handle_key(&test, HS_HASH, 5200));
    CHECK(handle_key(&test, HS_LEFT_SOFT, 5201) && test.page == TOOLS && !test.app[0]);
    CHECK(handle_key(&test, HS_LEFT_SOFT, 5202) && test.page == HOME);
    CHECK(handle_key(&test, HS_END, 5300) && test.page == HOME);
    CHECK(handle_key(&test, HS_DIGIT_0, 5500) && test.page == DIAL);
    CHECK(handle_key(&test, HS_DIGIT_9, 5600) && !strcmp(test.number, "09"));
    CHECK(handle_key(&test, HS_BACK, 5700) && !strcmp(test.number, "0"));
    CHECK(handle_key(&test, HS_END, 5800) && test.page == HOME);
    CHECK(handle_key(&test, HS_RIGHT_SOFT, 5900) && test.page == CAMERA);
    puts("OPENFLIP_HANDSET_UI_OK");
    CHECK(poll_delay(0, 10) == 0 && poll_delay(42, 10) == 32);
    CHECK(poll_delay(INT64_MAX, 10) == INT_MAX);
    CHECK(rate_tenths(900001, 60000000) == 150 && rate_tenths(1, 0) == 0);
    struct phone trial_ui = {.page = HOME};
    CHECK(handle_key(&trial_ui, HS_END, 0) && trial_ui.page == HOME);
    trial_ui.trial = true;
    CHECK(handle_key(&trial_ui, HS_OK, 100) && trial_ui.page == TOOLS);
    CHECK(handle_key(&trial_ui, HS_END, 200) && trial_ui.page == HOME);
    CHECK(!handle_key(&trial_ui, HS_POWER, 220) && trial_ui.page == HOME);
    CHECK(handle_key(&trial_ui, HS_POWER, 800) && trial_ui.page == CONFIRM_OFF);
    CHECK(!handle_key(&trial_ui, HS_END, 850) && !trial_ui.confirmed_off);
    CHECK(!handle_key(&trial_ui, HS_RIGHT_SOFT, 860) && !trial_ui.confirmed_off);
    CHECK(handle_key(&trial_ui, HS_BACK, 900) && trial_ui.page == HOME);
    CHECK(handle_key(&trial_ui, HS_END, 1400) && trial_ui.page == CONFIRM_OFF);
    CHECK(handle_key(&trial_ui, HS_LEFT_SOFT, 1600) && trial_ui.page == HOME);
    CHECK(handle_key(&trial_ui, HS_END, 1900) && trial_ui.page == CONFIRM_OFF);
    CHECK(handle_key(&trial_ui, HS_CLOSED, 2000) && trial_ui.page == HOME);
    CHECK(!handle_key(&trial_ui, HS_OK, 2100) && !trial_ui.confirmed_off);
    CHECK(handle_key(&trial_ui, HS_OPENED, 2200) && trial_ui.page == HOME);
    CHECK(handle_key(&trial_ui, HS_END, 2600) && trial_ui.page == CONFIRM_OFF);
    CHECK(handle_key(&trial_ui, HS_OK, 3000) && trial_ui.confirmed_off);
    puts("OPENFLIP_TRIAL_UI_OK");
    struct phone s = {.page = SPLASH};
    if (dump) {
        for (int i = 0; i <= CAPTION_LEN; ++i) {
            char name[32];
            snprintf(name, sizeof(name), "type-%02d", i);
            splash_step(i * TYPE_STEP_MS);
            frame(&s, name);
        }
    }
    CHECK(splash_step(0) == TYPE_STEP_MS && cursor_on && !caption[0]);
    frame(&s, "splash-start");
    CHECK(splash_step(8*TYPE_STEP_MS) == 9*TYPE_STEP_MS && !strcmp(caption, "OpenFlip"));
    frame(&s, "splash-typing");
    CHECK(splash_step(TYPE_MS) == TYPE_MS + CURSOR_HALF_MS && cursor_on && !strcmp(caption, SPLASH_TEXT));
    unsigned printed = frame(&s, "splash");
    splash_step(TYPE_MS + CURSOR_HALF_MS);
    CHECK(!cursor_on && printed != frame(&s, "cursor-off"));
    CHECK(splash_step(TYPE_MS + 2*CURSOR_HALF_MS) == SPLASH_MS && cursor_on);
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
    for (int i = s.selection; i < THEME_PICKER; ++i) input(&s, DOWN);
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
        render(&s, "09:41", "THU 31 DEC", 0);
    }
    CHECK(!s.closed && lv_mem_test() == LV_RESULT_OK);
    struct phone web = {.page = HOME};
    CHECK(handle_key(&web, HS_LEFT_SOFT, 0) && web.page == TOOLS);
    for (int i = 0; i < FIRST_WEB; ++i) CHECK(handle_key(&web, HS_DOWN, 0));
    CHECK(web.selection == FIRST_WEB && web_intent(&web).mode == WEB_NONE);
    CHECK(handle_key(&web, HS_OK, 0));
    struct web_intent request = web_intent(&web);
    CHECK(request.mode == WEB_STANDALONE && !strcmp(request.profile->id, "whatsapp"));
    CHECK(!strcmp(request.profile->url, "https://web.whatsapp.com/"));
    CHECK(!request.profile->search_url && !handle_key(&web, HS_DOWN, 0));
    CHECK(!strcmp(request.profile->origins[0], "https://web.whatsapp.com") && !request.profile->origins[1]);
    unsigned chat = frame(&web, "whatsapp");
    CHECK(handle_key(&web, HS_CLOSED, 0) && web_intent(&web).mode == WEB_NONE);
    CHECK(handle_key(&web, HS_OPENED, 0) && web_intent(&web).profile == request.profile);
    input(&web, RING);
    CHECK(web_intent(&web).mode == WEB_NONE);
    input(&web, END);
    CHECK(web_intent(&web).profile == request.profile);
    CHECK(handle_key(&web, HS_BACK, 0) && web.page == TOOLS && web.selection == FIRST_WEB);
    frame(&web, "whatsapp-tools");
    puts("OPENFLIP_WHATSAPP_ROUTE_OK");
    CHECK(handle_key(&web, HS_DOWN, 0) && handle_key(&web, HS_OK, 0));
    request = web_intent(&web);
    CHECK(request.mode == WEB_STANDALONE && !strcmp(request.profile->id, "wikipedia"));
    CHECK(!strcmp(request.profile->url, "https://www.wikipedia.org/"));
    CHECK(request.profile->search_key == HS_RIGHT && !handle_key(&web, HS_RIGHT, 0));
    unsigned wiki = frame(&web, "wikipedia");
    CHECK(chat != wiki);
    CHECK(handle_key(&web, HS_CLOSED, 0) && web_intent(&web).mode == WEB_NONE);
    CHECK(handle_key(&web, HS_OPENED, 0) && web_intent(&web).profile == request.profile);
    input(&web, RING);
    CHECK(web_intent(&web).mode == WEB_NONE);
    input(&web, END);
    CHECK(web_intent(&web).profile == request.profile);
    CHECK(handle_key(&web, HS_BACK, 0) && web.page == TOOLS && web.selection == FIRST_WEB+1);
    CHECK(web_intent(&web).mode == WEB_NONE);
    CHECK(handle_key(&web, HS_DOWN, 0) && web.selection == FIRST_WEB+2);
    frame(&web, "uber-tools");
    CHECK(handle_key(&web, HS_OK, 0));
    request = web_intent(&web);
    CHECK(request.mode == WEB_STANDALONE && !strcmp(request.profile->id, "uber"));
    CHECK(!strcmp(request.profile->url, "https://m.uber.com/") && !request.profile->search_url);
    CHECK(!handle_key(&web, HS_DOWN, 0));
    unsigned uber = frame(&web, "uber");
    CHECK(uber != chat && uber != wiki);
    CHECK(handle_key(&web, HS_CLOSED, 0) && web_intent(&web).mode == WEB_NONE);
    CHECK(handle_key(&web, HS_OPENED, 0) && web_intent(&web).profile == request.profile);
    CHECK(handle_key(&web, HS_BACK, 0) && web.page == TOOLS && web.selection == FIRST_WEB+2);
    puts("OPENFLIP_UBER_ROUTE_OK");
    for (int i = FIRST_WEB+2; i < BROWSER; ++i) CHECK(handle_key(&web, HS_DOWN, 0));
    CHECK(handle_key(&web, HS_RIGHT_SOFT, 0) && web_intent(&web).mode == WEB_BROWSER);
    CHECK(!web_intent(&web).profile && frame(&web, "browser") != wiki);
    CHECK(handle_key(&web, HS_LEFT_SOFT, 0) && web.page == TOOLS && web.selection == BROWSER);
    CHECK(web_intent(&web).mode == WEB_NONE && lv_mem_test() == LV_RESULT_OK);
    puts("OPENFLIP_WEB_TOOLS_OK");
    check_phone_info();
    CHECK(lv_mem_test() == LV_RESULT_OK);
    puts("OPENFLIP_LVGL_OK");
    return 0;
}
