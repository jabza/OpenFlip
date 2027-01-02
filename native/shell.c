// OpenFlip LVGL shell and framebuffer-only RAM development session.
#define _POSIX_C_SOURCE 200809L
#include "handset.h"
#include "cover.h"
#include "power.h"
#include "notices.h"
#include "hue/hue.h"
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
static uint16_t *pixels; // ui_frame(), also the target of web frames

#ifdef OPENFLIP_WIFI
static void draw_scanner(void) { scan_content(&qr_tool, false); }
#endif

static bool scanner_open(const struct phone *s)
{
    const struct tool *t = tool_at(s->selection);
    return s->page == TOOL && !s->locked && t && t->kind == TOOL_QR;
}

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
        s->page != CONFIRM_OFF) return false;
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
    bool launch = socket_path && !power_above_design(&s->power) && s->page != TOOL && !s->closed && !s->call;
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
        s->power.voltage_uv < BATTERY_MIN_UV || power_above_design(&s->power)) return false;
    if (online) {
        s->page = TOOLS;
        s->selection = tool_find("browser");
        return dispatch(s, w, path, HS_OK, now) && s->web_open;
    }
    s->page = TOOLS;
    s->selection = tool_find("wikipedia");
    return dispatch(s, w, path, HS_OK, now) && s->web_open;
}
#endif

#ifndef OPENFLIP_NO_SYSTEM_BUS
static struct update_client *updates;
static void ask_update(enum update_request request) { update_client_send(updates, request); }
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
    os_device = device_open();
    os_init();
    struct phone s = {.page = SPLASH, .trial = trial, .quick = quick};
    phone_open();
