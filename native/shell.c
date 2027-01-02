// OpenFlip LVGL shell and framebuffer-only RAM development session.
#define _POSIX_C_SOURCE 200809L
#include "handset.h"
#include "cover.h"
#include "power.h"
#include "notices.h"
#include "device/fake.h"
#include "find/fake.h"
#include "hue/hue.h"
#include "mail/mail.h"
#include "spotify/spotify.h"
#include "media/play.h"
#include "phone/phone.h"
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
#include "os.h"
#include "os-test.h"
#include "platform.h"
#include "settings.h"
#include "home.h"
#include "lang.h"
#include "tools/places.h"
#include "tools/messages.h"
#include "tools/trains.h"
#include "wake.h"

enum { TEST_SECONDS = 300, QUICK_SECONDS = 45, TRIAL_REMAINING = 999, REPORT_MAX = 999999 };
#include "web/app.h"
#include "web/client.h"
#ifdef OPENFLIP_WIFI
#include "wifi-setup.h"
#include "guide.h"
#include "networks.h"
#include "qr/scan.h"
static struct scanner qr_tool, wifi_code;
// The centre key freezes the visible view in RAM only. Release the sensor
// during review and erase this copy on Back, a lid close or an interruption.
enum { CAMERA_TOP = UI_TOP, CAMERA_HEIGHT = UI_BOTTOM - UI_TOP };
static struct {
    struct qr_camera *source;
    enum { CAMERA_IDLE, CAMERA_OPENING, CAMERA_LIVE, CAMERA_REVIEW, CAMERA_ERROR } state;
    uint16_t frame[CAMERA_HEIGHT * WIDTH];
} camera;

// The camera or a scanner has a new picture, a code or an error.
static struct qr_camera *camera_running(void)
{
    return camera.source ? camera.source : qr_tool.camera ? qr_tool.camera : wifi_code.camera;
}

static bool camera_news(void)
{
    struct pollfd p = { .fd = qr_camera_fd(camera_running()), .events = POLLIN };
    return p.fd >= 0 && poll(&p, 1, 0) > 0;
}

// What a page with a picture shows around it
static int camera_page(bool viewfinder, bool scanning, bool joining)
{
    return viewfinder ? 1 + camera.state : scanning ? 16 + qr_tool.status : joining ? 32 + wifi_code.status : 0;
}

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
static uint16_t *pixels; // ui_frame(), also the target of web frames

#ifdef OPENFLIP_WIFI
static void draw_scanner(void) { scan_content(&qr_tool, false); }
static void tool_wifi(void *phone, const void *data, size_t size) { os_wifi_code(phone, data, size, os_now()); }
#endif

static bool scanner_open(const struct phone *s)
{
    const struct tool *t = tool_at(s->selection);
    return s->page == TOOL && !s->locked && t && t->kind == TOOL_QR;
}

#ifdef OPENFLIP_WIFI
// Wi-Fi reads a code to join a network, in Settings and in the first start.
static bool wifi_code_open(const struct phone *s)
{
    return s->page == APP && !s->locked && (s->app[0] == &wifi_app || s->app[0] == &guide_app) && wifi_scanning();
}

static void wifi_code_step(void)
{
    struct qr_result result = {0};
    int found = wifi_code.camera ? qr_camera_step(wifi_code.camera, 0, &result) : -1;
    if (found) {
        scan_end(&wifi_code);
        wifi_scanned(found > 0 ? result.data : NULL, result.length);
    }
    scan_clear(&result, sizeof result);
}
#endif

// The camera and the scanner own a device, so their keys are handled here.
static bool handle_key(struct phone *s, enum handset_key key, int64_t now)
{
#ifdef OPENFLIP_WIFI
    if (!s->closed && !s->call && !s->locked && key == HS_OK) {
        if (s->page == CAMERA) {
            if (camera.state == CAMERA_LIVE) {
                qr_camera_close(camera.source);
                camera.source = NULL;
                camera.state = CAMERA_REVIEW;
            } else if (camera.state == CAMERA_REVIEW || camera.state == CAMERA_ERROR) camera_reset();
            return true;
        }
        if (scanner_open(s) && !qr_tool.camera) {
            scan_start(&qr_tool);
            return true;
        }
    }
#endif
    return os_key(s, key, now);
}

static int64_t monotonic_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

