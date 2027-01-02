#include "os.h"
#include "cellular.h"
#include "events.h"
#include "guide.h"
#include "hardware.h"
#include "home.h"
#include "lang.h"
#include "mail-news.h"
#include "mail/mail.h"
#include "lock.h"
#include "media/play.h"
#include "networks.h"
#include "notices.h"
#include "platform.h"
#include "settings.h"
#include "sim.h"
#include "spotify/spotify.h"
#include "text.h"
#include "tools/alarms.h"
#include "tools/timer.h"
#include "tools/dialler.h"
#include "tools/track.h"
#include "web/app.h"
#include "words.h"
#include "qr/wifi.h"
#include <stdio.h>
#include <string.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#include "mark.h"
#include "rain.h"

enum { VOLUME_MS = 1500, CODE_MS = 2500, CALLING_H = 36 };
static const struct app *requested, *popup, *popup_over;
static struct ui_list tools;
static int64_t volume_until, closed_at;
static int64_t rain_from;

enum os_power os_power;
struct update_snapshot os_update;
void (*os_update_send)(enum update_request request);
static const struct phone *phone;
static int64_t last_now;
// The QR code that the camera read last. It may hold a password, so nothing else
// keeps it, and it's wiped once it isn't shown.
static struct {
    enum { NO_CODE, OTHER_CODE, TEXT_CODE, WIFI_CODE } kind;
    uint8_t data[1024];
    size_t size;
    char text[225];             // Or the network's name, empty if it can't be joined
    int64_t until;
} code;

const struct phone *os_phone(void) { return phone; }
bool os_again;
unsigned os_press;
int64_t os_now(void) { return last_now; }

static void apply(enum setting id, int value)
{
    if (id == SET_time_zone) home_zone(value);
    if (id == SET_language) lang_use(value);
    hardware_setting(id, value);
}

void os_init(void)
{
    settings_listen(apply);
    settings_load();
    alarms_load();
    timer_load();
}

static char place[MEDIA_PATH + 16]; // "attach:" and a file is the longest
static bool open_requested(struct phone *s, int64_t now);
void app_go(const struct app *app) { requested = app; }
void app_show(const char *tool, const char *arg)
{
    const struct tool *t = tool_at(tool_find(tool));
    if (!t || (t->kind != TOOL_APP && t->kind != TOOL_WEB)) return;
    if (t->kind == TOOL_WEB) web_app_choose(t->web);
    requested = t->kind == TOOL_WEB ? &web_app : t->app;
    COPY(place, arg);
}

// --- Music: from Spotify, or a file ---

static bool spotify_plays(void)
{
    const struct spotify_now *p = spotify_now();
    return !p->elsewhere && (p->state == SPOTIFY_PLAYS || p->state == SPOTIFY_LOADING);
}
static bool music(void) { return play_busy() || spotify_plays(); }

// What began last is heard, and the button on a headset's cable is for that one.
// So is the one on the side, while it plays and for some minutes afterwards. Later
// somebody who taps it wants to see the time, and no music.
enum { MUSIC_TAP_MS = 5 * 60000 };
static bool spotify_last, music_was;
static int64_t music_at = -MUSIC_TAP_MS;
static void music_turns(void)
{
    static bool files_before, spotify_before;
    bool files = play_busy(), spotify = spotify_plays(), file_new = files && !files_before, spotify_new = spotify && !spotify_before;
    files_before = files;
    spotify_before = spotify;
    if (files || spotify || music_was) music_at = last_now;
    music_was = files || spotify;
    if (file_new || spotify_new) spotify_last = spotify_new;
    if (!files || !spotify) return;
    if (spotify_new) play_pause(true);
    else if (file_new) spotify_pause(true);
}

static bool music_button(void)
{
    const struct spotify_now *p = spotify_now();
    bool there = p->state != SPOTIFY_NOTHING && !p->elsewhere;
    enum playing file = play_now()->state;
    if (file != PLAY_NOTHING && file != PLAY_FAILED && !(spotify_last && there)) play_pause(play_busy());
    else if (there) spotify_pause(p->state != SPOTIFY_PAUSED);
    else return false;
    return true;
}