#ifndef OPENFLIP_NO_SYSTEM_BUS
    updates = update_client_open();
    os_update_send = ask_update;
    int64_t next_update = 0;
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
    int64_t cover_until = 0, last_key = monotonic_ms();
    bool asleep = false;
    int awake = -1; // While a screen is lit, the phone must not suspend
    int64_t next_hold = 0, leave_by = 0;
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
                if (handset_draw(NULL)) { result = 1; break; }
                cover_state = cover_open();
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
        if (web_interrupted(&web, &s, now)) { cached = false; next_frame = 0; }
        if (!clock_synced && serial >= 0 && now >= next_clock_poll) {
            if (sync_clock(serial, now)) { clock_synced = true; cached = false; next_frame = 0; }
            next_clock_poll = now + 250;
        }
        if (s.page == SPLASH && age >= OS_SPLASH_MS) {
            s.page = HOME;
            os_wake(&s);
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
        // The inner screen goes dark when nobody presses a key. A page from the
        // browser host or a viewfinder keeps it on: it may be a video or a code.
        bool busy = s.closed || os_urgent(&s) || web.painted || s.page == CAMERA || s.page == SPLASH || scanner_open(&s);
        if (busy) last_key = now;
        if (!asleep && now - last_key >= setting(SET_screen_off) * 1000LL) {
            if (handset_draw(NULL)) { result = 1; break; }
            asleep = true;
        } else if (asleep && busy) {
            asleep = false;
            cached = false;
            next_frame = 0;
        }
        // Both screens went dark above, before the phone may sleep.
        bool lit = s.closed ? cover_ready && cover_until : !asleep;
        if (!lit && awake >= 0) {
            close(awake);
            awake = -1;
        } else if (lit && awake < 0 && os_hardware.connected && now >= next_hold) {
            awake = device_inhibit(os_device, "screen");
            next_hold = now + 5000;
        }
        bool visible = !web.painted && !asleep && (!s.closed || (cover_ready && cover_until));
#ifdef OPENFLIP_WIFI
        if ((s.closed || s.call) && s.page == CAMERA) s.page = HOME;
        bool viewfinder = visible && !s.closed && !s.call && s.page == CAMERA;
        if (!viewfinder && camera.state != CAMERA_IDLE) camera_reset();
        bool scanning = visible && !s.closed && !s.call && scanner_open(&s);
        if (!scanning && qr_tool.status != SCAN_IDLE) scan_end(&qr_tool);
        if (scanning && qr_tool.status == SCAN_IDLE) scan_start(&qr_tool);
#endif
        bool matrix = visible && os_rains(&s);
        if (!matrix) rain_start = -1;
        else if (rain_start < 0) {
            rain_start = now;
            os_rain_start(now);
            frames = draw_max_ms = 0;
        }
        if (visible && now >= next_frame) {
            int splash_next = s.page == SPLASH ? os_splash((int)age) : 0;
            bool animation = matrix;
            int64_t minute = wall_clock(now) / 60000;
#ifdef OPENFLIP_WIFI
            if (viewfinder) camera_update();
            if (scanning) scan_step(&qr_tool, false);
#endif
            if (animation && cached && minute == last_minute) os_rain(&s, now);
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
            else if (viewfinder && camera.source) next_frame = now + 66;
            else if (scanning && qr_tool.camera) next_frame = now + 80;
#endif
            else if (s.page == SPLASH) next_frame = start + splash_next;
            else next_frame = os_next(&s, now); // Otherwise input or data changes redraw.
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
                max_gap_ms, missed_reports, cover_state, managed, clock_synced, frames, fps10,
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
        if (serial >= 0 && !clock_synced && next_clock_poll < wake) wake = next_clock_poll;
        if (cover_until && cover_until < wake) wake = cover_until;
        int64_t dark = last_key + setting(SET_screen_off) * 1000LL;
        if (!asleep && !busy && dark < wake) wake = dark;
        if (wake > deadline) wake = deadline;
        if (web.retry_at && wake > web.retry_at) wake = web.retry_at;
        if (web.fd >= 0 && !web.painted && wake > web.deadline) wake = web.deadline;
        int wait;
        struct pollfd peers[4] = { { .fd = -1 }, { .fd = -1 }, { .fd = -1 }, { .fd = -1 } };
        wait = phone_wait(&peers[0], poll_delay(os_due(now) < wake ? os_due(now) : wake, monotonic_ms()), monotonic_ms());
#ifndef OPENFLIP_NO_SYSTEM_BUS
        wait = update_client_poll(updates, &peers[1], wait);
#endif
        wait = hue_wait(&peers[2], wait, monotonic_ms());
        wait = device_poll(os_device, &peers[3], wait);
        handset_digit_holds((web.painted && !s.closed && !s.call) || os_typing(&s));
        enum handset_key key = handset_poll_with_peers(wait, web.fd, peers, 4);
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
        last_key = monotonic_ms();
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
            if (trial && (key == HS_END || key == HS_POWER)) {
                s.end_guard = monotonic_ms() + 400;
                continue;
            }
        }
        // Between two letters the time of the press counts, not that of a redraw.
        int64_t at = os_typing(&s) && handset_key_ms() > now ? handset_key_ms() : monotonic_ms();
        bool changed = dispatch(&s, &web, socket_path, key, at);
        if (os_power) {
            // The service stops all programs in order, this one too. Without it
            // the trial service handles a clean exit, which erases nothing.
            bool asked = os_power == OS_ERASE ? device_factory_reset(os_device) :
                         os_power == OS_RESTART ? device_restart(os_device) : device_power_off(os_device);
            if (!asked) break;
            leave_by = monotonic_ms() + 20000;
            web_stop(&web, &s);
        }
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
    web_stop(&web, &s);
#ifdef OPENFLIP_WIFI
    camera_reset();
    scan_end(&qr_tool);
#endif
    phone_close();
#ifndef OPENFLIP_NO_SYSTEM_BUS
    update_client_close(updates);
    updates = NULL;
#endif
    if (cover_ready) cover_close();
    handset_draw(NULL);
    handset_close();
    if (awake >= 0) close(awake);
    device_close(os_device);
    os_device = NULL;
    if (serial >= 0) {
        tcflush(serial, TCOFLUSH);
        close(serial);
    }
    return result;
}

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "Shell test failed: %s\n", #expr); exit(1); } } while (0)
static void check_foreground(void)
{
    const int FIRST_WEB = tool_find("whatsapp"), BROWSER = tool_find("browser"), SECOND = tool_find("uber");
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
    CHECK(dispatch(&s, &w, NULL, HS_TORCH, 3) && s.web_open && w.painted);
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
    CHECK(dispatch(&s, &w, addr.sun_path, HS_OK, 10));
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
    memset(pixels, 0x5a, WEB_FRAME_BYTES);
    CHECK(send(peer, pixels, WEB_FRAME_BYTES, MSG_DONTWAIT) == (ssize_t)WEB_FRAME_BYTES);
    memset(pixels, 0, WEB_FRAME_BYTES);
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
        s = (struct phone){ .page = TOOL, .app_origin = TOOLS, .selection = test < 7 ? FIRST_WEB : BROWSER, .web_open = true };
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
            os_ring(&s);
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
        s = (struct phone){ .page = TOOL, .app_origin = TOOLS, .selection = i == 1 ? SECOND : FIRST_WEB, .web_open = true };
        w = (struct foreground){ .fd = pair[0], .profile = web_intent(&s).profile,
                                 .socket_path = addr.sun_path, .painted = true };
        CHECK(dispatch(&s, &w, addr.sun_path, HS_LEFT_SOFT, 100));
        CHECK(w.hidden && !w.painted && !s.web_open && s.page == TOOLS);
        CHECK(recv(pair[1], id, sizeof id, MSG_DONTWAIT) == 1 && (uint8_t)id[0] == WEB_HIDE);
        CHECK(!web_interrupted(&w, &s, 101));
        if (i < 2) {
            pixels[0] = 0x4321;
            CHECK(send(pair[1], pixels, WEB_FRAME_BYTES, MSG_DONTWAIT) == WEB_FRAME_BYTES);
            pixels[0] = 0x9876;
            CHECK(web_update(&w, &s) == WEB_WAIT && pixels[0] == 0x9876);
            CHECK(dispatch(&s, &w, addr.sun_path, HS_OK, 102));
            CHECK(w.fd == pair[0] && !w.hidden && w.resuming && s.web_open);
            CHECK(recv(pair[1], id, sizeof id, MSG_DONTWAIT) == 1 && (uint8_t)id[0] == WEB_SHOW);
            CHECK(send(pair[1], pixels, WEB_FRAME_BYTES, MSG_DONTWAIT) == WEB_FRAME_BYTES);
            CHECK(web_update(&w, &s) == WEB_FRAME && w.painted && !w.resuming);
            CHECK(dispatch(&s, &w, addr.sun_path, HS_END, 103) && s.page == HOME);
        } else if (i == 2) {
            CHECK(!web_interrupted(&w, &s, 99 + WEB_WARM_MS));
            CHECK(web_interrupted(&w, &s, 100 + WEB_WARM_MS));
        } else if (i == 3) {
            while (s.selection != SECOND) CHECK(dispatch(&s, &w, addr.sun_path, HS_DOWN, 101) && w.hidden);
            CHECK(dispatch(&s, &w, addr.sun_path, HS_OK, 102));
            CHECK(w.fd == -1 && w.retry_at > 102 && w.profile == tool_at(SECOND)->web);
            CHECK(dispatch(&s, &w, addr.sun_path, HS_CLOSED, 103) && !w.retry_at);
        } else if (i == 4) {
            os_ring(&s);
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

#ifdef OPENFLIP_PC
#include "device/fake.h"
#include "phone/fake.h"
static void pass(struct phone *s, int64_t now)
{
    phone_update(now);
    hue_update(now);
    fake_device_tick(now);
    os_tick(s, now);
}
// Press keys on a virtual clock and save the real screens, for example
//   --keys ok ok +1500 =stopwatch. +n waits n ms and =name writes a frame.
//   theme=2 changes a setting, sim=1 locks the SIM, and ring=07700900142 and
//   text=07700900142 are an incoming call and a text. end=1 ends a call at the
//   other side as busy, route=2 plugs in a headset, radio=0 turns the radio off
//   and signal=-1 loses the network.
static int press_keys(char **word)
{
    static const char *const names[] = {
        [HS_UP] = "up", [HS_DOWN] = "down", [HS_LEFT] = "left", [HS_RIGHT] = "right",
        [HS_OK] = "ok", [HS_BACK] = "back", [HS_LEFT_SOFT] = "menu-left",
        [HS_RIGHT_SOFT] = "menu-right", [HS_END] = "end", [HS_CALL] = "call",
        [HS_CLOSED] = "close", [HS_OPENED] = "open", [HS_STAR] = "*", [HS_HASH] = "#",
        [HS_VOLUME_UP] = "vol+", [HS_VOLUME_DOWN] = "vol-", [HS_TORCH] = "torch"
    };
    struct phone s = { .page = HOME };
    int64_t now = 1000;
    fake_phone_start(now);
    os_device = device_open();
    for (; *word; ++word) {
        pass(&s, now);
        enum handset_key key = HS_NONE;
        char *value = strchr(*word, '=');
        if (**word == '+') {
            // In steps, since one thing that happens leads to the next.
            for (long left = strtol(*word + 1, NULL, 10); left > 0; left -= 100) {
                now += left < 100 ? left : 100;
                pass(&s, now);
            }
        }
        else if (**word == '=') {
            live_frame(&s, now);
            if (!save_frame(*word + 1, s.closed)) return 1;
        } else if (!strncmp(*word, "tool=", 5)) {
            os_leave_apps(&s);
            s.page = HOME;
            if (!os_open(&s, tool_find(value + 1), now)) return 2;
        } else if (!strncmp(*word, "ring=", 5)) fake_phone_ring(value + 1);
        else if (!strncmp(*word, "text=", 5)) fake_phone_text(value + 1, "Are you on your way?");
        else if (!strncmp(*word, "sim=", 4)) fake_phone_sim(atoi(value + 1));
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
        handle_key(&s, key, now);
        now += 100;
    }
    return 0;
}
#endif

int main(int argc, char **argv)
{
    bool dump = argc == 2 && !strcmp(argv[1], "--frames");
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
    CHECK(parse_time("OF_TIME 1798761600000", 100) && wall_clock(100) == 1798761600000LL);
    clock_show(0, 0);
    CHECK(poll_delay(0, 10) == 0 && poll_delay(42, 10) == 32);
    CHECK(poll_delay(INT64_MAX, 10) == INT_MAX);
    CHECK(rate_tenths(900001, 60000000) == 150 && rate_tenths(1, 0) == 0);
    if (os_test) os_test(dump);
    else puts("OPENFLIP_LVGL_OK");
    return 0;
}