// USB accepts one bounded display-clock sample per RAM boot. This never changes
// the RTC, writes storage, or sets system time for TLS or update verification.
static bool clock_synced;
static bool parse_time(const char *line, int64_t now)
{
    if (strncmp(line, "OF_TIME ", 8) || strlen(line) != 21 ||
        strspn(line + 8, "0123456789") != 13) return false;
    int64_t sample = strtoll(line + 8, NULL, 10);
    if (sample < 1735689600000LL || sample >= 4102444800000LL) return false;
    clock_show(now, sample);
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
#ifdef OPENFLIP_WIFI
    static const enum viewer views[] = {
        [CAMERA_IDLE] = VIEW_OPENING, [CAMERA_OPENING] = VIEW_OPENING, [CAMERA_LIVE] = VIEW_LIVE,
        [CAMERA_REVIEW] = VIEW_REVIEW, [CAMERA_ERROR] = VIEW_ERROR
    };
    s->camera = s->page == CAMERA ? views[camera.state] : qr_tool.camera ? VIEW_LIVE : VIEW_ERROR;
#endif
    os_draw(s, now);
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

// The socket to the browser host. Each pass compares it with what the open
// tool wants, so a slow or stopped host never keeps a key, End or the lid
// from working.
enum {
    WEB_START_MS = 30000,       // from connect to the host's first word
    WEB_WARM_MS = 15000,        // a page waits this long after its tool closed
    WEB_PAUSE_MS = 120000,      // and this long behind a call, the lock or the lid
    WEB_BACK_MS = 1000,         // one that ends this soon after it was shown again was already leaving
    WEB_AGAIN_MS = 60000,       // until a page that has to stay opens again, if it was lost out of sight
    WEB_TRIES = 5
};
static struct web_link {
    int fd;
    const struct web_tool *tool;
    char hello[WEB_HELLO_MAX];
    bool ready, hidden, rested;
    int64_t deadline, retry_at, close_at, again_at, back_until;
    int tries;
} web = { .fd = -1 };

bool web_link_send(const void *data, size_t size)
{
    return web.fd >= 0 && send(web.fd, data, size, MSG_DONTWAIT | MSG_NOSIGNAL) == (ssize_t)size;
}

static void web_stop(void)
{
    if (web.fd >= 0) close(web.fd);
    web = (struct web_link){ .fd = -1 };
}

// Starts, hides or ends the host. True if the screen needs a redraw.
static bool web_update(const struct phone *s, const char *path, bool dark, int64_t now)
{
    struct web_intent want = web_intent(s);
    bool shown = want.shown && !dark;
    if (!path || power_above_design(&s->power)) want.open = shown = false;
    bool ended = web_app_ended();
    char hello[WEB_HELLO_MAX];
    web_hello(hello, want.tool ? want.tool->id : "browser", home_zone_name(setting(SET_time_zone)), lang_code(), setting(SET_web_layouts));
    if (web.fd >= 0 && (ended || (want.open && strcmp(hello, web.hello)))) {
        bool changed = !ended && want.tool == web.tool;     // in Settings, so the same page loads again
        // systemd needs a moment to release its only place.
        web_stop();
        web.retry_at = now + 150;
        if (changed) return web_app_lost(true);
    }
    if (web.fd < 0) {
        // After the last try, only a new request from the owner starts over.
        if (web.tries >= WEB_TRIES && !shown) web.rested = true;
        else if (web.rested) web.tries = web.rested = 0;
        if (!want.open || !path || now < web.retry_at || web.tries >= WEB_TRIES) {
            if (!want.open) web_stop();
            return false;
        }
        // Wait for a place, but not while nobody is looking. Then there's no time to wake for either.
        web.retry_at = 0;
        if (!want.stays || shown || now >= web.again_at) web.again_at = 0;
        if (web.again_at || (!want.stays && (s->closed || os_urgent(s) || s->locked || dark))) return false;
        web.tool = want.tool;
        web.hidden = false;
        web.deadline = now + WEB_START_MS;
        strcpy(web.hello, hello);
        web.fd = web_connect(path, hello);
        if (web.fd >= 0) return false;
        web.retry_at = now + (200 << web.tries++);
        return web.tries == WEB_TRIES && web_app_lost(false);
    }
    if (!web.ready && now >= web.deadline) {
        web_stop();
        web.tries = WEB_TRIES;
        return web_app_lost(false);
    }
    if (shown == web.hidden && web.ready) {
        web.hidden = !shown;
        web.back_until = shown ? now + WEB_BACK_MS : 0;
        if (!web_visibility(web.fd, shown)) {
            web_stop();
            return web_app_lost(true);
        }
    }
    // The start screen of an open tool keeps its page for as long as the host
    // has the memory. Otherwise it goes after a while, unless it has a ride to follow.
    bool away = !want.open || (!want.stays && (s->closed || os_urgent(s) || s->locked || dark));
    if (!away) web.close_at = 0;
    else if (!web.close_at) web.close_at = now + (want.open ? WEB_PAUSE_MS : WEB_WARM_MS);
    else if (now >= web.close_at) {
        web_stop();
        return web_app_lost(true);
    }
    return false;
}

// A page that loads or plays keeps the screen on. It never turns it on: the one
// that was dropped in the dark loads again when the owner comes back.
static bool in_front(const struct phone *s, const struct app *app)
{
    return s->page == APP && s->app[0] == app && !s->closed && !s->locked && !s->call && !s->popup;
}

static bool page_keeps_lit(const struct phone *s, bool asleep)
{
    return !asleep && ((web_intent(s).shown && web_app_awake()) || (in_front(s, &messages_app) && messages_film()));
}

// A message from Signal or Telegram wakes the phone. Their service says when the phone has
// to stay awake, and when it should wake up for a sign of life or a look.
static void talk_rest(const struct phone *s, bool asleep, int64_t now)
{
    static int hold = -1;
    static int64_t next;
    int64_t look_at;
    talk_front(!asleep && in_front(s, &messages_app), !asleep && !s->closed, ui_status.wifi >= 0);
    bool awake = talk_awake(&look_at);
    wake_want(WAKE_TALK, look_at);
    if (!awake && hold >= 0) {
        close(hold);
        hold = -1;
    } else if (awake && hold < 0 && os_hardware.connected && now >= next) {
        hold = device_inhibit(os_device, "messages");
        next = now + 5000;
    }
}

static int64_t web_wake(int64_t wake)
{
    if (web.fd < 0 && web.retry_at && web.tries < WEB_TRIES && web.retry_at < wake) wake = web.retry_at;
    if (web.fd < 0 && web.again_at && web.tries < WEB_TRIES && web.again_at < wake) wake = web.again_at;
    if (web.fd >= 0 && !web.ready && web.deadline < wake) wake = web.deadline;
    if (web.fd >= 0 && web.close_at && web.close_at < wake) wake = web.close_at;
    return web_app_glide_due() < wake ? web_app_glide_due() : wake;
}

// One packet from the host. Only a picture that changes nothing else skips
// the redraw, by going straight into the frame that is on the screen.
enum web_change { WEB_SAME, WEB_PAGE, WEB_SCREEN };
static enum web_change web_read(int64_t now)
{
    static char text[WEB_TEXT_MAX];
    size_t size = 0;
    int rows = 0, file = -1;
    switch (web_receive(web.fd, web_app_room(), &rows, text, &size, &file)) {
    case WEB_WAIT: return WEB_SAME;
    case WEB_PICTURE:
        if (web_app_picture(rows, now)) return WEB_SCREEN;
        if (web.hidden || web_app_glide_due() < INT64_MAX) return WEB_SAME;
        if (os_noted() && web_app_tall()) return WEB_SCREEN; // The page would cover it
        return web_app_blit(pixels) ? WEB_PAGE : WEB_SAME;
    case WEB_TEXT:
        if (!web.ready) {
            web.ready = true;
            web.tries = 0;
        }
        if (file >= 0) {
            bool wanted = web_app_file(file);
            close(file);
            return wanted ? WEB_SCREEN : WEB_SAME;
        }
        return web_app_message(text, size, now) ? WEB_SCREEN : WEB_SAME;
    default: {
        // A host on its way out can still accept one connection.
        bool early = !web.ready, hidden = web.hidden || now < web.back_until;
        int tries = web.tries;
        web_stop();
        if (early && tries < WEB_TRIES) {
            web.tries = tries + 1;
            web.retry_at = now + (200 << tries);
            return WEB_SAME;
        }
        web.again_at = now + WEB_AGAIN_MS;
        return web_app_lost(hidden) ? WEB_SCREEN : WEB_SAME;
    }
    }
}

#ifdef OPENFLIP_WEB_RAM
// Only for the offline test image, which has a saved page to check.
static bool open_trial(struct phone *s, const char *path, int64_t now)
{
    if (!path || s->page != HOME || s->closed || s->call || s->power.present == 0 ||
        s->power.voltage_uv < BATTERY_MIN_UV || power_above_design(&s->power)) return false;
    int index = tool_find("wikipedia");
    if (!os_open(s, index, now)) return false;
    web_app_start(tool_at(index)->web->url);
    return true;
}
#endif

#ifndef OPENFLIP_NO_SYSTEM_BUS
static struct update_client *updates;
static void ask_update(enum update_request request) { update_client_send(updates, request); }
#endif

// The cover needs the inner panel to run, black. Without a cover that is off again.
// Both have the same light. With the driver it waits for the cover's picture, if
// the driver knows before the inner panel wakes up.
static int wake_cover(unsigned *state)
{
#ifdef OPENFLIP_COVER_DRIVER
    *state = cover_open();
    return *state ? handset_off() : handset_draw(NULL);
#else
    if (handset_draw(NULL)) return -1;
    *state = cover_open();
    return *state ? handset_off() : 0;
#endif
}

// A lasting session is the installed phone: no time limit, no test marks on the
// screens, and USB is left alone. A trial is a test that Home can end.
static int session(bool trial, bool quick, bool lasting, const char *socket_path)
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
    os_device = device_open();
    os_init();
    struct phone s = {.page = SPLASH, .trial = trial, .quick = quick};
    phone_open();
    talk_start();
    mail_open();
#ifndef OPENFLIP_NO_SYSTEM_BUS
    updates = update_client_open();
    os_update_send = ask_update;
    int64_t next_update = 0;
#endif
    unsigned duration = quick ? QUICK_SECONDS : TEST_SECONDS;
#ifdef OPENFLIP_WEB_RAM
    const bool wiki_trial = socket_path && !trial && !lasting;
#ifdef OPENFLIP_WIFI
    const bool online = wiki_trial && !access("/openflip-online", F_OK);
#else
    const bool online = false;
#endif
    if (wiki_trial) duration = online ? 600 : 60;
    // For the page that was opened last.
    int64_t wiki_start = -1;
    bool opening = false;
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
    const int64_t deadline = trial || lasting ? INT64_MAX : start + duration * 1000;
    int64_t next_frame = 0, next_report = 0, next_clock_poll = 0, rain_start = -1;
    int64_t next_power = 0;
    char power[POWER_REPORT_SIZE] = {0};
    int around = 0; // camera_page() of what is in the frame
    int64_t last_minute = -1, first_frame = 0, last_frame = 0;
    int serial = -1, result = 0;
    unsigned keys = 0, switches = 0, frames = 0, draw_max_ms = 0;
    unsigned missed_reports = 0, max_gap_ms = 0;
    int64_t previous_start = 0;
    bool cached = false, cover_ready = false;
    int64_t cover_until = 0, last_key = monotonic_ms(), last_press = last_key;
    bool asleep = false;
    int awake = -1, runs = -1; // While a screen is lit or something goes on, the phone must not suspend
    int64_t next_hold = 0, next_run_hold = 0, leave_by = 0;
    unsigned cover_state = 0;
    bool managed = getppid() == 1 && !access("/run/systemd/system", F_OK);
    struct statfs usr;
    struct statvfs flags;
    bool compressed_usr = !statfs("/usr", &usr) && usr.f_type == SQUASHFS_MAGIC &&
                          !statvfs("/usr", &flags) && (flags.f_flag & ST_RDONLY);
    for (;;) {
        int64_t now = monotonic_ms(), age = now - start;
        if (now >= deadline || (leave_by && now >= leave_by)) break;
        bool news = phone_update(now);
        news |= hue_update(now);
        news |= talk_update(now);
        news |= mail_update(now);
        news |= spotify_update(now);
        news |= media_update(now, asleep || s.closed);
        news |= play_update(now, asleep || s.closed);
        if (os_tick(&s, now) || news) {
            cached = false;
            next_frame = 0;
        }
        bool arrived = notices_news();
        if (arrived && !s.closed) {
            asleep = false;
            last_key = now;
        }
        if (s.closed && (arrived || os_urgent(&s))) {
            // A message, or until a call or an alarm is over.
            if (!cover_ready) {
                if (wake_cover(&cover_state)) { result = 1; break; }
                cover_ready = !cover_state;
                next_frame = 0;
            }
            if (cover_ready) cover_until = now + setting(SET_cover_seconds) * 1000LL;
        }
#ifndef OPENFLIP_NO_SYSTEM_BUS
        if (update_client_update(updates, &os_update)) {
            cached = false;
            next_frame = 0;
        }
        // The service may start later than this screen. Then it reports by itself.
        if (!os_update.known && now >= next_update) {
            ask_update(UPDATE_REFRESH);
            next_update = now + 60000;
        }
#endif
        if (web_update(&s, socket_path, asleep, now)) { cached = false; next_frame = 0; }
#ifdef OPENFLIP_WEB_RAM
        if (web_app_opening() != opening) {
            opening = !opening;
            if (opening) {
                wiki_start = now;
                wiki_frames = 0;
                first_paint_ms = -1;
            } else if (online && web_intent(&s).shown) first_paint_ms = (int)(now - wiki_start);
        }
#endif
        if (!clock_synced && serial >= 0 && now >= next_clock_poll) {
            if (sync_clock(serial, now)) { clock_synced = true; cached = false; next_frame = 0; }
            next_clock_poll = now + 250;
        }
        if (s.page == SPLASH && age >= OS_SPLASH_MS) {
            s.page = HOME;
            os_wake(&s);
#ifdef OPENFLIP_WEB_RAM
            if (wiki_trial && !online) open_trial(&s, socket_path, now);
#endif
            next_frame = 0;
        }
        if (cover_until && now >= cover_until) {
            cover_state = cover_draw(NULL) ? 3 : 2;
#ifdef OPENFLIP_COVER_DRIVER
            // Before the driver gives the light back to the inner panel.
            if (handset_off()) { result = 1; break; }
#endif
            cover_close();
            cover_ready = false;
            cover_until = 0;
            if (handset_off()) { result = 1; break; }
        }
        // The inner screen goes dark when nobody presses a key. A viewfinder, a film
        // and a page that plays keep it on.
        bool busy = s.closed || os_urgent(&s) || page_keeps_lit(&s, asleep) || s.page == CAMERA || s.page == SPLASH || scanner_open(&s) ||
                    (!asleep && play_busy() && play_now()->film);
#ifdef OPENFLIP_WIFI
        busy |= wifi_code_open(&s);
#endif
        bool bright = !asleep && os_bright(&s, now);
        busy |= bright;
        hardware_bright(bright);
        if (busy) last_key = now;
        if (!asleep && now - last_key >= setting(SET_screen_off) * 1000LL) {
            if (handset_off()) { result = 1; break; }
            asleep = true;
        } else if (asleep && busy) {
            asleep = false;
            cached = false;
            next_frame = 0;
        }
        talk_rest(&s, asleep, now);
        // Both screens went dark above, before the phone may sleep.
        bool lit = s.closed ? cover_ready && cover_until : !asleep;
        if (awake >= 0 && (!lit || !os_hardware.connected)) {
            close(awake);
            awake = -1;
        }
        bool visible = !asleep && (!s.closed || (cover_ready && cover_until));
#ifdef OPENFLIP_WIFI
        if ((s.closed || s.call) && s.page == CAMERA) s.page = HOME;
        bool viewfinder = visible && !s.closed && !s.call && s.page == CAMERA;
        if (!viewfinder && camera.state != CAMERA_IDLE) camera_reset();
        bool scanning = visible && !s.closed && !s.call && scanner_open(&s);
        if (!scanning && qr_tool.status != SCAN_IDLE) scan_end(&qr_tool);
        if (scanning && qr_tool.status == SCAN_IDLE) scan_start(&qr_tool);
        bool joining = visible && !s.closed && !os_urgent(&s) && wifi_code_open(&s);
        if (!joining && wifi_code.status != SCAN_IDLE) scan_end(&wifi_code);
        if (joining && wifi_code.status == SCAN_IDLE) scan_start(&wifi_code);
#endif
        bool matrix = visible && os_rains(&s);
        if (!matrix) rain_start = -1;
        else if (rain_start < 0) {
            rain_start = now;
            os_rain_start(now);
            frames = draw_max_ms = 0;
        }
        // A page on its way to where a key sent it. Whatever lies over it ends that.
        bool moves = web_app_glide(visible && web_intent(&s).shown && !(os_noted() && web_app_tall()), now);
        if (moves && now < next_frame && web_app_blit(pixels) && handset_draw(pixels)) { result = 1; break; }
        if (visible && now >= next_frame) {
            int splash_next = s.page == SPLASH ? os_splash((int)age) : 0;
            bool animation = matrix;
            int64_t minute = wall_clock(now) / 60000;
#ifdef OPENFLIP_WIFI
            if (viewfinder) camera_update();
            if (scanning) scan_step(&qr_tool, tool_wifi, &s);
            if (joining) wifi_code_step();
            int page = camera_page(viewfinder, scanning, joining);
#else
            const int page = 0;
#endif
            bool same = cached && minute == last_minute;
            if (animation && same) os_rain(&s, now);
            else if (!page || page != around || !same) live_frame(&s, now); // else only the picture is new
            around = page;
            if (web_app_glide_due() < INT64_MAX) web_app_blit(pixels);
#ifdef OPENFLIP_WIFI
            if (viewfinder && (camera.state == CAMERA_LIVE || camera.state == CAMERA_REVIEW))
                memcpy(pixels + CAMERA_TOP * WIDTH, camera.frame, sizeof camera.frame);
            if (scanning) scan_preview(&qr_tool, pixels);
            if (joining) scan_preview(&wifi_code, pixels);
#endif
            cached = animation || page;
            last_minute = minute;
            if (s.closed) {
                if (cover_draw(pixels)) {
                    cover_close();
                    cover_ready = false;
                    cover_state = 4;
                    cover_until = 0;
                    next_report = 0;
                    if (handset_off()) { result = 1; break; }
                    continue;
                }
                // Count the wake interval from the first completed draw,
                // excluding panel startup. Animation must not extend wake.
                if (cover_state != 1) cover_until = monotonic_ms() + setting(SET_cover_seconds) * 1000LL;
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
            if (animation) next_frame = now + OS_RAIN_MS;
#ifdef OPENFLIP_WIFI
            // The camera says when there's a new picture. Else look by the clock.
            else if (page && camera_running()) next_frame = now + (qr_camera_fd(camera_running()) < 0 ? 66 : 1000);
#endif
            else if (s.page == SPLASH) next_frame = start + splash_next;
            else next_frame = os_next(&s, now); // Otherwise input or data changes redraw.
        }
        // After the picture: the service then looks whether the keys need light.
        if (lit && awake < 0 && os_hardware.connected && now >= next_hold) {
            awake = device_inhibit(os_device, "screen");
            next_hold = now + 5000;
        }
        bool running = os_awake();
        if (running && runs < 0 && os_hardware.connected && now >= next_run_hold) {
            runs = device_inhibit(os_device, "background");
            next_run_hold = now + 5000;
        } else if (runs >= 0 && (!running || !os_hardware.connected)) {
            close(runs);
            runs = -1;
        }
        if (now >= next_report) {
            if (serial < 0 && !lasting) serial = open_monitor();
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
                        web_stop();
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
                    snprintf(diagnostics, sizeof diagnostics, "%s%s\n%s %d %d %u %d %s\n",
                             bms, pair, online ? "OPENFLIP_BROWSER" : "OPENFLIP_WIKI",
                             web.fd >= 0, wiki_frames > 0, wiki_frames, first_paint_ms,
                             web.fd < 0 ? "-" : web.tool ? web.tool->id : "browser");
                } else
#endif
                    p = power_read();
                bool header_changed = p.usb_online != s.power.usb_online || p.status != s.power.status || p.capacity != s.power.capacity ||
                                      p.present != s.power.present;
                bool high = power_above_design(&p);
                bool warning_changed = high != power_above_design(&s.power) ||
                    (high && p.usb_online != s.power.usb_online);
                if (!s.closed && (warning_changed || header_changed)) {
                    cached = false;
                    next_frame = 0;
                }
                s.power = p;
                if (high && web.fd >= 0) {
                    web_stop();
                    web_app_lost(true);
                    os_leave_apps(&s);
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
                max_gap_ms, missed_reports, cover_state, managed, clock_synced, frames, fps10,
                draw_max_ms, compressed_usr, release,
                radio, power, diagnostics, memory, storage[0] ? "OPENFLIP_STORAGE " : "", storage,
                keys, switches, trial || lasting ? TRIAL_REMAINING : duration - (unsigned)(age / 1000));
            if (serial >= 0 && size > 0 && size < (int)sizeof sample && !try_report(serial, sample, size) &&
                missed_reports < REPORT_MAX)
                missed_reports++;
            next_report = now + 2000;
            if (next_power < next_report) next_report = next_power;
        }
        int64_t wake = !visible || next_report < next_frame ? next_report : next_frame;
        if (serial >= 0 && !clock_synced && next_clock_poll < wake) wake = next_clock_poll;
        if (cover_until && cover_until < wake) wake = cover_until;
        int64_t dark = last_key + setting(SET_screen_off) * 1000LL;
        if (!asleep && !busy && dark < wake) wake = dark;
        if (wake > deadline) wake = deadline;
        wake = web_wake(wake);
        int wait;
        struct pollfd peers[HANDSET_SERVICES];
        for (int i = 0; i < HANDSET_SERVICES; ++i) peers[i] = (struct pollfd){ .fd = -1 };
        wait = phone_wait(&peers[0], poll_delay(os_due(now) < wake ? os_due(now) : wake, monotonic_ms()), monotonic_ms());
#ifndef OPENFLIP_NO_SYSTEM_BUS
        wait = update_client_poll(updates, &peers[1], wait);
#endif
        wait = hue_wait(&peers[2], wait, monotonic_ms());
        wait = device_poll(os_device, &peers[3], wait);
        wait = mail_wait(&peers[5], wait, monotonic_ms());
        wait = spotify_wait(&peers[6], wait, monotonic_ms());
        wait = play_wait(&peers[7], wait, monotonic_ms());
        wait = media_wait(&peers[8], wait, monotonic_ms());
        wait = talk_wait(&peers[8 + MEDIA_PEERS], wait, monotonic_ms());
        handset_digit_holds(os_typing(&s));
#ifdef OPENFLIP_WIFI
        peers[4] = (struct pollfd){ .fd = qr_camera_fd(camera_running()), .events = POLLIN };
#endif
        enum handset_key key = handset_poll_with_peers(wait, web.fd, peers, HANDSET_SERVICES);
#ifdef OPENFLIP_WIFI
        if (camera_news()) next_frame = 0;
#endif
        if (key == HS_NONE) {
            if (web.fd < 0) continue;
            enum web_change change = web_read(monotonic_ms());
            if (change == WEB_PAGE && !asleep && !s.closed) {
                if (handset_draw(pixels)) { result = 1; break; }
#ifdef OPENFLIP_WEB_RAM
                ++wiki_frames;
                if (wiki_trial && !online && first_paint_ms < 0 && portal_painted(web_app_page(), WEB_PAGE_H))
                    first_paint_ms = (int)(monotonic_ms() - wiki_start);
#endif
            } else if (change == WEB_SCREEN && !asleep) {
                cached = false;
                next_frame = 0;
            }
            continue;
        }
        if ((key == HS_MEDIA || key == HS_TAP) && !leave_by) {
            // Somebody walks with the phone in a pocket. The screens stay as they are.
            if (handle_key(&s, key, monotonic_ms())) cached = false, next_frame = 0;
            continue;
        }
        last_key = last_press = monotonic_ms();
        if (leave_by) continue;
        if (asleep) {
            // This press only lights the screen. End would otherwise leave an
            // app that the owner can't see.
            asleep = cached = false;
            next_frame = 0;
            handset_digit_holds(false); // Nor does it write when it stays down
            if (key != HS_CLOSED && key != HS_OPENED) continue;
        }
        unsigned *counter = key == HS_CLOSED || key == HS_OPENED ? &switches : &keys;
        if (*counter < UINT_MAX) ++*counter;
        if (s.page == SPLASH) {
            s.page = HOME;
            os_wake(&s);
            next_frame = 0;
        }
        // Between two letters the time of the press counts, not that of a redraw.
        int64_t at = os_typing(&s) && handset_key_ms() > now ? handset_key_ms() : monotonic_ms();
        os_again = handset_key_again();
        os_press = handset_presses();
        bool changed = handle_key(&s, key, at);
        if (os_power) {
            // The service stops all programs in order, this one too. Without it
            // the trial service handles a clean exit, which erases nothing.
            bool asked = os_power == OS_ERASE ? device_factory_reset(os_device) :
                         os_power == OS_RESTART ? device_restart(os_device) : device_power_off(os_device);
            if (!asked) break;
            leave_by = monotonic_ms() + 20000;
            web_stop();
        }
        if (key == HS_OPENED || key == HS_CLOSED) rain_start = -1;
        if (key == HS_OPENED) {
            cover_close();
            next_report = 0;
            cover_state = 0;
            cover_ready = false;
            cover_until = 0;
        }
        if (s.closed && (key == HS_CLOSED || key == HS_VOLUME_UP || key == HS_VOLUME_DOWN || key == HS_SIDE)) {
            if (!cover_ready) {
                if (wake_cover(&cover_state)) { result = 1; break; }
                cover_ready = !cover_state;
            }
            if (cover_ready) {
                cover_until = monotonic_ms() + setting(SET_cover_seconds) * 1000LL;
                changed = true;
            }
            next_report = 0;
        }
        if (changed) {
            cached = false;
            next_frame = 0;
        }
    }
    web_stop();
#ifdef OPENFLIP_WIFI
    camera_reset();
    scan_end(&qr_tool);
    scan_end(&wifi_code);
#endif
    phone_close();
    talk_close();
#ifndef OPENFLIP_NO_SYSTEM_BUS
    update_client_close(updates);
    updates = NULL;
#endif
    if (cover_ready) cover_close();
    handset_draw(NULL);
    handset_close();
    if (awake >= 0) close(awake);
    if (runs >= 0) close(runs);
    device_close(os_device);
    os_device = NULL;
    if (serial >= 0) {
        tcflush(serial, TCOFLUSH);
        close(serial);
    }
    return result;
}

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "Shell test failed: %s\n", #expr); exit(1); } } while (0)
// Only the test program has these, and it runs this too.
void fake_mail_start(void) __attribute__((weak));
void fake_mail_empty(void) __attribute__((weak));
// Plays the host on a real socket: what does it get, and what does it cause?
static int web_peer = -1;
static const char *web_got(void)
{
    static char packet[WEB_URL_MAX];
    ssize_t n = recv(web_peer, packet, sizeof packet - 1, MSG_DONTWAIT);
    packet[n > 0 ? n : 0] = 0;
    return n ? packet : "closed";
}