static bool spotify_runs(struct running *out)
{
    const struct spotify_item *item = &spotify_now()->item;
    out->icon = UI_ICON_SPOTIFY;          // Its service keeps the phone awake
    snprintf(out->text, sizeof out->text, "%s \u00b7 %s", item->name, item->by);
    return spotify_plays();
}
static bool file_runs(struct running *out)
{
    const struct play_now *p = play_now();
    *out = (struct running){ .icon = UI_ICON_MUSIC, .awake = true };
    snprintf(out->text, sizeof out->text, "%s%s%s", p->title, *p->by ? " \u00b7 " : "", p->by);
    return play_busy();
}

// What goes on without a screen of its own. Home and the cover have a line for each that `runs`.
static const struct { void (*tick)(int64_t now); int64_t (*next)(int64_t now); bool (*runs)(struct running *out); } background[] = {
    { NULL, NULL, spotify_runs },
    { NULL, NULL, file_runs },
    { timer_tick, timer_next, NULL },
    { events_tick, events_due, NULL },
    { words_tick, words_due, NULL },
    { mail_tick, mail_due, NULL },
    { track_tick, track_next, NULL },
    { alarms_tick, alarms_next, NULL }, // Last, so that its popup wins
};

// What plays. They take turns, so it's one at most.
static bool runs(struct running *out)
{
    for (int i = 0; i < COUNT(background); ++i) if (background[i].runs && background[i].runs(out)) return true;
    return false;
}

void os_popup(const struct app *app) { popup = app; }
void os_popup_done(const struct app *app) { popup_over = app; }
bool os_urgent(const struct phone *s) { return s->call || s->popup || hardware_empty(); }

// The text of a code, and the one in a kept picture, don't go by themselves.
static bool code_stays(const struct phone *s) { return s->page == QR_TEXT || (s->page == CAMERA && s->camera == VIEW_REVIEW); }

static bool code_tick(const struct phone *s, int64_t now)
{
    if (!code.kind || code_stays(s) || (s->page == CAMERA && now < code.until)) return false;
    qr_wifi_clear((volatile char *)&code, sizeof code);
    return true;
}

bool os_tick(struct phone *s, int64_t now)
{
    phone = s;
    last_now = now;
    bool changed = hardware_tick(now);
    changed |= code_tick(s, now);
    if (volume_until && now >= volume_until) {
        volume_until = 0;
        changed = true;
    }
    changed |= cellular_tick(now);
    changed |= calls_tick(now) || s->call != calls_state();
    s->call = calls_state();
    int64_t line = notices_due(now);
    changed |= sim_tick();
    for (int i = 0; i < COUNT(background); ++i) if (background[i].tick) background[i].tick(now);
    changed |= notices_due(now) != line; // One of them posted something
    changed |= notices_tick(now);
    bool hush = s->call || s->popup || notices_tone(now) != APP_IDLE;
    spotify_hush(hush);
    play_hush(hush);
    music_turns();
    if (popup_over) {
        if (s->popup == popup_over) s->popup = NULL;
        popup_over = NULL;
        changed = true;
    }
    if (popup) {
        s->popup = popup;
        popup = NULL;
        if (s->popup->open) s->popup->open(now);
        changed = true;
    }
    // An app that waited for something, such as a mail's file, goes on by itself.
    if (requested && s->page == APP && !s->closed && !s->locked && !os_urgent(s)) changed |= open_requested(s, now);
    int missed = phone_missed(), unread = phone_unread(), mails = mail_fresh();
    changed |= missed != ui_status.missed || unread != ui_status.unread || mails != ui_status.mails;
    ui_status.missed = missed;
    ui_status.unread = unread;
    ui_status.mails = mails;
    return changed;
}

int64_t os_due(int64_t now)
{
    int64_t due = notices_due(now), tone = notices_tone(now);
    if (tone < due) due = tone;
    if (code.kind && phone && !code_stays(phone) && code.until < due) due = code.until;
    for (int i = 0; i < COUNT(background); ++i) {
        int64_t next = background[i].next ? background[i].next(now) : APP_IDLE;
        if (next < due) due = next;
    }
    return due;
}

static int depth(const struct phone *s)
{
    int n = 0;
    while (n < COUNT(s->app) && s->app[n]) ++n;
    return n;
}

static void leave(struct phone *s, int keep)
{
    for (int open = depth(s); open > keep; --open) {
        if (s->app[0]->close) s->app[0]->close();
        memmove(s->app, s->app + 1, sizeof s->app - sizeof *s->app);
        s->app[COUNT(s->app)-1] = NULL;
    }
    if (!s->app[0] && s->page == APP) s->page = s->app_origin;
}

