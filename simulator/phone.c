// The phone's own screens as a WebAssembly module. Everything that draws or
// decides is the code in native/. This file only stands in for the devices.
#include "device/fake.h"
#include "hardware.h"
#include "home.h"
#include "hue/hue.h"
#include "mail/fake.h"
#include "media/play.h"
#include "networks.h"
#include "notices.h"
#include "os.h"
#include "platform.h"
#include "settings.h"
#include "spotify/fake.h"
#include "tones.h"
#include "ui.h"
#include "brand.h"
#include "phone/fake.h"
#include "update/fake.h"
#include "web/app.h"
#include <poll.h>
#include <src/libs/qrcode/qrcodegen.h>
#include <string.h>
#include <time.h>

#define PAGE(name) __attribute__((import_module("page"), import_name(name)))
#define CALL(name) __attribute__((export_name(name)))
PAGE("save") void page_save(const char *name, const void *data, int size);
PAGE("zone") void page_zone(const char *name);
// Fills year, month, day, hour, minute, second and weekday of a local time.
PAGE("local") void page_local(double seconds, int parts[7]);
PAGE("instant") double page_instant(int year, int month, int day, int hour, int minute);

static struct phone phone = { .page = SPLASH };
static int64_t started;

// wasi-libc has no time zones, but the browser has all of them.
// scripts/simulator.py gives both calls a phone_ prefix, also in native/.
struct tm *localtime_r(const time_t *restrict wall, struct tm *restrict t)
{
    int part[7];
    page_local((double)*wall, part);
    *t = (struct tm){ .tm_year = part[0] - 1900, .tm_mon = part[1], .tm_mday = part[2],
                      .tm_hour = part[3], .tm_min = part[4], .tm_sec = part[5], .tm_wday = part[6] };
    return t;
}
time_t mktime(struct tm *t)
{
    time_t wall = (time_t)page_instant(t->tm_year + 1900, t->tm_mon, t->tm_mday, t->tm_hour, t->tm_min);
    return localtime_r(&wall, t), wall;
}
void fake_zone(const char *name) { page_zone(name); }

CALL("store") bool store(const char *name, const void *data, int size) { return store_save(name, data, size); }
CALL("room") void *room(int size) { static char bytes[65536]; return size <= (int)sizeof bytes ? bytes : NULL; }

CALL("start") void start(double now)
{
    ui_init();
    os_device = fake_device_start();
    os_init();
    fake_saved = page_save;
    started = (int64_t)now;
    fake_update_start(OPENFLIP_VERSION);
    phone.power = (struct power_snapshot){ .present = 1, .capacity = 74, .voltage_uv = 3900000 };
    fake_phone_start(started);
    fake_mail_start();
    fake_spotify_start();
}
CALL("battery") void battery(int percent, int plugged)
{
    phone.power.capacity = percent;
    phone.power.usb_online = plugged;
    fake_device.battery = percent;
    fake_device.charging = plugged;
    fake_device.battery_low = percent <= 15 && !plugged;
    fake_device.battery_critical = percent <= 5 && !plugged;
    fake_device.battery_empty = percent <= 1 && !plugged;
}
CALL("signal") void signal_level(int percent) { fake_phone_signal(percent); }
CALL("message") void message(void) { fake_phone_text("07700 900142", "Are you on your way?"); }
// A ride with Uber, whose page can't come here. Each call is its next step.
CALL("ride") void ride(void)
{
    static const char *const says[] = { "lsearch -1\nKing's Cross station", "lcoming 4\nAB12 CDE · Grey Toyota Prius",
        "lcoming 2\nAB12 CDE · Grey Toyota Prius", "lhere -1\nAB12 CDE · Grey Toyota Prius", "lriding 12\nKing's Cross station",
        "lriding 5\nKing's Cross station", "ldone" };
    static int step;
    if (!live_now("uber")) {
        os_open(&phone, tool_find("uber"), os_now());
        step = 0;
    }
    if (!web_intent(&phone).open || strcmp(web_intent(&phone).tool->id, "uber")) return; // Another one is open
    web_app_message(says[step], strlen(says[step]), os_now());
    if (!step++) {
        os_leave_apps(&phone);
        phone.page = HOME;
    }
}
CALL("ring") void ring(void) { fake_phone_ring("07700 900142"); }
CALL("closed") int closed(void) { return phone.closed; }
CALL("calling") int calling(void) { return phone.call; }
CALL("frame") uint16_t *frame(void) { return ui_frame(); }
CALL("typing") int typing(void) { return os_typing(&phone); }
CALL("power") int power(void) { int asked = os_power; os_power = OS_STAY_ON; return asked; }
CALL("torch") int torch(void) { return ui_status.torch; }
CALL("theme") int theme(int chosen)
{
    if (chosen >= 0) setting_set(SET_theme, chosen);
    return setting(SET_theme);
}
CALL("lit") int lit(void) { return setting(phone.closed ? SET_cover_seconds : SET_screen_off); }

// No camera here, so it looks at a card with the code of a made-up network.
static const char card[] = "WIFI:T:WPA;S:Upstairs;P:example-only;;";
static int64_t looks_from;