// The first packet, for this tool?
static bool web_met(const char *id)
{
    const char *hello = web_got();
    size_t n = strlen(id);
    return !strncmp(hello, id, n) && !strcmp(hello + n, setting(SET_web_layouts) ? "\nzEurope/London\nlen" : "\nzEurope/London\nlen\np");
}

static enum web_change web_say(const char *text, int64_t now)
{
    CHECK(send(web_peer, text, strlen(text), MSG_DONTWAIT) == (ssize_t)strlen(text));
    return web_read(now);
}

static uint16_t web_dot(int x, int y) { return (uint16_t)(((unsigned)(x + 1) * 7919u ^ (unsigned)y * 2654435761u) >> 9); }
static enum web_change web_send(const uint16_t *picture, int rows, int64_t now)
{
    for (int top = 0; top < rows; top += WEB_PART_ROWS) {
        int some = rows - top < WEB_PART_ROWS ? rows - top : WEB_PART_ROWS;
        struct web_part part = { .last = top + some == rows, .top = (uint16_t)top };
        struct iovec data[] = { { &part, sizeof part }, { (void *)(picture + top * WEB_WIDTH), (size_t)(some * WEB_WIDTH) * sizeof *picture } };
        CHECK(sendmsg(web_peer, &(struct msghdr){ .msg_iov = data, .msg_iovlen = 2 }, MSG_DONTWAIT) ==
              (ssize_t)(data[0].iov_len + data[1].iov_len));
        if (!part.last) CHECK(web_read(now) == WEB_SAME);
    }
    return web_read(now);
}

static enum web_change web_paint(uint16_t colour, int rows, int64_t now)
{
    static uint16_t picture[WEB_PIXELS];
    for (int i = 0; i < rows * WEB_WIDTH; ++i) picture[i] = colour;
    return web_send(picture, rows, now);
}

// A page that was scrolled this far down
static enum web_change web_scroll(int down, int64_t now)
{
    static uint16_t picture[WEB_PIXELS];
    for (int i = 0; i < WEB_PAGE_H * WEB_WIDTH; ++i) picture[i] = web_dot(i % WEB_WIDTH, i / WEB_WIDTH + down);
    return web_send(picture, WEB_PAGE_H, now);
}

// The host's file for the page, open and beside text y
static enum web_change web_gives(int64_t now)
{
    union { struct cmsghdr head; char room[CMSG_SPACE(sizeof(int))]; } beside = {0};
    int file = open("/dev/null", O_RDONLY);
    beside.head = (struct cmsghdr){ .cmsg_level = SOL_SOCKET, .cmsg_type = SCM_RIGHTS, .cmsg_len = CMSG_LEN(sizeof file) };
    memcpy(CMSG_DATA(&beside.head), &file, sizeof file);
    struct msghdr packet = { .msg_iov = &(struct iovec){ "y", 1 }, .msg_iovlen = 1, .msg_control = &beside, .msg_controllen = sizeof beside };
    CHECK(file >= 0 && sendmsg(web_peer, &packet, MSG_DONTWAIT) == 1);
    close(file);
    return web_read(now);
}

// Files opens what came, over the page.
static bool web_gave(struct phone *s, int64_t now)
{
    media_update(now, false);
    os_next(s, now);
    return os_tick(s, now) && s->app[1] == &web_app;
}