void os_leave_apps(struct phone *s) { leave(s, 0); }

static void open_app(struct phone *s, const struct app *app, int64_t now)
{
    if (s->page != APP) {
        leave(s, 0);
        s->app_origin = s->page;
    }
    // An app keeps one state. If it's open further down, go back to it.
    for (int i = 0; i < depth(s); ++i) if (s->app[i] == app) { leave(s, depth(s) - i); return; }
    if (depth(s) == COUNT(s->app)) return; // Too deep to return from.
    memmove(s->app + 1, s->app, sizeof s->app - sizeof *s->app);
    s->app[0] = app;
    s->page = APP;
    if (app->open) app->open(now);
}

// An app may send on to the next one while it shows what it was asked for.
static bool open_requested(struct phone *s, int64_t now)
{
    bool any = requested;
    while (requested) {
        const struct app *app = requested;
        char arg[sizeof place];
        COPY(arg, place);
        requested = NULL;
        *place = 0;
        open_app(s, app, now);
        if (*arg && s->app[0] == app && app->show) app->show(arg);
    }
    return any;
}

static bool app_key(struct phone *s, enum handset_key key, int64_t now)
{
    requested = NULL;
    *place = 0;
    enum app_action action = s->app[0]->key(key, now);
    if (action == APP_BACK) leave(s, depth(s) - 1);
    return open_requested(s, now) || action != APP_IGNORED;
}

// The first start stays below whatever it opens.
static bool guide(const struct phone *s) { return depth(s) && s->app[depth(s) - 1] == &guide_app; }

// Or to the guide, which has to be finished.
static void go_home(struct phone *s)
{
    leave(s, guide(s));
    if (!guide(s)) s->page = HOME;
}

bool os_open(struct phone *s, int index, int64_t now)
{
    const struct tool *t = tool_at(index);
    if (!t) return false;
    // Back from a tool that was opened in Tools returns to its row.
    s->selection = index;
    if (t->kind == TOOL_APP) open_app(s, t->app, now);
    else if (t->kind == TOOL_WEB || t->kind == TOOL_BROWSER) {
        web_app_choose(t->web);
        open_app(s, &web_app, now);
    }
    else {
        s->tool_origin = s->page;
        s->page = CAMERA;
    }
    return true;
}

bool os_camera_code(struct phone *s, const void *data, size_t size, int64_t now)
{
    if (s->page != CAMERA || !size) return false;
    size_t kept = size < sizeof code.data ? size : sizeof code.data;
    bool same = code.kind && code.size == size && !memcmp(code.data, data, kept);
    code.until = now + CODE_MS;
    if (same) return false;
    memcpy(code.data, data, kept);
    code.size = size;
    char name[33], password[64];
    enum qr_wifi_reason reason = qr_wifi_read_for(true, data, size, name, password);
    qr_wifi_clear(password, sizeof password);
    size_t plain = 0;
    while (plain < kept && code.data[plain] >= 32 && code.data[plain] <= 126) ++plain;
    code.kind = reason != QR_WIFI_OTHER ? WIFI_CODE : plain == size && size < sizeof code.text ? TEXT_CODE : OTHER_CODE;
    if (code.kind == TEXT_CODE) snprintf(code.text, sizeof code.text, "%.*s", (int)size, (const char *)code.data);
    else snprintf(code.text, sizeof code.text, "%s", reason == QR_WIFI_OK ? name : "");
    return true;
}

static bool code_shows(const struct phone *s) { return code.kind && (s->camera == VIEW_LIVE || s->camera == VIEW_REVIEW); }

static bool camera_key(struct phone *s, enum handset_key key, int64_t now)
{
    if (key == HS_RIGHT_SOFT && code_shows(s) && code.kind != OTHER_CODE) {
        if (code.kind == WIFI_CODE) {
            open_app(s, &wifi_app, now);
            wifi_ask(code.data, code.size); // Back returns here
        } else s->page = QR_TEXT;
        return true;
    }
    if (key != HS_BACK && key != HS_LEFT && key != HS_LEFT_SOFT) return false;
    s->page = s->tool_origin;
    return true;
}

struct web_intent web_intent(const struct phone *s)
{
    struct web_want want = web_app_want();
    struct web_intent intent = { .open = want.stays && want.open, .stays = want.stays, .tool = want.stays ? want.tool : NULL };
    for (int i = 0; s->page == APP && i < COUNT(s->app) && s->app[i]; ++i) {
        if (s->app[i] != &web_app) continue;
        intent.open = want.open;
        intent.tool = want.tool;
        intent.shown = want.shown && !i && !s->closed && !s->locked && !os_urgent(s);
    }
    return intent;
}

