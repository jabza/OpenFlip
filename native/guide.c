// The first start. One question to a page, and each can wait except the
// language. The right softkey always goes on, and the centre key does what the
// page is about. The pages for Wi-Fi, the city, the clock and the PIN are those
// of Settings: this only leads from one to the next.
#include "guide.h"
#include "big.h"
#include "hardware.h"
#include "home.h"
#include "lang.h"
#include "lock.h"
#include "networks.h"
#include "phone/phone.h"
#include "platform.h"
#include "zone-hint.h"

enum step { LANGUAGE, MOBILE, WIFI, CITY, PIN, READY };
static enum step step;
static struct ui_list languages;
static const struct app *inside;     // One of Settings' pages in front
static bool city_chosen, was_online;

static bool online(void) { return os_hardware.wifi == DEVICE_ONLINE; }
static bool mobile(void)
{
    struct phone_status s;
    phone_status(&s);
    return s.known && s.radio;
}

static void enter(const struct app *app, const char *page, int64_t now)
{
    inside = app;
    app->open(now);
    if (page) app->show(page);
}

static void leave(void)
{
    if (inside && inside->close) inside->close();
    inside = NULL;
}

// Joining a network answers the page.
static void joined(void)
{
    bool now = online();
    if (now && !was_online && inside == &wifi_app) leave();
    was_online = now;
}

static enum app_action move(int way)
{
    step = (enum step)((int)step + way);
    if (step == MOBILE && mobile()) step = (enum step)((int)step + way);
    int hint = step == CITY && !city_chosen ? phone_zone_hint() : -1;
    if (hint >= 0) setting_set(SET_time_zone, hint);
    return APP_DRAW;
}

static enum app_action finish(void)
{
    setting_set(SET_guided, 1);
    return APP_BACK;
}

static enum app_action language_key(enum handset_key k)
{
    languages.count = lang_count();
    if (!ui_list_key(&languages, k)) return APP_IGNORED;
    setting_set(SET_language, lang_number(languages.selected)); // Everything changes at once
    return APP_DRAW;
}

static enum app_action key(enum handset_key k, int64_t now)
{
    joined();
    if (inside) {
        enum app_action did = inside->key(k, now);
        if (did != APP_BACK) return did;
        leave();
        // A PIN answers the page, so go on.
        return step == PIN && lock_enabled() ? move(1) : APP_DRAW;
    }
    if (k == HS_CALL) {
        app_go(&phone_app); // Also for an emergency
        return APP_DRAW;
    }
    // Where the centre key has nothing of its own to do it goes on as well.
    bool on = k == HS_RIGHT_SOFT || k == HS_RIGHT;
    if (k == HS_OK && (step == LANGUAGE || step == READY || (step == PIN && lock_enabled()))) on = true;
    if (!on && step == LANGUAGE) return language_key(k);
    if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) return move(-1);
    if (!on && k != HS_OK) return APP_IGNORED;
    switch (step) {
    case MOBILE:
        if (!on) {
            radio_set(DEVICE_FLIGHT, false);
            phone_radio(true);
        }
        return move(1);
    case WIFI:
        if (on) return move(1);
        enter(&wifi_app, NULL, now);
        return APP_DRAW;
    case CITY:
        city_chosen = true;
        if (!on) enter(&settings_app, "city", now);
        else if (!wall_clock(now)) enter(&settings_app, "clock", now);
        else return move(1);
        return APP_DRAW;
    case PIN:
        if (on) return move(1);
        enter(&settings_app, "pin", now);
        return APP_DRAW;
    case READY: return finish();
    default: return move(1);
    }
}

static void row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = lang_name(i);
}

static void progress(void)
{
    enum { GAP = 6, W = (UI_W - 2*UI_PAD - (READY - 1)*GAP) / READY };
    for (int i = 0; i < READY; ++i)
        ui_fill(UI_PAD + i*(W + GAP), UI_TOP + 8, W, 3, i <= (int)step ? UI_ACCENT : UI_LINE);
}

static void page(enum ui_icon icon, const char *title, const char *text)
{
    ui_icon((UI_W - 36)/2, 76, UI_L, icon, UI_ACCENT);
    int y = big_para(128, UI_INK, title);
    ui_para(UI_PAD*2, y + 10, UI_W - UI_PAD*4, UI_CENTRE, UI_SMALL, UI_MUTED, text);
}

static void draw(int64_t now)
{
    joined();
    if (inside) {
        ui_title(T(inside->name));
        inside->draw(now);
        return;
    }
    if (step != READY) progress();
    switch (step) {
    case LANGUAGE:
        big_para(66, UI_ACCENT, T("Hello"));
        languages.count = lang_count();
        ui_list_draw_in(&languages, 1, 116, UI_BOTTOM, row, NULL);
        ui_keys(NULL, NULL, "Next");
        break;
    case MOBILE:
        page(UI_ICON_PHONE, T("Calls and texts"), T("They need the mobile network. Flight mode turns it off again."));
        ui_keys("Back", "Turn on", "Not now");
        break;
    case WIFI:
        if (online()) page(UI_ICON_WIFI, os_hardware.wifi_name, T("Connected"));
        else page(UI_ICON_WIFI, T("Wi-Fi"), T("For the browser and updates. Calls and texts work without it."));
        ui_keys("Back", online() ? "Change" : "Choose", online() ? "Next" : "Skip");
        break;
    case CITY: {
        char time[16];
        clock_text(time, sizeof time, now);
        ui_text(0, 62, UI_W, UI_CENTRE, UI_DIGITS, UI_INK, time);
        int y = big_para(144, UI_ACCENT, home_zone_city(setting(SET_time_zone)));
        ui_para(UI_PAD*2, y + 10, UI_W - UI_PAD*4, UI_CENTRE, UI_SMALL, UI_MUTED, T("The nearest city sets the time zone."));
        ui_keys("Back", "Change", "Next");
        break;
    }
    case PIN:
        page(UI_ICON_LOCK, T("Screen lock"), lock_enabled() ? T("PIN set") : T("A PIN keeps your messages and contacts private."));
        ui_keys("Back", lock_enabled() ? NULL : "Set PIN", lock_enabled() ? "Next" : "Skip");
        break;
    default:
        page(UI_ICON_CHECK, T("Ready"), T("Hold the side button for the torch. The End key brings you Home from anywhere."));
        ui_keys("Back", NULL, "Start");
    }
}

static int64_t next(int64_t now)
{
    if (inside) return inside->next ? inside->next(now) : APP_IDLE;
    return step == CITY ? now + 60000 - wall_clock(now) % 60000 : APP_IDLE;
}
static bool typing(void) { return inside && inside->typing && inside->typing(); }

static void open(int64_t now)
{
    (void)now;
    step = LANGUAGE;
    city_chosen = false;
    inside = NULL;
    for (int i = 0; i < lang_count(); ++i) if (lang_number(i) == setting(SET_language)) languages.selected = i;
}

const struct app guide_app = {
    .name = N_("Welcome"), .open = open, .close = leave, .key = key, .draw = draw, .next = next, .typing = typing
};