static void check_web(void)
{
    char dir[] = "/tmp/of-web-XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    int listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK, 0), capacity = WEB_FRAME_BYTES;
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s/s", dir);
    CHECK(listener >= 0 && !bind(listener, (struct sockaddr *)&addr, sizeof addr) && !listen(listener, 1));
    const char *path = addr.sun_path;
    char said[192];
#define KEY(k) handle_key(&s, k, now)
#define TICK(ms) web_update(&s, path, false, now += (ms))
#define ACCEPT() do { \
        web_peer = accept(listener, NULL, NULL); \
        CHECK(web_peer >= 0 && !setsockopt(web_peer, SOL_SOCKET, SO_SNDBUF, &capacity, sizeof capacity)); \
    } while (0)

    // The start screen needs no host, and only the id leaves when one starts. Somebody is signed in.
    CHECK(store_save("web-in-uber", &(char){ 1 }, 1));
    struct phone s = { .page = TOOLS, .selection = tool_find("uber") };
    int64_t now = 0;
    CHECK(KEY(HS_OK) && s.page == APP && !web_update(&s, NULL, false, now) && web.fd < 0);
    CHECK(!TICK(1) && web.fd >= 0 && web.tool == tool_at(s.selection)->web);
    ACCEPT();
    CHECK(web_met("uber") && !*web_got());
    CHECK(web_say("r", now) == WEB_SAME && web.ready && !*web_got());
    CHECK(!TICK(1) && web.hidden && (uint8_t)*web_got() == WEB_HIDE);
    // Your trips, the last row, opens one address, with the size and zoom first.
    CHECK(KEY(HS_UP) && KEY(HS_OK) && !strcmp(web_got(), "v" WEB_PAGE_SIZE) && !strcmp(web_got(), "z75"));
    CHECK(!strcmp(web_got(), "ohttps://m.uber.com/go/trips") && !*web_got());
    CHECK(!TICK(1) && (uint8_t)*web_got() == WEB_SHOW);
    CHECK(!KEY(HS_DOWN) && !*web_got());               // nothing to steer yet
    CHECK(web_paint(0x5a5a, WEB_PAGE_H, now) == WEB_SCREEN);
    live_frame(&s, now);
    CHECK(pixels[UI_TOP*UI_W] == 0x5a5a && pixels[UI_W*UI_H - 1] == 0x5a5a && pixels[UI_TOP*UI_W - 1] != 0x5a5a);
    uint16_t bar = pixels[UI_W*(UI_TOP - 2)];
    CHECK(web_paint(0x1234, WEB_PAGE_H, now) == WEB_PAGE);
    CHECK(pixels[UI_TOP*UI_W] == 0x1234 && pixels[UI_W*(UI_TOP - 2)] == bar);
    CHECK(!KEY(HS_DOWN) && *web_got() == HS_DOWN);
    CHECK(!KEY(HS_SIDE) && KEY(HS_TORCH) && s.page == APP && !*web_got()); // the shell keeps this key
    // The volume stays on top of a page that keeps drawing, which doesn't get these keys.
    CHECK(KEY(HS_VOLUME_UP) && !*web_got());
    live_frame(&s, now);
    CHECK(pixels[UI_W*UI_H - 1] != 0x1234 && web_paint(0x1234, WEB_PAGE_H, now) == WEB_SCREEN);
    live_frame(&s, now += 10000);
    CHECK(pixels[UI_W*UI_H - 1] == 0x1234 && web_paint(0x1234, WEB_PAGE_H, now) == WEB_PAGE);
    // A page that moves without a key is there at once. After one it goes there, a picture each 32 ms, without the
    // host. Something else on the screen, or the dark, puts it where it belongs.
    CHECK(web_scroll(0, now) == WEB_PAGE && web_scroll(30, now) == WEB_PAGE && web_wake(now + 9999) == now + 9999);
    for (int end = 0; end < 3; ++end) {
        int top = 30 + end * 100, pictures = 0;
        CHECK(!KEY(HS_DOWN) && *web_got() == HS_DOWN && web_say("s0 100 0 0", now) == WEB_SAME);
        CHECK(web_scroll(top + 100, now += 90) == WEB_SAME && web_wake(now + 9999) == now);
        for (int at = 0; web_wake(now + 9999) < now + 9999 && !(end && pictures == 3); now += 32, ++pictures) {
            CHECK(web_app_glide(true, now) && !web_app_glide(true, now) && web_app_blit(pixels));
            int is = at;
            while (is <= 100 && pixels[UI_TOP*UI_W + 9] != web_dot(9, top + is)) ++is;
            CHECK(is <= 100 && pixels[UI_W*UI_H - 1] == web_dot(WEB_WIDTH - 1, top + is + WEB_PAGE_H - 1) && (is > at || at > 90));
            at = is;
        }
        CHECK(end ? pictures == 3 : pictures > 5 && pictures < 12);
        if (end == 1) CHECK(KEY(HS_RIGHT_SOFT) && !web_app_glide(true, now) && KEY(HS_BACK));
        if (end == 2) CHECK(!web_app_glide(false, now));
        CHECK(web_wake(now + 9999) == now + 9999 && web_app_blit(pixels) && pixels[UI_TOP*UI_W + 9] == web_dot(9, top + 100));
    }
    CHECK(web_paint(0x1234, WEB_PAGE_H, now) == WEB_PAGE);
    // The left softkey goes to the button at the foot of the page.
    CHECK(!KEY(HS_LEFT_SOFT) && *web_got() == HS_LEFT_SOFT && s.page == APP);
    // A page without one sends the key back, and then it's Back.
    CHECK(web_say("k7 40", now) == WEB_SCREEN && s.page == APP && !TICK(1) && (uint8_t)*web_got() == WEB_HIDE);
    CHECK(web_say("k7 40", now) == WEB_SAME && KEY(HS_OK) && !TICK(1) && (uint8_t)*web_got() == WEB_SHOW && !*web_got());
    // Back shows the start screen. The page waits behind its row without a reload.
    CHECK(KEY(HS_BACK) && s.page == APP && !TICK(1) && (uint8_t)*web_got() == WEB_HIDE);
    CHECK(web_paint(0x4321, WEB_PAGE_H, now) == WEB_SAME && pixels[UI_TOP*UI_W] == 0x1234);
    CHECK(KEY(HS_OK) && !TICK(1) && (uint8_t)*web_got() == WEB_SHOW && !*web_got());
    live_frame(&s, now);
    CHECK(pixels[UI_TOP*UI_W] == 0x4321);

    // Typing stays in the phone's editor and reaches the page as keystrokes.
    CHECK(web_say("et 40 60 2 0\nab", now) == WEB_SCREEN && !KEY(HS_RIGHT) && *web_got() == HS_RIGHT);
    CHECK(web_say("et 40 60 2 0\nab", now) == WEB_SCREEN && KEY(HS_OK) && !*web_got() && KEY(HS_DIGIT_2) && !*web_got());
    now += 800;
    CHECK(os_next(&s, now) == now && !strcmp(web_got(), "ta"));
    CHECK(KEY(HS_BACK) && !strcmp(web_got(), "t\b") && KEY(HS_LEFT) && !strcmp(web_got(), "t\x1c"));
    CHECK(KEY(HS_HOLD_5) && !strcmp(web_got(), "t5"));
    CHECK(KEY(HS_HASH) && KEY(HS_DIGIT_3) && !*web_got() && KEY(HS_HASH) && !strcmp(web_got(), "tD"));
    CHECK(KEY(HS_OK) && !strcmp(web_got(), "t\n"));
    CHECK(web_say("et 40 60 0 0\n", now) == WEB_SCREEN && KEY(HS_BACK) && !*web_got());
    CHECK(web_say("e", now) == WEB_SCREEN);
    // Letters that came before the field was known: 2, 2 and, a second later, 2.
    CHECK(!KEY(HS_OK) && *web_got() == HS_OK && !KEY(HS_DIGIT_2) && *web_got() == HS_DIGIT_2);
    CHECK(web_say("k15 0", now) == WEB_SAME && web_say("et 40 60 0 0\n", now += 2000) == WEB_SCREEN);
    CHECK(web_say("k15 1900", now) == WEB_SCREEN && web_say("k15 1700", now) == WEB_SCREEN && !*web_got());
    CHECK(web_say("k15 100", now) == WEB_SCREEN && !strcmp(web_got(), "tb") && !*web_got() && os_typing(&s));
    CHECK(web_say("k5 0", now) == WEB_SAME && web_say("k15", now) == WEB_SAME && web_say("k15 -1", now) == WEB_SAME);
    CHECK(KEY(HS_RIGHT_SOFT) && KEY(HS_RIGHT_SOFT) && !strcmp(web_got(), "t\b") && KEY(HS_LEFT_SOFT));
    CHECK(web_say("e", now) == WEB_SCREEN);
    // One press for each letter. The page gets the word once it is settled.
    setting_set(SET_predict, 1);
    CHECK(web_say("eT 40 60 0 0\n", now += 500) == WEB_SCREEN && KEY(HS_OK) && KEY(HS_DIGIT_4) && KEY(HS_DIGIT_6) && KEY(HS_DIGIT_6) && KEY(HS_DIGIT_3));
    web_say("eT 40 60 0 0\n", now += 5000);
    CHECK(!*web_got() && KEY(HS_DOWN) && KEY(HS_UP) && !*web_got() && KEY(HS_DIGIT_0) && !strcmp(web_got(), "tGood "));
    CHECK(KEY(HS_DIGIT_4) && KEY(HS_DIGIT_6) && KEY(HS_LEFT_SOFT) && !strcmp(web_got(), "tin") && web_say("e", now) == WEB_SCREEN);
    CHECK(web_say("et 40 60 0 0\n", now += 500) == WEB_SCREEN && KEY(HS_OK) && KEY(HS_DIGIT_4) && KEY(HS_DOWN) && !strcmp(web_got(), "tg") && *web_got() == HS_DOWN);
    web_say("e", now);
    setting_set(SET_predict, 0);
    // OK on a thing that turns out to be a field, or opens one, starts writing there.
    CHECK(!KEY(HS_OK) && *web_got() == HS_OK && web_say("et 40 60 0 0\n", now += 1500) == WEB_SCREEN && !web_app_tall());
    CHECK(KEY(HS_LEFT_SOFT) && web_say("e", now) == WEB_SCREEN && !KEY(HS_DOWN) && *web_got() == HS_DOWN);
    CHECK(web_say("et 40 60 0 0\n", now += 1500) == WEB_SCREEN && web_app_tall() && web_say("e", now) == WEB_SCREEN);
    // A number takes every press at once. The symbols hold the point and plus.
    CHECK(web_say("en 40 60 0 0\n", now += 500) == WEB_SCREEN && KEY(HS_OK) && !os_typing(&s));
    CHECK(KEY(HS_DIGIT_2) && !strcmp(web_got(), "t2") && KEY(HS_DIGIT_2) && !strcmp(web_got(), "t2"));
    // It stays one when the page writes the number in its own way.
    CHECK(web_say("en 40 60 4 0\n+2 2", now += 2000) == WEB_SCREEN && !*web_got());
    CHECK(KEY(HS_DIGIT_7) && !strcmp(web_got(), "t7"));
    CHECK(KEY(HS_STAR) && KEY(HS_OK) && !strcmp(web_got(), "t.") && KEY(HS_LEFT_SOFT));
    CHECK(web_say("e", now) == WEB_SCREEN);

    // A list, a question and a link to another site.
    CHECK(web_say("qo1\n One\n-Two\n Three", now) == WEB_SCREEN && !KEY(HS_OK));
    CHECK(KEY(HS_DIGIT_8) && KEY(HS_DIGIT_8) && KEY(HS_OK) && !strcmp(web_got(), "a2"));
    CHECK(web_say("qcSure?", now) == WEB_SCREEN && KEY(HS_LEFT_SOFT) && !strcmp(web_got(), "a-1"));
    CHECK(web_say("qlhttps://example.com/x", now) == WEB_SCREEN && KEY(HS_OK) && !strcmp(web_got(), "a-1"));
    CHECK(!TICK(1) && web.fd < 0 && !strcmp(web_got(), "closed"));
    close(web_peer);
    CHECK(!TICK(200) && web.fd >= 0);
    ACCEPT();
    CHECK(web_met("browser") && web_say("r", now) == WEB_SAME);
    CHECK(*web_got() == 'v' && *web_got() == 'z' && !strcmp(web_got(), "ohttps://example.com/x"));
    // Without the styles for sites it's another host, and the same page comes again.
    for (int on = 0; on <= 1; ++on) {
        setting_set(SET_web_layouts, on);
        CHECK(TICK(1) && web.fd < 0);
        close(web_peer);
        CHECK(!TICK(200) && web.fd >= 0);
        ACCEPT();
        CHECK(web_met("browser") && web_say("r", now) == WEB_SAME);
        CHECK(*web_got() == 'v' && *web_got() == 'z' && !strcmp(web_got(), "ohttps://example.com/x"));
    }
    // Back at the start of its history returns to the tool it came from.
    CHECK(KEY(HS_BACK) && !TICK(1) && web.fd < 0);
    close(web_peer);

    // A host that is still leaving refuses. Try again, then say so.
    CHECK(!TICK(200) && web.fd >= 0);
    for (int i = 0; i < WEB_TRIES; ++i) {
        ACCEPT();
        close(web_peer);
        CHECK(web.fd >= 0 && web_read(now) == WEB_SAME && web.fd < 0);
        CHECK(!TICK((200 << i) - 1) && web.fd < 0);
        if (!TICK(1) && web.fd < 0) break;
    }
    web_stop();

    // Maps starts where the phone is. If the phone finds out later, it starts
    // again, unless somebody uses the map already.
    struct device_position place = { .latitude = 53.4794, .longitude = -2.2453, .accuracy = 30, .time = 1798761600 };
    clock_show(0, place.time * 1000);
    if (fake_device_place) {
        fake_device_place(NULL);
        s = (struct phone){ .page = TOOLS, .selection = tool_find("maps") };
        CHECK(KEY(HS_OK) && !TICK(1) && web.fd >= 0);
        ACCEPT();
        CHECK(web_met("maps") && web_say("r", now) == WEB_SAME && *web_got() == 'v' && *web_got() == 'z');
        CHECK(!strcmp(web_got(), "ohttps://www.openstreetmap.org/") && os_next(&s, now) && !*web_got());
        fake_device_place(&place);
        CHECK(os_next(&s, now += 30000) && !strcmp(web_got(), "g53.479400 -2.245300 30"));
        CHECK(*web_got() == 'v' && *web_got() == 'z');
        CHECK(!strcmp(web_got(), "ohttps://www.openstreetmap.org/?mlat=53.479400&mlon=-2.245300#map=16/53.479400/-2.245300") && !*web_got());
        CHECK(web_paint(1, WEB_SHORT_H, now) == WEB_SCREEN);
        // A few steps are no news. A street further is, and never moves the map.
        place.latitude += 0.00005;
        fake_device_place(&place);
        CHECK(os_next(&s, now += 30000) && !*web_got());
        place.latitude += 0.01;
        fake_device_place(&place);
        CHECK(!KEY(HS_DIGIT_4) && *web_got() == HS_DIGIT_4);
        CHECK(os_next(&s, now += 30000) && *web_got() == 'g' && !*web_got());
        place.time -= 300;
        place.latitude += 0.01;
        fake_device_place(&place);
        CHECK(os_next(&s, now += 30000) && !*web_got());
        // # zooms what the page can't zoom itself.
        CHECK(!KEY(HS_HASH) && *web_got() == HS_HASH);
        snprintf(said, sizeof said, "k%d 0", HS_HASH);
        CHECK(web_say(said, now) == WEB_SAME && !strcmp(web_got(), "z85"));
        // The bar: both softkeys zoom, and OK is the start screen. Beside a list of
        // steps OK opens one, and the right softkey is the menu.
        CHECK(!KEY(HS_LEFT_SOFT) && *web_got() == HS_STAR && !KEY(HS_RIGHT_SOFT) && *web_got() == HS_HASH);
        CHECK(web_say("b0", now) == WEB_SCREEN && !KEY(HS_OK) && *web_got() == HS_OK);
        CHECK(KEY(HS_RIGHT_SOFT) && KEY(HS_BACK) && !*web_got() && web_say("b1", now) == WEB_SCREEN);
        // Back from there returns to the map, if that is where it was opened.
        CHECK(KEY(HS_OK) && web_intent(&s).open && !web_intent(&s).shown && KEY(HS_BACK) && web_intent(&s).shown && !*web_got());
        // A letter there looks for a place, and its page shows the way from here.
        if (fake_find) {
            CHECK(KEY(HS_OK) && KEY(HS_DIGIT_9) && KEY(HS_OK) && os_next(&s, now) == now + 200 && os_next(&s, now + 200) == now + 200);
            CHECK(KEY(HS_OK) && KEY(HS_DOWN) && !*web_got() && KEY(HS_OK) && web_intent(&s).shown);
            snprintf(said, sizeof said, "ohttps://www.openstreetmap.org/directions?engine=fossgis_osrm_foot&route=%.6f,%.6f;51.508039,-0.128069",
                     place.latitude, place.longitude);
            CHECK(*web_got() == 'v' && *web_got() == 'z' && !strcmp(web_got(), said) && web_paint(1, WEB_SHORT_H, now) == WEB_SCREEN);
            // Back shows the start screen with that place, which Uber can go to as well.
            CHECK(KEY(HS_BACK) && s.page == APP && KEY(HS_OK) && KEY(HS_UP) && KEY(HS_OK) && !TICK(1) && web.fd < 0);
            while (strcmp(web_got(), "closed")) {}
            close(web_peer);
            CHECK(!TICK(200) && web.fd >= 0);
            ACCEPT();
            CHECK(web_met("uber") && web_say("r", now) == WEB_SAME && !*web_got());
            // It shows where from and where to, and has the rides come meanwhile. Here it's the other way round.
            CHECK(KEY(HS_RIGHT_SOFT) && !web_intent(&s).shown);
            os_next(&s, now += 30);
            os_next(&s, now += 600);
            const char *to;
            CHECK(*web_got() == 'v' && *web_got() == 'z' && !strncmp(to = web_got(), "whttps://m.uber.com/go/product-selection?pickup=%7B%22addressLine1%22%3A%22Trafalgar%20Square%2C%20London%22", 105));
            CHECK(KEY(HS_RIGHT_SOFT) && os_next(&s, now) && !*web_got());
            os_next(&s, now += 600);
            CHECK(*web_got() == 'v' && *web_got() == 'z' && strstr(to = web_got(), "drop%5B0%5D=%7B%22addressLine1%22%3A%22Trafalgar%20Square%2C%20London"));
            snprintf(said, sizeof said, "%s", to + 1);
            CHECK(KEY(HS_OK) && *web_got() == 'v' && *web_got() == 'z' && *(to = web_got()) == 'o' && !strncmp(to + 1, said, strlen(said)) && web_intent(&s).shown);
            // No rides come. Try again, or Back to change something. What the site says goes before the phone's words.
            CHECK(web_paint(1, WEB_PAGE_H, now) == WEB_SCREEN && web_say("n1No rides\nTry later", now) == WEB_SCREEN && KEY(HS_OK) && !strcmp(web_got(), "dreload"));
            CHECK(web_say("n1", now) == WEB_SCREEN && web_say("n0", now) == WEB_SCREEN && web_say("n1", now) == WEB_SCREEN && KEY(HS_BACK) && !web_intent(&s).shown);
            CHECK(KEY(HS_OK) && *web_got() == 'v' && *web_got() == 'z' && *web_got() == 'o' && web_paint(1, WEB_PAGE_H, now) == WEB_SCREEN);
            // With rides on it the page is still there after a look at the places.
            CHECK(KEY(HS_BACK) && KEY(HS_OK) && web_intent(&s).shown && !*web_got());
            CHECK(web_say("i0", now) == WEB_SAME);      // and isn't any more
            CHECK(KEY(HS_BACK) && KEY(HS_BACK) && web_intent(&s).tool == tool_at(tool_find("maps"))->web);
            spots_forget();
        }
        web_stop();
        close(web_peer);

        // Nobody is signed in to Uber. So that is the first row, its page opens out of sight while
        // somebody looks, and the site goes on from there to whatever they choose.
        #define UBER_IN "https://m.uber.com/go/login-redirect/?previousPathname=%2Fgo"
        place.time += 300;
        fake_device_place(&place);
        s = (struct phone){ .page = TOOLS, .selection = tool_find("uber") };
        CHECK(!TICK(200) && KEY(HS_OK) && !TICK(1) && web.fd >= 0);
        ACCEPT();
        CHECK(web_met("uber") && web_say("r", now) == WEB_SAME && os_next(&s, now) && !*web_got());
        os_next(&s, now += 600);
        CHECK(*web_got() == 'v' && *web_got() == 'z' && !strcmp(web_got(), "w" UBER_IN) && !web_intent(&s).shown);
        CHECK(KEY(HS_DOWN) && os_next(&s, now += 600) && !*web_got() && KEY(HS_UP) && KEY(HS_OK) && web_intent(&s).shown);
        CHECK(*web_got() == 'v' && *web_got() == 'z' && !strcmp(web_got(), "o" UBER_IN));
        // The site may check the browser first. A clock shows that it goes on, and Back doesn't end it.
        CHECK(web_say("c1", now) == WEB_SCREEN && web_paint(1, WEB_PAGE_H, now) == WEB_SCREEN && os_next(&s, now) == now + 1000 && *web_got() == 'g');
        CHECK(web_say("c1", now) == WEB_SAME);      // each page of a check says so
        CHECK(web_say("h1", now) == WEB_SCREEN && KEY(HS_BACK) && web_intent(&s).open && !web_intent(&s).shown && KEY(HS_OK) && web_intent(&s).shown && !*web_got());
        CHECK(web_say("h0", now) == WEB_SCREEN && web_say("c0", now) == WEB_SCREEN && os_next(&s, now) != now + 1000 && web_say("c0", now) == WEB_SAME);
        // Once somebody is, the row is gone, and the page that finds rides is the early one.
        CHECK(KEY(HS_BACK) && web_say("i0", now) == WEB_SAME && web_say("i1", now) == WEB_SCREEN && web_say("i1", now) == WEB_SAME);
        web_stop();
        close(web_peer);
        s = (struct phone){ .page = TOOLS, .selection = tool_find("uber") };
        web_app_choose(NULL);
        CHECK(!TICK(200) && KEY(HS_OK) && !TICK(1) && web.fd >= 0);
        ACCEPT();
        CHECK(web_met("uber") && web_say("r", now) == WEB_SAME && os_next(&s, now) && !*web_got());
        os_next(&s, now += 600);
        CHECK(*web_got() == 'v' && *web_got() == 'z' && !strcmp(web_got(), "whttps://m.uber.com/go/home") && os_next(&s, now += 600) && !*web_got());
        // The last row opens what it says.
        CHECK(KEY(HS_UP) && os_next(&s, now) && !*web_got());
        os_next(&s, now += 600);
        CHECK(*web_got() == 'v' && *web_got() == 'z' && !strcmp(web_got(), "whttps://m.uber.com/go/trips"));
        CHECK(KEY(HS_OK) && *web_got() == 'v' && *web_got() == 'z' && !strcmp(web_got(), "ohttps://m.uber.com/go/trips"));
        CHECK(web_say("i0", now) == WEB_SAME);
        web_stop();
        close(web_peer);

        // YouTube finds films for anybody, and what was looked for last comes back. Its own lists need an
        // account, so there is one row to sign in with in their place.
        s = (struct phone){ .page = TOOLS, .selection = tool_find("youtube") };
        CHECK(!TICK(200) && KEY(HS_OK) && !TICK(1) && web.fd >= 0);
        ACCEPT();
        CHECK(web_met("youtube") && web_say("r", now) == WEB_SAME && os_next(&s, now) && !*web_got());
        os_next(&s, now += 600);
        CHECK(*web_got() == 'v' && *web_got() == 'z' && !strcmp(web_got(), "whttps://m.youtube.com/"));
        CHECK(KEY(HS_DIGIT_2) && KEY(HS_RIGHT) && KEY(HS_DIGIT_0) && KEY(HS_DIGIT_3) && KEY(HS_OK) && web_intent(&s).shown);
        CHECK(*web_got() == 'v' && *web_got() == 'z' && !strcmp(web_got(), "ohttps://m.youtube.com/results?search_query=a%20d"));
        CHECK(web_paint(1, WEB_PAGE_H, now) == WEB_SCREEN && web_say("i0", now) == WEB_SAME && KEY(HS_BACK) && web_intent(&s).open);
        CHECK(KEY(HS_OK) && *web_got() == 'v' && *web_got() == 'z' && !strcmp(web_got(), "ohttps://m.youtube.com/results?search_query=a%20d"));
        CHECK(web_paint(1, WEB_PAGE_H, now) == WEB_SCREEN && KEY(HS_BACK) && KEY(HS_UP) && KEY(HS_UP) && KEY(HS_OK));
        CHECK(*web_got() == 'v' && *web_got() == 'z' && !strncmp(web_got(), "ohttps://accounts.google.com/ServiceLogin?", 42));
        CHECK(web_paint(1, WEB_PAGE_H, now) == WEB_SCREEN && web_say("i1", now) == WEB_SAME && KEY(HS_BACK) && KEY(HS_OK));
        CHECK(*web_got() == 'v' && *web_got() == 'z' && !strcmp(web_got(), "ohttps://m.youtube.com/feed/subscriptions"));
        web_stop();
        close(web_peer);

        // A question to Claude isn't offered again, and one that an address can't hold stays in the field.
        s = (struct phone){ .page = TOOLS, .selection = tool_find("claude") };
        CHECK(!TICK(200) && KEY(HS_OK) && !TICK(1) && web.fd >= 0);
        ACCEPT();
        CHECK(web_met("claude") && web_say("r", now) == WEB_SAME && os_next(&s, now) && !*web_got());
        CHECK(KEY(HS_OK) && KEY(HS_DIGIT_2));
        for (int i = 0; i < 700; ++i) CHECK(KEY(HS_RIGHT) && KEY(HS_DIGIT_0));
        CHECK(KEY(HS_DIGIT_3) && KEY(HS_OK) && !*web_got());
        for (int i = 0; i < 700; ++i) CHECK(KEY(HS_BACK));
        CHECK(KEY(HS_DIGIT_3) && KEY(HS_OK));
        CHECK(*web_got() == 'v' && *web_got() == 'z' && !strcmp(web_got(), "ohttps://claude.ai/new?q=a%20d"));
        CHECK(web_paint(1, WEB_PAGE_H, now) == WEB_SCREEN && KEY(HS_BACK) && KEY(HS_DOWN) && KEY(HS_OK));
        CHECK(*web_got() == 'v' && *web_got() == 'z' && !strcmp(web_got(), "ohttps://claude.ai/recents"));
        web_stop();
        close(web_peer);
    }

    // A journey from the phone's own form is an address for the ticket site.
    trains_forget();
    s = (struct phone){ .page = TOOLS, .selection = tool_find("trains") };
    CHECK(KEY(HS_OK) && s.page == APP && KEY(HS_DIGIT_5) && KEY(HS_DIGIT_3) && KEY(HS_DIGIT_3) && KEY(HS_DIGIT_3) && KEY(HS_DIGIT_7) && KEY(HS_OK));
    CHECK(KEY(HS_DIGIT_9) && KEY(HS_DIGIT_7) && KEY(HS_DIGIT_5) && KEY(HS_OK) && KEY(HS_OK) && !TICK(1) && web.fd >= 0);
    ACCEPT();
    CHECK(web_met("trains") && web_say("r", now) == WEB_SAME && *web_got() == 'v' && *web_got() == 'z');
    const char *results = web_got();
    CHECK(!strncmp(results, "ohttps://ticket.southernrailway.com/journeys-list/YRK/LDS/2027-01-01T", 69) && !strcmp(results + 76, "//1//"));
    web_say("p100", now);
    CHECK(web_paint(1, WEB_PAGE_H, now) == WEB_SCREEN && !*web_got());
    // A slider on a page for paying asks for the pointer. That moves further the longer an arrow is held, holds on, and
    // goes with the page.
    CHECK(web_say("d300 20", now) == WEB_SAME && web_say("d30 120", now) == WEB_SCREEN && !strcmp(web_got(), "im 30 120") && !web_app_tall());
    CHECK(KEY(HS_LEFT_SOFT) && !strcmp(web_got(), "ip 30 120"));
    live_frame(&s, now);
    CHECK(KEY(HS_RIGHT) && !strcmp(web_got(), "im 32 120") && KEY(HS_RIGHT) && !strcmp(web_got(), "im 36 120"));
    now += 1000;
    CHECK(KEY(HS_RIGHT) && !strcmp(web_got(), "im 38 120") && KEY(HS_LEFT_SOFT) && !strcmp(web_got(), "ir 38 120"));
    CHECK(KEY(HS_OK) && !strcmp(web_got(), "ip 38 120") && !strcmp(web_got(), "ir 38 120"));
    CHECK(web_say("p10", now) == WEB_SCREEN && !strcmp(web_got(), "il 38 120") && web_app_tall());
    web_say("p100", now);
    // An empty field for an address by email starts with the last one. Writing there at once replaces it.
    store_save("email", "ann@example.org", 15);
    CHECK(web_say("em 40 60 0 0\n", now += 5000) == WEB_SCREEN && !*web_got() && KEY(HS_OK) && !strcmp(web_got(), "tann@example.org"));
    CHECK(KEY(HS_RIGHT_SOFT) && !strcmp(web_got(), "t\b") && KEY(HS_OK) && !strcmp(web_got(), "t\n"));
    CHECK(store_load("email", said, sizeof said) == 14 && !memcmp(said, "ann@example.or", 14));
    CHECK(web_say("e", now) == WEB_SCREEN && web_say("em 40 60 0 0\n", now += 5000) == WEB_SCREEN && KEY(HS_HOLD_5) && !strcmp(web_got(), "t5"));
    // Before the first one it's the one in Mail.
    store_save("email", "", 0);
    if (fake_mail_start) {
        fake_mail_start();
        CHECK(web_say("e", now) == WEB_SCREEN && web_say("em 40 60 0 0\n", now += 5000) == WEB_SCREEN && KEY(HS_OK) && !strcmp(web_got(), "talex@example.com"));
        fake_mail_empty();
    }
    web_stop();
    close(web_peer);

    // In Browser a page says its title, and its address for a password. Only a
    // site that may know the place hears of it.
    char site[40];
    place.time += 300;
    if (fake_device_place) fake_device_place(&place);
    web_app_choose(NULL);
    s = (struct phone){ .page = TOOLS, .selection = tool_find("browser") };
    CHECK(KEY(HS_OK) && s.page == APP);
    web_app_start("https://login.example.org/in");
    CHECK(!TICK(1) && web.fd >= 0);
    ACCEPT();
    CHECK(web_met("browser") && web_say("r", now) == WEB_SAME);
    CHECK(*web_got() == 'v' && *web_got() == 'z' && *web_got() == 'o' && !strcmp(web_app_heading(site), "login.example.org"));
    CHECK(web_say("u00\nhttps://login.example.org/in\nYour Bank", now) == WEB_SCREEN);
    CHECK(!strcmp(web_app_heading(site), "Your Bank") && web_paint(1, WEB_PAGE_H, now) == WEB_SCREEN);
    CHECK(web_say("es 40 60 0 0\n", now) == WEB_SCREEN && !strcmp(web_app_heading(site), "login.example.org"));
    CHECK(web_say("e", now) == WEB_SCREEN && !strcmp(web_app_heading(site), "Your Bank"));
    // A page here can open a field for an address by itself after any OK. It gets none, and none is kept.
    store_save("email", "ann@example.org", 15);
    if (fake_mail_start) fake_mail_start();
    CHECK(!KEY(HS_OK) && *web_got() == HS_OK && web_say("em 40 60 0 0\n", now += 300) == WEB_SCREEN && !*web_got());
    store_save("email", "", 0);
    CHECK(web_say("e", now) == WEB_SCREEN && !KEY(HS_OK) && *web_got() == HS_OK && web_say("em 40 60 0 0\n", now += 300) == WEB_SCREEN && !*web_got());
    CHECK(web_say("em 40 60 15 0\nann@example.org", now) == WEB_SCREEN && KEY(HS_OK) && !strcmp(web_got(), "t\n"));
    CHECK(web_say("e", now) == WEB_SCREEN && store_load("email", said, sizeof said) == 0);
    if (fake_mail_empty) fake_mail_empty();
    CHECK(os_next(&s, now += 30000) && !*web_got());
    CHECK(web_say("qp", now) == WEB_SCREEN && KEY(HS_LEFT_SOFT) && !strcmp(web_got(), "a-1"));
    CHECK(os_next(&s, now += 30000) && !*web_got());
    CHECK(web_say("qp", now) == WEB_SCREEN && KEY(HS_OK) && !strcmp(web_got(), "a0"));
    if (fake_device_place) {
        CHECK(os_next(&s, now += 30000) && *web_got() == 'g' && !*web_got());
        fake_device_place(NULL);
    }
    clock_show(0, 0);
    // Back ends a page that hangs, if the host says so or if nothing happens.
    CHECK(web_say("h1", now) == WEB_SCREEN && web_say("h0", now) == WEB_SCREEN);
    CHECK(web_say("u10\nhttps://login.example.org/2\nYour Bank", now) == WEB_SAME && KEY(HS_BACK) && !strcmp(web_got(), "dback"));
    now += 400;
    CHECK(KEY(HS_BACK) && !strcmp(web_got(), "dback") && web_say("p10", now) == WEB_SCREEN);
    CHECK(KEY(HS_BACK) && !strcmp(web_got(), "dback"));
    now += 800;
    CHECK(KEY(HS_BACK) && s.page == APP && !TICK(1) && web.fd < 0);
    close(web_peer);
    // A file of the page: the question, how much is there, and then Files opens it over the page.
    web_app_start("https://example.org/");
    CHECK(!TICK(200) && web.fd >= 0);
    ACCEPT();
    CHECK(web_met("browser") && web_say("r", now) == WEB_SAME && web_paint(1, WEB_PAGE_H, now) == WEB_SCREEN);
    while (*web_got()) {}
    CHECK(web_say("qd2500000 application/pdf\n../Time\u202etable 2027\nhttps://www.example.org/", now) == WEB_SCREEN);
    CHECK(KEY(HS_BACK) && !strcmp(web_got(), "a-1") && !web_intent(&s).stays && web_gives(now) == WEB_SAME);
    CHECK(web_say("g10 2500", now) == WEB_SAME && web_say("qd2500000 application/pdf\nTimetable 2027\nhttps://www.example.org/", now) == WEB_SCREEN);
    CHECK(KEY(HS_OK) && !strcmp(web_got(), "a0") && web_say("g1100 2500", now) == WEB_SCREEN);
    // The page's own question comes first. It goes on with the lid closed, and nothing else lets the phone sleep.
    CHECK(web_say("qaHello", now) == WEB_SCREEN && KEY(HS_OK) && !strcmp(web_got(), "a0") && web_paint(2, WEB_PAGE_H, now) == WEB_SAME);
    CHECK(KEY(HS_CLOSED) && !TICK(1) && (uint8_t)*web_got() == WEB_HIDE && !TICK(WEB_PAUSE_MS * 2) && web.fd >= 0 && web_intent(&s).stays && os_awake());
    CHECK(web_gives(now) == WEB_SCREEN && !web_intent(&s).stays && !os_awake() && KEY(HS_OPENED) && !TICK(1) && (uint8_t)*web_got() == WEB_SHOW);
    CHECK(web_gave(&s, now += 1000));
    const char *opened;
    media_adopted(&opened);
    CHECK(s.app[0] != &web_app && s.app[1] == &web_app && !strcmp(strrchr(opened, '/'), "/Timetable 2027.pdf"));
    CHECK(KEY(HS_BACK) && s.app[0] == &web_app && web_intent(&s).shown && !*web_got());
    // Cancel tells the host, and a file that was already on its way is nobody's.
    CHECK(web_say("qd0 text/csv\nlist\nhttps://example.org/", now) == WEB_SCREEN && KEY(HS_OK) && !strcmp(web_got(), "a0"));
    CHECK(web_say("g300 0", now) == WEB_SCREEN && KEY(HS_LEFT_SOFT) && !strcmp(web_got(), "dnofile") && web_gives(now) == WEB_SAME);
    CHECK(web_say("qd0 \nsetup.exe\nhttps://example.org/", now) == WEB_SCREEN && !strcmp(web_got(), "a-1") && !KEY(HS_OK) && KEY(HS_BACK));
    CHECK(web_say("qd0 \nno ending\nhttps://example.org/", now) == WEB_SCREEN && KEY(HS_OK) && !strcmp(web_got(), "a0"));
    CHECK(web_say("g-1", now) == WEB_SCREEN && !KEY(HS_OK) && !web_intent(&s).stays);
    CHECK(KEY(HS_BACK) && web_say("g-2", now) == WEB_SCREEN);
    CHECK(KEY(HS_BACK) && s.page == APP && !*web_got());
    // A file beside anything else ends the connection, and so does text y without one.
    CHECK(web_say("y", now) == WEB_SCREEN && web.fd < 0);
    web_stop();
    close(web_peer);
    // An address that was a file all along leaves no page behind.
    web_app_start("https://example.org/a.pdf");
    CHECK(!TICK(WEB_AGAIN_MS) && web.fd >= 0);
    ACCEPT();
    CHECK(web_met("browser") && web_say("r", now) == WEB_SAME);
    while (*web_got()) {}
    CHECK(web_say("qd0 application/pdf\na.pdf\nhttps://example.org/", now) == WEB_SCREEN && KEY(HS_OK) && !strcmp(web_got(), "a0"));
    CHECK(web_gives(now) == WEB_SCREEN);
    CHECK(web_gave(&s, now += 1000));
    CHECK(s.app[1] == &web_app && KEY(HS_BACK) && s.app[0] == &web_app && !web_intent(&s).shown);
    web_stop();
    close(web_peer);
    // A host that can block ads adds a row for this site to the page's menu.
    web_app_start("https://example.org/");
    CHECK(!TICK(200) && web.fd >= 0);
    ACCEPT();
    CHECK(web_met("browser") && web_say("r", now) == WEB_SAME && web_say("j1", now) == WEB_SAME &&
          web_paint(1, WEB_PAGE_H, now) == WEB_SCREEN);
    while (*web_got()) {}
    // The pointer makes way for a code or a film that fills the screen, and Back then gives the page back.
    CHECK(web_say("d30 120", now) == WEB_SCREEN && !strcmp(web_got(), "im 30 120") && web_say("f1", now) == WEB_SCREEN && !strcmp(web_got(), "il 30 120"));
    CHECK(!strcmp(web_got(), "v240x320") && KEY(HS_BACK) && !strcmp(web_got(), "dwindow") && !strcmp(web_got(), "v240x292") && web_say("f0", now) == WEB_SCREEN);
    CHECK(!*web_got() && web_paint(1, WEB_PAGE_H, now) == WEB_PAGE);
    // It stays behind with its page when another one opens.
    CHECK(web_say("d30 120", now) == WEB_SCREEN && !strcmp(web_got(), "im 30 120") && KEY(HS_LEFT_SOFT) && !strcmp(web_got(), "ip 30 120"));
    web_app_start("https://example.org/2");
    CHECK(!strcmp(web_got(), "ir 30 120") && !strcmp(web_got(), "il 30 120") && !TICK(200));
    while (*web_got()) {}
    CHECK(web_paint(1, WEB_PAGE_H, now) == WEB_SCREEN && !KEY(HS_RIGHT) && *web_got() == HS_RIGHT && !*web_got());
    CHECK(KEY(HS_RIGHT_SOFT) && KEY(HS_UP) && KEY(HS_UP) && KEY(HS_UP) && KEY(HS_UP) && KEY(HS_OK) && !strcmp(web_got(), "j0"));
    // A film on the page adds its rows at the top. One that starts or ends while the
    // menu is open doesn't move what is chosen.
    // The first one says for a moment which key makes it larger.
    CHECK(web_say("v1", now) == WEB_SCREEN && os_next(&s, now) <= now + 4000);
    live_frame(&s, now);
    now += 4000;
    CHECK(os_next(&s, now) == now && web_say("v2", now) == WEB_SAME);
    CHECK(KEY(HS_LEFT_SOFT) && !strcmp(web_got(), "dfilm") && KEY(HS_RIGHT_SOFT) && KEY(HS_OK) && !strcmp(web_got(), "dfilm"));
    CHECK(web_say("f1", now) == WEB_SCREEN && !strcmp(web_got(), "v240x320") && web_paint(1, WEB_HEIGHT, now) == WEB_PAGE);
    CHECK(KEY(HS_RIGHT_SOFT) && KEY(HS_OK) && !strcmp(web_got(), "dsubtitles") && web_say("v3", now) == WEB_SAME);
    CHECK(KEY(HS_BACK) && !strcmp(web_got(), "dwindow") && !strcmp(web_got(), "v240x292"));
    CHECK(web_say("f0", now) == WEB_SCREEN && web_say("f2", now) == WEB_SCREEN && !strcmp(web_got(), "v" WEB_TURNED_SIZE));
    CHECK(KEY(HS_BACK) && !strcmp(web_got(), "dwindow") && !strcmp(web_got(), "v240x292"));
    CHECK(web_say("v0", now) == WEB_SAME && web_paint(2, WEB_PAGE_H, now) == WEB_PAGE);
    CHECK(KEY(HS_RIGHT_SOFT) && KEY(HS_UP) && KEY(HS_UP) && KEY(HS_UP) && KEY(HS_UP));
    CHECK(web_say("v1", now) == WEB_SCREEN && KEY(HS_OK) && !strcmp(web_got(), "j1") && !*web_got());
    web_stop();
    close(web_peer);
    for (int menu = 0; menu < 2; ++menu) {
        web_app_start("https://example.org/");
        CHECK(!TICK(200) && web.fd >= 0);
        ACCEPT();
        CHECK(web_met("browser") && web_say("r", now) == WEB_SAME && web_paint(1, WEB_PAGE_H, now) == WEB_SCREEN);
        if (menu) CHECK(KEY(HS_RIGHT_SOFT) && KEY(HS_UP) && KEY(HS_OK) && s.page == TOOLS);
        else CHECK(web_say("h1", now) == WEB_SCREEN && KEY(HS_BACK) && s.page == APP);
        CHECK(!TICK(1) && web.fd < 0);
        close(web_peer);
    }
    web_stop();

    // A call, the lid and the lock only hide a page, for a while.
    s = (struct phone){ .page = TOOLS, .selection = tool_find("maps") };
    CHECK(KEY(HS_OK) && !TICK(1) && web.fd >= 0);    // straight to the map
    ACCEPT();
    CHECK(web_say("r", now) == WEB_SAME && web_paint(1, WEB_SHORT_H, now) == WEB_SCREEN);
    while (*web_got()) {}
    os_ring(&s);
    CHECK(!TICK(1) && web.hidden && (uint8_t)*web_got() == WEB_HIDE);
    os_hang_up(&s);
    CHECK(!TICK(1) && !web.hidden && (uint8_t)*web_got() == WEB_SHOW);
    CHECK(KEY(HS_CLOSED) && !TICK(1) && web.hidden && !TICK(WEB_PAUSE_MS - 1) && web.fd >= 0);
    CHECK(TICK(1) && web.fd < 0 && !TICK(1000) && web.fd < 0);
    close(web_peer);
    // It waits for the owner, and doesn't light the screen to load again.
    CHECK(web_app_awake() && !page_keeps_lit(&s, true));
    // Opening the lid loads the same page again.
    CHECK(KEY(HS_OPENED) && !TICK(1) && web.fd >= 0);
    ACCEPT();
    CHECK(web_met("maps") && web_say("r", now) == WEB_SAME && *web_got() == 'v' && *web_got() == 'z');
    CHECK(page_keeps_lit(&s, false) && !strncmp(web_got(), "ohttps://www.openstreetmap.org/", 31));
    CHECK(web_say("p100", now) == WEB_SCREEN && web_paint(1, WEB_SHORT_H, now) == WEB_SCREEN && !page_keeps_lit(&s, false));
    // Back leaves, and the page comes back at once.
    while (*web_got()) {}
    CHECK(KEY(HS_BACK) && s.page == TOOLS && !TICK(1) && web.hidden);
    while (*web_got()) {}
    CHECK(KEY(HS_OK) && !TICK(1) && !web.hidden && (uint8_t)*web_got() == WEB_SHOW);
    // End goes Home. The page is there for a moment, in case it was a mistake.
    CHECK(KEY(HS_END) && s.page == HOME && !TICK(1) && web.hidden && !TICK(WEB_WARM_MS - 1) && web.fd >= 0);
    CHECK(TICK(1) && web.fd < 0);
    close(web_peer);

    // One that is lost behind the lid waits for the owner, without a wake time that has passed. So does a
    // host that ends before its first word.
    s = (struct phone){ .page = TOOLS, .selection = tool_find("maps") };
    CHECK(KEY(HS_OK) && !TICK(1) && web.fd >= 0);
    ACCEPT();
    CHECK(web_say("r", now) == WEB_SAME && KEY(HS_CLOSED) && !TICK(1) && web.hidden);
    close(web_peer);
    web_read(now);
    CHECK(web.fd < 0 && !TICK(1) && web_wake(APP_IDLE) > now && !TICK(2 * WEB_AGAIN_MS) && web.fd < 0 && web_wake(APP_IDLE) > now);
    CHECK(KEY(HS_OPENED) && !TICK(1) && web.fd >= 0 && KEY(HS_CLOSED));
    ACCEPT();
    close(web_peer);
    CHECK(web_read(now) == WEB_SAME && web.fd < 0 && !TICK(1) && web_wake(APP_IDLE) > now && !TICK(5000) && web.fd < 0 && web_wake(APP_IDLE) > now);
    CHECK(KEY(HS_OPENED) && !TICK(1) && web.fd >= 0);
    ACCEPT();
    close(web_peer);
    web_stop();

    // The page of a ride stays, behind the lid and after the tool was left.
    s = (struct phone){ .page = TOOLS, .selection = tool_find("uber") };
    CHECK(KEY(HS_OK) && !TICK(1) && web.fd >= 0);
    ACCEPT();
    CHECK(web_say("r", now) == WEB_SAME && web_say("i1", now) == WEB_SCREEN && KEY(HS_UP) && KEY(HS_OK) && !TICK(1) && web_paint(1, WEB_PAGE_H, now) == WEB_SCREEN);
    #define RIDE_PAGE "https://m.uber.com/go/trip"
    CHECK(web_say("u00\n" RIDE_PAGE "\nUber", now) == WEB_SAME && web_say("lcoming 4\nAB12 CDE", now) == WEB_SCREEN);
    CHECK(web_say("lcoming 4\nAB12 CDE", now) == WEB_SAME && KEY(HS_END) && KEY(HS_CLOSED) && !TICK(1) && web.hidden);
    while (*web_got()) {}
    CHECK(!TICK(20 * WEB_PAUSE_MS) && web.fd >= 0 && web_say("lcoming 3\nAB12 CDE", now) == WEB_SCREEN);
    // The same page is there at once. If it has gone elsewhere, leaving the tool takes it back.
    CHECK(KEY(HS_OPENED) && os_open(&s, tool_find("uber"), now) && !TICK(1) && (uint8_t)*web_got() == WEB_SHOW && !*web_got());
    CHECK(web_say("u10\nhttps://m.uber.com/go/home\nUber", now) == WEB_SAME && KEY(HS_END));
    CHECK(*web_got() == 'v' && *web_got() == 'z' && !strcmp(web_got(), "o" RIDE_PAGE) && !TICK(1) && (uint8_t)*web_got() == WEB_HIDE);
    // Lost out of sight, it opens again by itself after a minute, and while somebody looks at once.
    close(web_peer);
    CHECK(web_read(now) == WEB_SCREEN && web.fd < 0 && !TICK(1) && web_wake(APP_IDLE) == now - 1 + WEB_AGAIN_MS);
    CHECK(!TICK(WEB_AGAIN_MS - 2) && web.fd < 0 && !TICK(1) && web.fd >= 0);
    ACCEPT();
    CHECK(web_met("uber") && web_say("r", now) == WEB_SAME && *web_got() == 'v' && *web_got() == 'z' && !strcmp(web_got(), "o" RIDE_PAGE));
    close(web_peer);
    CHECK(web_read(now) == WEB_SCREEN && web.fd < 0 && os_open(&s, tool_find("uber"), now) && !TICK(1) && web.fd >= 0);
    ACCEPT();
    CHECK(web_met("uber") && web_say("r", now) == WEB_SAME && web_say("ldone", now) == WEB_SCREEN && web_say("i0", now) == WEB_SAME);
    while (*web_got()) {}
    CHECK(KEY(HS_END) && !TICK(1) && !TICK(WEB_WARM_MS - 1) && web.fd >= 0 && TICK(1) && web.fd < 0 && !TICK(WEB_AGAIN_MS) && web.fd < 0);
    close(web_peer);

    // Errors: a stuck host, a bad packet, a crash and a charger fault.
    s = (struct phone){ .page = TOOLS, .selection = tool_find("browser") };
    CHECK(KEY(HS_OK) && !TICK(1) && web.fd >= 0 && !web.tool);
    ACCEPT();
    CHECK(!TICK(WEB_START_MS - 1) && TICK(1) && web.fd < 0 && !TICK(5000) && web.fd < 0);
    close(web_peer);
    CHECK(KEY(HS_DIGIT_2) && KEY(HS_OK) && !TICK(1) && web.fd >= 0);
    ACCEPT();
    CHECK(web_say("r", now) == WEB_SAME && web_paint(1, WEB_PAGE_H, now) == WEB_SCREEN);
    CHECK(web_paint(1, 300, now) == WEB_SCREEN && web.fd < 0);
    close(web_peer);
    web_stop();
    CHECK(KEY(HS_OK) && !TICK(1) && web.fd >= 0);
    ACCEPT();
    s.power.voltage_uv = 4482000;
    TICK(1);
    TICK(WEB_WARM_MS);
    CHECK(web.fd < 0);
    close(web_peer);