bool os_awake(void)
{
    struct running r = {0};
    return (phone && web_intent(phone).stays) || track_busy() || (runs(&r) && r.awake);
}

void os_ring(struct phone *s) { if (!s->call) s->call = RINGING; }
void os_wake(struct phone *s)
{
    s->locked = lock_enabled();
    s->emergency = false;
    lock_show();
    // A test image forgets everything, so it would ask each time.
    if (!setting(SET_guided) && !s->trial && !s->quick) open_app(s, &guide_app, os_now());
}
void os_hang_up(struct phone *s) { s->call = IDLE; }
// The SIM's PIN comes after the phone's own, and only when the owner is at Home
// or wants to call.
static bool sim_front(const struct phone *s) { return !s->closed && !s->locked && !os_urgent(s) && sim_open(s->page == HOME); }

bool os_typing(const struct phone *s)
{
    if (s->closed || s->locked || s->leaving || os_urgent(s) || sim_front(s)) return false;
    // A number can begin with a held 0 on Home too.
    return s->page == HOME || (s->page == APP && s->app[0]->typing && s->app[0]->typing());
}

bool os_bright(const struct phone *s, int64_t now)
{
    return s->page == APP && !s->closed && !s->locked && !os_urgent(s) && s->app[0]->bright && s->app[0]->bright(now);
}

static bool lid(struct phone *s, bool closed, int64_t now)
{
    static const int minutes[] = { 0, 1, 5, 15 };
    if (closed && !s->closed) closed_at = now;
    if (!closed && s->closed && !s->locked && lock_enabled() &&
        now - closed_at >= minutes[setting(SET_lock_after)] * 60000LL) {
        s->locked = true;
        lock_show();
    }
    if (closed && !s->closed && s->call) calls_key(HS_CLOSED, now);
    s->closed = closed;
    s->emergency = false;
    volume_until = 0;
    s->leaving = false;
    return true;
}

void os_torch(bool on)
{
    if (device_torch(os_device, on)) ui_status.torch = on;
}

// Of all the phone plays. How loud it rings is only in Settings, so nobody misses a call for a film they turned down.
static void volume(int way, int64_t now)
{
    // The first press only shows the level, so a look doesn't change it.
    if (now < volume_until) setting_set(SET_media_volume, setting(SET_media_volume) + way * 10);
    volume_until = now + VOLUME_MS;
}

static int listed[TOOLS_MAX]; // What is in Tools, by its place for tool_at()

static void look_at_tools(const struct phone *s)
{
    tools.count = tools_listed(listed);
    tools.selected = 0;
    for (int i = 0; i < tools.count; ++i) if (listed[i] == s->selection) tools.selected = i;
}

static const char *tool_name(int i) { return T(tool_at(listed[i])->name); }

static bool tools_key(struct phone *s, enum handset_key key, int64_t now)
{
    look_at_tools(s);
    if (key == HS_OK || key == HS_RIGHT) return os_open(s, listed[tools.selected], now);
    if (key == HS_LEFT_SOFT || key == HS_BACK || key == HS_LEFT) {
        s->page = HOME;
        return true;
    }
    if (!ui_list_key(&tools, key) && !ui_list_jump(&tools, key, false, tool_name)) return false;
    s->selection = listed[tools.selected];
    return true;
}

// The right softkey on Home is for the music while it plays, and for the camera otherwise.
static const char *home_extra(void) { return spotify_plays() ? "spotify" : play_busy() ? "files" : "camera"; }

static bool home_key(struct phone *s, enum handset_key key, int64_t now)
{
    if (key >= HS_DIGIT_0 && key <= HS_HASH)
        return os_open(s, tool_find("phone"), now) && app_key(s, key, now);
    if (key == HS_CALL) return os_open(s, tool_find("phone"), now);
    enum home_key shortcut;
    switch (key) {
    case HS_OK: case HS_LEFT_SOFT: case HS_DOWN:
        s->page = TOOLS;
        s->selection = -1; // Always from the top, so that the fingers learn the way
        return true;
    case HS_UP: shortcut = HOME_UP; break;
    case HS_LEFT: shortcut = HOME_LEFT; break;
    case HS_RIGHT: shortcut = HOME_RIGHT; break;
    case HS_RIGHT_SOFT: return os_open(s, tool_find(home_extra()), now);
    default: return false;
    }
    return os_open(s, home_key_tool(shortcut), now);
}