static void look(int64_t now)
{
    bool camera = phone.page == CAMERA, looks = (camera || wifi_scanning()) && !phone.closed && !os_urgent(&phone);
    if (!looks) looks_from = 0;
    else if (!looks_from) looks_from = now;
    if (!camera) phone.camera = VIEW_OPENING;
    else if (looks && phone.camera != VIEW_REVIEW && now - looks_from > 400) phone.camera = VIEW_LIVE;
    if (!looks || now - looks_from < 2000) return;
    if (!camera) wifi_scanned(card, sizeof card - 1);
    else if (phone.camera == VIEW_LIVE) os_camera_code(&phone, card, sizeof card - 1, now);
}

static void draw_card(void)
{
    enum { DOT = 4, MARGIN = 20 };
    static uint8_t dots[qrcodegen_BUFFER_LEN_FOR_VERSION(5)], space[sizeof dots];
    if (!*dots) qrcodegen_encodeText(card, space, dots, qrcodegen_Ecc_MEDIUM, 1, 5, qrcodegen_Mask_AUTO, true);
    int size = qrcodegen_getSize(dots) * DOT, left = (UI_W - size) / 2, top = UI_TOP + 46;
    for (int y = UI_TOP; y < os_note_top(); ++y)
        for (int x = 0; x < UI_W; ++x) {
            bool paper = x >= left - MARGIN && x < left + size + MARGIN && y >= top - MARGIN && y < top + size + MARGIN;
            bool dot = x >= left && x < left + size && y >= top && y < top + size && qrcodegen_getModule(dots, (x - left) / DOT, (y - top) / DOT);
            int light = dot ? 40 : paper ? 225 - (x + y) / 16 : 150 - (x + y) / 8;
            ui_frame()[y * UI_W + x] = (uint16_t)(light >> 3 << 11 | (light * (paper ? 16 : 13) / 16) >> 2 << 5 | (light * (paper ? 15 : 9) / 16) >> 3);
        }
}

CALL("key") int key(int k, double now, int again, int press)
{
    os_again = again;
    os_press = (unsigned)press;
    if (phone.page == SPLASH) {
        phone.page = HOME;
        os_wake(&phone);
    }
    if (phone.page == CAMERA && k == HS_OK && !phone.closed && !phone.locked && !os_urgent(&phone)) {
        if (phone.camera == VIEW_REVIEW) looks_from = 0;
        phone.camera = phone.camera == VIEW_LIVE ? VIEW_REVIEW : VIEW_OPENING;
        return true;
    }
    return os_key(&phone, (enum handset_key)k, (int64_t)now);
}

// Draws what is due and returns the time of the next draw.
CALL("draw") double draw(double at)
{
    int64_t now = (int64_t)at;
    static bool rained;
    if (phone.page == SPLASH) {
        int next = os_splash((int)(now - started));
        if (now - started < OS_SPLASH_MS) return (double)(started + next);
        phone.page = HOME;
        os_wake(&phone);
    }
    phone_update(now);
    hue_update(now);
    mail_update(now);
    spotify_update(now);
    media_update(now, phone.closed);
    play_update(now, phone.closed);
    os_tick(&phone, now);
    bool rains = os_rains(&phone);
    if (rains && !rained) os_rain_start(now);
    rained = rains;
    bool changes = fake_update_tick(now);
    look(now);
    changes |= looks_from != 0;
    changes = fake_device_tick(now) || changes;
    os_draw(&phone, now);
    if (looks_from && phone.page == CAMERA && phone.camera != VIEW_OPENING) draw_card();
    int64_t next = rains ? now + OS_RAIN_MS : os_next(&phone, now);
    if (changes && next > now + 200) next = now + 200;
    struct pollfd none[MEDIA_PEERS];
    int wait = play_wait(none, media_wait(none, spotify_wait(none, mail_wait(none, hue_wait(none, phone_wait(none, -1, now), now), now), now), now), now);
    if (wait >= 0 && next > now + wait) next = now + wait;
    if (os_due(now) < next) next = os_due(now);
    return next == APP_IDLE ? 1e15 : (double)next;
}

// What should sound now, and its samples.
CALL("alert") int alert(void) { return fake_alert; }
CALL("plays") int plays(void) { return fake_plays; } // Changes when a sound starts again
CALL("quiet") void quiet(void) { alert_stop(); }
CALL("clicks") int clicks(void) { return setting(SET_key_tones) && !setting(SET_profile); }
CALL("vibrates") int vibrates(void) { return setting(SET_profile) == 1 || (setting(SET_profile) == 0 && setting(SET_vibrate)); }
CALL("volume") int volume(int alert)
{
    if (alert == ALERT_WAITING) return 0;
    if (alert == ALERT_ALARM || alert == ALERT_TIMER) return setting(SET_alarm_volume);
    return setting(SET_profile) ? 0 : setting(SET_ring_volume);
}
static enum tone_kind kind_of(int alert)
{
    return alert == ALERT_MESSAGE ? TONE_MESSAGE : alert == ALERT_RING ? TONE_RING : alert ? TONE_ALARM : TONE_KEY;
}
static int tone_of(int alert)
{
    return setting(alert == ALERT_MESSAGE ? SET_message_tone : alert == ALERT_RING ? SET_ring_tone : SET_alarm_tone);
}
CALL("tone_ms") int tone_length(int alert) { return tone_ms(kind_of(alert), tone_of(alert)); }
CALL("tone") int16_t *tone(int alert, int rate, int position)
{
    static int16_t samples[4096];
    tone_render(kind_of(alert), tone_of(alert), samples, 4096, rate, position);
    return samples;
}