#ifdef OPENFLIP_WEB_RAM
    web_stop();
    s = (struct phone){ .page = HOME, .power = { .present = 1, .voltage_uv = 4200000 } };
    CHECK(open_trial(&s, path, now) && !TICK(1) && web_app_opening());
    ACCEPT();
    CHECK(web_met("wikipedia"));
    close(web_peer);
    puts("OPENFLIP_WIKI_LAUNCH_OK");
#endif
    web_stop();
    os_leave_apps(&s);
    close(listener);
    CHECK(!unlink(path) && !rmdir(dir));
    puts("OPENFLIP_WEB_WARM_OK\nOPENFLIP_WEB_FOREGROUND_OK");
#undef KEY
#undef TICK
#undef ACCEPT
}

#ifdef OPENFLIP_PC
#include "mail/fake.h"
#include "phone/fake.h"
#include "spotify/fake.h"
#include "talk/fake.h"
static bool pass(struct phone *s, int64_t now)
{
    phone_update(now);
    hue_update(now);
    talk_update(now);
    mail_update(now);
    bool music = spotify_update(now);
#ifdef OPENFLIP_MEDIA
    // The clock isn't real here, but the process that draws is.
    struct pollfd peers[MEDIA_PEERS];
    media_wait(peers, -1, now);
    poll(peers, MEDIA_PEERS, 200);
#endif
    bool changed = media_update(now, s->closed) | play_update(now, s->closed) | music;
    fake_device_tick(now);
    changed |= os_tick(s, now);
    os_next(s, now);
    return changed;
}
// Press keys on a virtual clock and save the real screens, for example
//   --keys ok ok +1500 =phone. +n waits n ms and =name writes a frame.
//   theme=2 changes a setting, sim=1 locks the SIM, and ring=07700900142 and
//   text=07700900142 are an incoming call and a text. end=1 ends a call at the
//   other side as busy, route=2 plugs in a headset, radio=0 turns the radio off
//   and signal=-1 loses the network.
//   ride='coming 4 AB12 CDE' is what the page of an open web tool says about one, see web/ride.h.
//   place=53.4794,-2.2453 is where the phone is. in=uber signs somebody in there, as far as the shell knows.
//   talk=out, human, code, pin, password, name, offline, online, text, ring, video or gone
//   is about Signal and Telegram: the steps to join, the connection, and what others do.
//   web=PATH joins a real browser host. From there +n waits in real time, and url=ADDRESS opens it
//   in the web tool that is open.
static const char *web_host;
static int64_t web_wait(struct phone *s, int ms)
{
    int64_t now = monotonic_ms(), end = now + ms;
    for (; now < end; now = monotonic_ms()) {
        phone_update(now);
        hue_update(now);
        talk_update(now);
        media_update(now, s->closed);
        play_update(now, s->closed);
        os_tick(s, now);
        web_update(s, web_host, false, now);
        os_next(s, now);
        struct pollfd host = { .fd = web.fd, .events = POLLIN };
        if (poll(&host, 1, end - now < 20 ? (int)(end - now) : 20) > 0) web_read(now);
    }
    return now;
}