// The end key, held, asks this.
static const char *const leave_names[] = { N_("Restart"), N_("Power off") };
static struct ui_list leave_list;

static bool leave_key(struct phone *s, enum handset_key key)
{
    if (ui_list_key(&leave_list, key)) return true;
    if (key == HS_OK) os_power = leave_list.selected ? OS_POWER_OFF : OS_RESTART;
    else if (key != HS_BACK && key != HS_LEFT_SOFT && key != HS_LEFT && key != HS_END) return false;
    s->leaving = false;
    return true;
}

enum { LEFT_TWICE_MS = 600 };
// Two quick presses of Today or -1 min mean it twice, also if the label has become Back in between.
static bool turned_back(int64_t now)
{
    static bool again;
    static int64_t at;
    const char *left = ui_left();
    bool turned = again && left && !strcmp(left, "Back") && (uint64_t)(now - at) < LEFT_TWICE_MS;
    again = turned || (left && (!strcmp(left, "Today") || !strcmp(left, "-1 min")));
    at = now;
    return turned;
}

bool os_key(struct phone *s, enum handset_key key, int64_t now)
{
    if (key == HS_NONE) return false;
    phone = s;
    last_now = now;
    if (key == HS_LEFT_SOFT && turned_back(now)) return false;
    if (key == HS_CLOSED || key == HS_OPENED) return lid(s, key == HS_CLOSED, now);
    if (key == HS_TORCH) {
        os_torch(!ui_status.torch); // Everywhere, also while the phone is closed or locked
        return true;
    }
    if (key == HS_TAP && !music() && now - music_at >= MUSIC_TAP_MS) return false;
    if (key == HS_MEDIA || key == HS_TAP) return !s->call && !s->popup && music_button();
    if (key == HS_SIDE) return false; // It lights a dark screen. Held or let go it's another key
    bool noted = calls_note_clear();
    bool louder = key == HS_VOLUME_UP, sound = louder || key == HS_VOLUME_DOWN;
    // One that silenced a call or an alarm and is still held doesn't go on with the volume.
    static bool turning;
    if (!os_again) turning = false;
    else if (sound && !turning) return false;
    // Outside there are only the volume keys. They silence a call or an alarm, too.
    if (s->closed && !sound) return false;
    if (s->call) {
        turning = sound && s->call == CONNECTED;
        bool changed = calls_key(key, now);
        return os_tick(s, now) || changed;
    }
    if (s->popup) {
        enum app_action action = s->popup->key(key, now);
        if (action == APP_BACK || key == HS_END) {
            if (s->popup->close) s->popup->close();
            s->popup = NULL;
            return true;
        }
        return action != APP_IGNORED;
    }
    if (key == HS_POWER) {
        // The press may have ended a call or an alarm, with a web page or the camera still open below.
        if (!s->locked) go_home(s);
        s->leaving = true;
        leave_list = (struct ui_list){ .count = COUNT(leave_names) };
        return true;
    }
    if (s->leaving) return leave_key(s, key);
    if (sound) {
        volume(louder ? 1 : -1, now);
        turning = true;
        return true;
    }
    if (s->locked && s->emergency) {
        enum app_action action = emergency_key(key, now);
        if (action == APP_BACK) s->emergency = false;
        return os_tick(s, now) || noted || action != APP_IGNORED;
    }
    if (s->locked) {
        enum lock_event event = lock_key(key, now);
        if (event == LOCK_OPEN) s->locked = false;
        if (event == LOCK_EMERGENCY) {
            s->emergency = true;
            emergency_open();
            lock_show();
        }
        return event != LOCK_IGNORED;
    }
    if (sim_front(s) && key != HS_END) return sim_key(key);
    if (key == HS_END) {
        if (sim_front(s)) sim_key(key);
        go_home(s);
        return true;
    }
    if (key == HS_MESSAGES && (s->page == HOME || s->page == TOOLS)) {
        open_app(s, &notices_app, now);
        return true;
    }
    switch (s->page) {
    case HOME: return home_key(s, key, now);
    case TOOLS: return tools_key(s, key, now);
    case APP: return app_key(s, key, now) || noted;
    case CAMERA: return camera_key(s, key, now);
    case QR_TEXT:
        if (key != HS_BACK && key != HS_LEFT && key != HS_LEFT_SOFT) return false;
        s->page = CAMERA;
        code.until = now; // If it's still there, the camera reads it again
        return true;
    default: return false;
    }
}

bool os_rains(const struct phone *s)
{
    return setting(SET_theme) == UI_MATRIX && setting(SET_rain) && !os_urgent(s) && !os_power && !s->leaving &&
           (s->closed || (s->page == HOME && !s->locked && !sim_front(s)));
}


void os_rain_start(int64_t now)
{
    raining = false;
    rain_from = now;
    seed = (uint32_t)now * 2654435761U | 1;
}

// The lines at the end sit on top of the moving streams. Put them back each time.
static uint16_t strip[UI_W * (LIVE_H + CALLING_H)];
static int strip_y, strip_h, lowest;

void os_rain(const struct phone *s, int64_t now)
{
    clock_text(rain_next, sizeof rain_next, now + RAIN_AHEAD_MS);
    rain(ui_frame(), (uint32_t)(now - rain_from), s->closed);
    memcpy(ui_frame() + strip_y*UI_W, strip, sizeof *strip * UI_W * strip_h);
}

static void fill_status(const struct phone *s)
{
    const struct power_snapshot *p = &s->power;
    bool high = power_above_design(p);
    const struct device_state *h = &os_hardware;
    ui_status.battery = h->battery >= 0 ? h->battery : p->capacity >= 0 && p->capacity <= 100 && p->present != 0 ? p->capacity : -1;
    ui_status.charging = h->charging == 1 || h->full == 1 || p->usb_online == 1 || p->status == POWER_CHARGING;
    struct phone_status cell;
    phone_status(&cell);
    // Without the device service only the modem can tell.
    ui_status.flight = h->connected ? radio_on(DEVICE_FLIGHT) : cell.known && !cell.radio;
    ui_status.signal = cell.signal < 0 || !cell.known ? -1 : (cell.signal + 24) / 25;
    ui_status.silent = setting(SET_profile) != 0;
    ui_status.notice = high ? p->usb_online == 1 ? T("UNPLUG USB") : T("HIGH VOLTAGE") : s->notice;
    ui_status.notice_alert = high;
    // The cover has a line for it instead.
    bool signs = !s->closed && (s->locked ? setting(SET_lock_notices) : s->page == HOME);
    ui_status.waiting_count = signs ? notices_signs(ui_status.waiting) : 0;
    ui_status.network = s->page == HOME && sim_locked() ? T("SIM locked") : NULL;
}

static void tool_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = tool_name(i);
}

// A line over the lower end of the screen. What lies under it on Home stays as well.
static void draw_strip(int y, int h)
{
    ui_fill(0, y, UI_W, h, UI_BG);
    ui_fill(0, y, UI_W, 1, UI_LINE);
    strip_y = y;
    if (strip_h < h) strip_h = h;
}

static void draw_line(int bottom, enum ui_icon icon, const char *text)
{
    draw_strip(bottom - CALLING_H, CALLING_H);
    ui_icon(UI_PAD, strip_y + 6, UI_M, icon, UI_ACCENT);
    ui_text(UI_PAD + 32, strip_y + (CALLING_H - ui_height(UI_SMALL))/2 + 1, UI_W - 2*UI_PAD - 32, UI_LEFT, UI_SMALL, UI_INK, text);
}

static void draw_home(const struct phone *s, int64_t now)
{
    bool matrix = os_rains(s);
    if (matrix) clock_text(rain_time, sizeof rain_time, now);
    int bottom = s->closed ? UI_COVER_H : UI_BOTTOM;
    // What plays is the lowest line.
    struct running r = {0};
    int plays = runs(&r) ? CALLING_H : 0;
    if (plays) draw_line(bottom, r.icon, r.text);
    int notice = s->closed ? notices_newest(bottom - plays) : notices_live(bottom - plays);
    lowest = plays ? plays : notice;
    strip_h = plays + notice;
    strip_y = bottom - strip_h;
    if (!matrix) home_clock(s->closed ? 52 : plays && notice ? 66 : 86, now);
    if (s->closed) return;
    // The other themes have the date below the clock. One that isn't set shows that itself.
    char date[28] = "";
    if (matrix && *rain_time != '-') date_text(date, sizeof date, now);
    ui_keys_around("Tools", date, music() ? N_("Music|softkey") : N_("Camera|softkey"));
}