static int64_t script_now = 1000;
static int64_t script_clock(void) { return script_now; }

static int press_keys(char **word)
{
    static const char *const names[] = {
        [HS_UP] = "up", [HS_DOWN] = "down", [HS_LEFT] = "left", [HS_RIGHT] = "right",
        [HS_OK] = "ok", [HS_BACK] = "back", [HS_LEFT_SOFT] = "menu-left",
        [HS_RIGHT_SOFT] = "menu-right", [HS_END] = "end", [HS_CALL] = "call",
        [HS_CLOSED] = "close", [HS_OPENED] = "open", [HS_STAR] = "*", [HS_HASH] = "#",
        [HS_VOLUME_UP] = "vol+", [HS_VOLUME_DOWN] = "vol-", [HS_TORCH] = "torch",
        [HS_SIDE] = "side", [HS_TAP] = "tap", [HS_POWER] = "power", [HS_MESSAGES] = "messages", [HS_MEDIA] = "media"
    };
    struct phone s = { .page = HOME };
    int64_t now = script_now;
    fake_now = script_clock;
    fake_phone_start(now);
    fake_talk_start(now);
    fake_mail_start();
    fake_spotify_start();
    os_device = device_open();
    for (; *word; ++word) {
        pass(&s, now);
        enum handset_key key = HS_NONE;
        char *value = strchr(*word, '=');
        if (**word == '+') {
            if (web_host) now = web_wait(&s, atoi(*word + 1));
            // In steps, since one thing that happens leads to the next.
            else for (long left = strtol(*word + 1, NULL, 10); left > 0; left -= 100) {
                now += left < 100 ? left : 100;
                pass(&s, now);
            }
        } else if (!strncmp(*word, "web=", 4)) {
            web_host = value + 1;
            now = monotonic_ms();
        } else if (!strncmp(*word, "url=", 4)) web_app_start(value + 1);
        else if (**word == '=') {
            live_frame(&s, now);
            // Pictures and pages come after the screen has asked for them.
            struct pollfd none[MEDIA_PEERS];
            while (media_listing() || media_wait(none, -1, now) >= 0) if (pass(&s, now += 50)) live_frame(&s, now);
            if (!save_frame(*word + 1, s.closed)) return 1;
        } else if (!strncmp(*word, "tool=", 5)) {
            os_leave_apps(&s);
            s.page = HOME;
            if (!os_open(&s, tool_find(value + 1), now)) return 2;
        } else if (!strncmp(*word, "ring=", 5)) fake_phone_ring(value + 1);
        else if (!strncmp(*word, "text=", 5)) fake_phone_text(value + 1, "Are you on your way?");
        else if (!strncmp(*word, "mail=", 5)) fake_mail_arrive(value + 1, "Tickets for Friday", "Two seats, row F.");
        else if (!strncmp(*word, "place=", 6)) {
            struct device_position place = { .accuracy = 20, .time = wall_clock(now) / 1000 };
            if (sscanf(value + 1, "%lf,%lf", &place.latitude, &place.longitude) == 2) fake_device_place(&place);
        }
        else if (!strncmp(*word, "talk=", 5)) fake_talk_word(value + 1);
        else if (!strncmp(*word, "ride=", 5)) {
            char said[120], stage[12] = "";
            int minutes = -1, used = 0;
            sscanf(value + 1, "%11s %d %n", stage, &minutes, &used);
            snprintf(said, sizeof said, "l%s %d\n%s", stage, minutes, value + 1 + used);
            if (!*stage) said[1] = 0;       // the page says that there is no ride
            if (web_app_message(said, strlen(said), now)) pass(&s, now);
        }
        else if (!strncmp(*word, "in=", 3)) {
            char name[24];
            snprintf(name, sizeof name, "web-in-%s", value + 1);
            store_save(name, &(char){ 1 }, 1);
        }
        else if (!strncmp(*word, "sim=", 4)) fake_phone_sim(atoi(value + 1));
        // spotify=-1 is before the setup, 0 to 4 are its steps, 5 is when the sign-in is over and 10 and up are troubles.
        else if (!strncmp(*word, "spotify=", 8)) {
            int to = atoi(value + 1);
            if (to < 0) fake_spotify_empty();
            else if (to >= 10) fake_spotify_trouble(to - 10);
            else if (to > SPOTIFY_STEPS) fake_spotify_expire();
            else fake_spotify_setup(to);
        }
        else if (!strncmp(*word, "end=", 4)) fake_phone_remote_end(atoi(value + 1));
        else if (!strncmp(*word, "route=", 6)) fake_phone_route(atoi(value + 1));
        else if (!strncmp(*word, "radio=", 6)) phone_radio(atoi(value + 1));
        else if (!strncmp(*word, "signal=", 7)) fake_phone_signal(atoi(value + 1));
        else if (value) {
            *value = 0;
            int id = setting_find(*word);
            if (id < 0) { fprintf(stderr, "Unknown setting %s\n", *word); return 2; }
            setting_set(id, atoi(value + 1));
        }
        else if (**word >= '0' && **word <= '9' && !(*word)[1]) key = HS_DIGIT_0 + **word - '0';
        else if (!strncmp(*word, "hold-", 5)) {
            key = HS_HOLD_0 + (*word)[5] - '0';
            handle_key(&s, HS_DIGIT_0 + (*word)[5] - '0', now);
            now += KEY_HOLD_MS;
        }
        else {
            for (int i = 0; i < (int)(sizeof names / sizeof *names); ++i)
                if (names[i] && !strcmp(names[i], *word)) key = (enum handset_key)i;
            if (key == HS_NONE) {
                fprintf(stderr, "Unknown key %s\n", *word);
                return 2;
            }
        }
        if (key == HS_NONE) continue;
        script_now = now;
        handle_key(&s, key, now);
        now = web_host ? web_wait(&s, 30) : now + 100;
    }
    web_stop();
    return 0;
}
#endif