bool os_noted(void) { return strip_h > 0; }
int os_note_top(void) { return strip_h ? strip_y : ui_page_end(); }

// Where a note over the page ends: above the keys, if there are any.
static int note_bottom(const struct phone *s)
{
    if (s->closed) return UI_COVER_H;
    return s->page == APP && s->app[0] == &web_app && !s->call && !s->popup && !s->locked && web_app_tall() ? UI_H : ui_page_end();
}

// A note takes the place of the lowest line, and leaves the others.
static int note_h(void) { return lowest ? lowest : CALLING_H; }

static void draw_volume(const struct phone *s)
{
    int h = note_h(), y = note_bottom(s) - h, level = setting(SET_media_volume);
    // The part of the phone that makes sound isn't running, as in its first seconds.
    bool none = os_hardware.connected && os_hardware.volume[DEVICE_MEDIA] < 0;
    draw_strip(y, h);
    ui_icon(UI_PAD, y + (h - 24)/2 + 1, UI_M, !level || none ? UI_ICON_MUTE : UI_ICON_VOLUME, UI_ACCENT);
    if (none) ui_text(UI_PAD + 34, y + (h - ui_height(UI_SMALL))/2 + 1, UI_W - 2*UI_PAD - 34, UI_LEFT, UI_SMALL, UI_INK, T("No sound right now"));
    else ui_bar(UI_PAD + 34, y + (h - 12)/2 + 1, UI_W - 2*UI_PAD - 34, 12, level, 100);
    strip_y = note_bottom(s) - strip_h;
}

static void draw_banner(const struct phone *s, int64_t now)
{
    int h = note_h(), y = note_bottom(s) - h;
    if (!notices_banner(s, y, h, now)) return;
    if (strip_h < h) strip_h = h;
    strip_y = note_bottom(s) - strip_h;
}

static void draw_camera(const struct phone *s)
{
    const char *opens = NULL;
    if (code_shows(s)) {
        bool wifi = code.kind == WIFI_CODE;
        int skip = !wifi && !strncmp(code.text, "https://", 8) ? 8 : 0; // More of the address fits
        draw_line(UI_BOTTOM, wifi ? UI_ICON_WIFI : UI_ICON_QR,
                  *code.text ? code.text + skip : wifi ? T("Wi-Fi") : T("Unsupported code"));
        lowest = CALLING_H;
        if (code.kind != OTHER_CODE) opens = wifi && *code.text ? N_("Join") : N_("Show");
    }
    if (s->camera == VIEW_LIVE) ui_keys("Back", "Capture", opens);
    else if (s->camera == VIEW_REVIEW) ui_keys("Back", "Retake", opens);
    else {
        ui_empty(UI_ICON_CAMERA, s->camera == VIEW_OPENING ? "Opening camera" : "Camera unavailable", NULL);
        ui_keys("Back", s->camera == VIEW_ERROR ? "Retry" : NULL, NULL);
    }
}

static void draw_page(const struct phone *s, int64_t now)
{
    switch (s->page) {
    case TOOLS:
        look_at_tools(s);
        ui_list_draw(&tools, 1, tool_row, NULL);
        ui_keys("Back", "Open", NULL);
        break;
    case CAMERA: draw_camera(s); break;
    case QR_TEXT:
        ui_para(UI_PAD, UI_TOP + 12, UI_W - 2*UI_PAD, UI_LEFT, UI_BODY, UI_INK, code.text);
        ui_keys("Back", NULL, NULL);
        break;
    case APP: s->app[0]->draw(now); break;
    case PROBE:
        ui_text(0, 60, UI_W, UI_CENTRE, UI_BOLD, UI_INK, "OpenFlip " OPENFLIP_VERSION);
        ui_text(0, 92, UI_W, UI_CENTRE, UI_BODY, UI_ACCENT, "Nokia 2720 Flip");
        ui_para(UI_PAD, 150, UI_W - 2*UI_PAD, UI_CENTRE, UI_BODY, UI_INK,
                T("Press a key, then close and reopen the lid. Watch the bar above."));
        ui_text(0, 262, UI_W, UI_CENTRE, UI_SMALL, UI_MUTED, T("Powers off after 2 minutes"));
        break;
    default: break;
    }
}

static void leave_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = T(leave_names[i]);
}

static void leave_draw(void)
{
    int top = ui_list_top(leave_list.count);
    ui_icon((UI_W - 36)/2, (UI_TOP + top - 36)/2, UI_L, UI_ICON_POWER, UI_ACCENT);
    ui_list_draw_in(&leave_list, 1, top, UI_BOTTOM, leave_row, NULL);
    ui_keys("Cancel", "Choose", NULL);
}

// Until the phone goes dark.
static void leaving_draw(void)
{
    if (os_power == OS_ERASE) ui_empty(UI_ICON_WARNING, "Erasing", T("The phone starts again as new."));
    else if (os_power == OS_RESTART) ui_empty(UI_ICON_RESTART, "Restarting", T("It takes about half a minute."));
    else ui_empty(UI_ICON_POWER, "Powering off", T("Hold End to turn it on again."));
}

void os_draw(const struct phone *s, int64_t now)
{
    if (s->page == SPLASH) return;
    phone = s;
    last_now = now;
    ui_theme(setting(SET_theme), setting(SET_large_text));
    fill_status(s);
    strip_h = lowest = 0;
    const char *title = NULL;
    if (!s->closed && s->popup) title = s->popup->name;
    else if (!s->closed && !s->call && !s->locked && !s->leaving)
        title = s->page == TOOLS ? N_("Tools") : s->page == CAMERA ? N_("Camera") :
                s->page == QR_TEXT ? N_("QR code") : s->page == APP ? s->app[0]->name : NULL;
    ui_begin(s->closed, os_power ? NULL : T(title));
    if (os_power) {
        leaving_draw();
        ui_end();
        return;
    }
    if (s->call) {
        calls_draw(s->closed, now);
    } else if (hardware_empty()) hardware_empty_draw();
    else if (s->popup) s->popup->draw(now);
    else if (s->leaving) leave_draw();
    else if (s->closed) draw_home(s, now);
    else if (s->locked && s->emergency) emergency_draw();
    else if (s->locked) lock_draw(now);
    else if (sim_front(s)) sim_draw();
    else if (s->page == HOME) draw_home(s, now);
    else draw_page(s, now);
    if (!os_urgent(s) && !(s->page == APP && s->app[0] == &notices_app)) draw_banner(s, now);
    if (!s->closed && !os_urgent(s) && (s->emergency || (s->page == APP && !sim_front(s)))) calls_note(now);
    if (!os_urgent(s) && now < volume_until) draw_volume(s);
    ui_end();
    if (!os_rains(s)) return;
    memcpy(strip, ui_frame() + strip_y*UI_W, sizeof *strip * UI_W * strip_h);
    os_rain(s, now);
}

int64_t os_next(const struct phone *s, int64_t now)
{
    int64_t next = APP_IDLE;
    if (s->call) return calls_next(now);
    if (s->popup) return s->popup->next ? s->popup->next(now) : APP_IDLE;
    bool clock = s->closed || s->locked || s->page == HOME;
    if (clock) next = now + 60000 - wall_clock(now) % 60000;
    if (!s->closed && s->locked && lock_next(now) < next) next = lock_next(now);
    if (!s->closed && !s->locked && s->page == APP && s->app[0]->next) next = s->app[0]->next(now);
    if (volume_until > now && volume_until < next) next = volume_until;
    if (calls_note_due(now) < next) next = calls_note_due(now);
    return next;
}

// One timer per character or blink edge. Avoid continuous early-boot redraws.
// No version: the bootloader holds the last of these frames and isn't updated.
#define CAPTION "OpenFlip"
enum { TYPE_STEP_MS = 34, CURSOR_HALF_MS = 540, LETTERS = sizeof CAPTION - 1, TYPE_MS = TYPE_STEP_MS*LETTERS };
_Static_assert(LETTERS <= 30, "splash caption must fit the display");

int os_splash(int age)
{
    int n = age < TYPE_MS ? age / TYPE_STEP_MS : LETTERS;
    char caption[sizeof CAPTION] = {0};
    memcpy(caption, CAPTION, n);
    bool cursor = age < TYPE_MS || ((age - TYPE_MS) / CURSOR_HALF_MS) % 2 == 0;
    ui_splash(caption, (UI_W - LETTERS*7 - 6)/2, cursor);
    int next = age < TYPE_MS ? (n+1) * TYPE_STEP_MS : TYPE_MS + ((age - TYPE_MS) / CURSOR_HALF_MS + 1)*CURSOR_HALF_MS;
    return next < OS_SPLASH_MS ? next : OS_SPLASH_MS;
}