int main(int argc, char **argv)
{
    bool dump = argc == 2 && !strcmp(argv[1], "--frames");
    bool web_handset = argc == 2 && !strcmp(argv[1], "--web-handset");
    bool web_trial = argc == 2 && !strcmp(argv[1], "--web-trial");
    bool lasting = argc == 2 && !strcmp(argv[1], "--phone");
    bool with_web = web_handset || web_trial || lasting;
    bool trial = web_trial || (argc == 2 && !strcmp(argv[1], "--trial"));
    bool quick = argc == 2 && !strcmp(argv[1], "--quick");
    bool live = trial || quick || web_handset || lasting || (argc == 2 && !strcmp(argv[1], "--handset"));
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
        fprintf(stderr, "Usage: openflip-shell --self-test | --frames | --phone | --handset | --quick | --trial | --web-trial | --web-handset\n");
        return 2;
    }
    ui_init();
    pixels = ui_frame();
#ifdef OPENFLIP_WIFI
    if (first_run) return wifi_first_run();
    if (setup) return wifi_setup();
#endif
#ifdef OPENFLIP_PC
    if (keys) return press_keys(argv + 2);
#endif
#ifdef OPENFLIP_WIFI
    os_draw_scanner = draw_scanner;
#endif
    if (live) return session(trial, quick, lasting, with_web ? WEB_SOCKET_PATH : NULL);
    if (getppid() == 1 && !access("/run/systemd/system", F_OK)) puts("OPENFLIP_SYSTEMD_OK");
    CHECK(handset_self_test() == 0);
    check_web();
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
    CHECK(parse_time("OF_TIME 1798761600000", 100) && wall_clock(100) == 1798761600000LL);
    clock_show(0, 0);
    CHECK(poll_delay(0, 10) == 0 && poll_delay(42, 10) == 32);
    CHECK(poll_delay(INT64_MAX, 10) == INT_MAX);
    CHECK(rate_tenths(900001, 60000000) == 150 && rate_tenths(1, 0) == 0);
    if (os_test) os_test(dump);
    else puts("OPENFLIP_LVGL_OK");
    return 0;
}
