// The Settings tool. Most pages are the tables below. A page of its own kind,
// such as the PIN or the clock, brings its own key and draw functions.
#define _POSIX_C_SOURCE 200809L
#include "brand.h"
#include "home.h"
#include "lang.h"
#include "lock.h"
#include "networks.h"
#include "os.h"
#include "platform.h"
#include "settings.h"
#include "sim.h"
#include "time-entry.h"
#include "tones.h"
#include "tools/places.h"
#include "ui.h"
#include "when.h"
#include "zone-hint.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

enum page_id {
    P_ROOT, P_NETWORK, P_SOUND, P_DISPLAY, P_KEYS, P_LOCK, P_TIME, P_SYSTEM, P_HOTSPOT, P_PLACE, P_TABLES,
    P_CHOICE = P_TABLES, P_ZONE, P_TOOLS, P_TOOL, P_LEVEL, P_TEXT, P_PIN, P_CLOCK, P_CODE, P_ABOUT, P_CONFIRM
};
enum kind { OPEN, TOGGLE, CHOICE, LEVEL, TEXT, DO, INFO, UPDATE_NOW, SWITCH, TO_APP };
struct item {
    enum kind kind;
    const char *text;
    int id;                       // page, setting or text
    const void *more;             // struct choice, range, onoff or app
    const char *(*tag)(void);
    const char *(*blocked)(void); // why not now, or NULL
    void (*run)(int64_t now);
};
struct choice {
    const char *title;
    int count;                    // 0 is as many as there are languages
    const char *const *names;
    const int *values;
    const char *(*name)(int);
    int (*value)(int);
    enum alert sound;
};
struct onoff { bool (*get)(void); void (*set)(bool on); }; // Kept by a service
struct range { const char *title; enum ui_icon icon; int step, max; const char *unit; enum alert sound; };

// Where we are. Each page keeps its place in its list.
static struct place { enum page_id page; struct ui_list list; const struct item *item; int before; } stack[6];
static int top;
static const char *note;
static int64_t note_until, quiet_at;
static char text[TEXT_SIZE];
static struct ui_editor editor;
static struct place *here(void) { return &stack[top]; }

static void say(const char *what, int64_t now)
{
    note = what;
    note_until = now + 2500;
}

static void go(enum page_id page, const struct item *item)
{
    if (top + 1 == COUNT(stack)) return;
    stack[++top] = (struct place){ .page = page, .item = item };
}

static void play(enum alert alert, int64_t now)
{
    if (!alert) return;
    alert_stop();
    alert_play(alert);
    quiet_at = now + 4000;
}

static void hush(void)
{
    if (quiet_at) alert_stop();
    quiet_at = 0;
}

// --- Values shown at the right ---------------------------------------------

static const char *on_off(bool on) { return on ? T("On") : T("Off"); }
static const char *hotspot_tag(void)
{
    return os_hardware.hotspot == DEVICE_STARTING ? T("Starting") : os_hardware.hotspot == DEVICE_FAILED ? T("Failed") :
           on_off(radio_on(DEVICE_HOTSPOT));
}
static const char *pin_tag(void) { return on_off(lock_enabled()); }
static const char *zone_tag(void) { return home_zone_city(setting(SET_time_zone)); }
static const char *key_tag(enum home_key key)
{
    const struct tool *t = tool_at(home_key_tool(key));
    return t ? T(t->name) : T("Nothing");
}
static const char *up_tag(void) { return key_tag(HOME_UP); }
static const char *left_tag(void) { return key_tag(HOME_LEFT); }
static const char *right_tag(void) { return key_tag(HOME_RIGHT); }
static const char *battery_tag(void)
{
    static char out[40];
    if (ui_status.battery < 0) return T("Unknown");
    int stop = os_hardware.charge_stop;
    snprintf(out, sizeof out, stop == 2 ? T("%d%%, too warm") : stop == 1 ? T("%d%%, too cold") :
             ui_status.charging ? T("%d%%, charging") : "%d%%", ui_status.battery);
    return out;
}
static const char *clock_tag(void)
{
    static char out[12];
    clock_text(out, sizeof out, os_now());
    return out;
}
static const char *no_password(void) { return *setting_text(TEXT_hotspot_password) ? "" : T("None|password"); }

// The phone service keeps these, so that they hold without the screens too.
static struct phone_status cell(void)
{
    struct phone_status out;
    phone_status(&out);
    return out;
}
// A new phone starts like this, with the modem off.
static bool flight(void) { return radio_on(DEVICE_FLIGHT) || (cell().known && !cell().radio); }
static void flight_set(bool on)
{
    radio_set(DEVICE_FLIGHT, on);
    phone_radio(!on);
}
static bool data(void) { return cell().data > PHONE_DATA_OFF; }
static bool abroad(void)
{
    struct phone_apn apn;
    return phone_apn(&apn) && apn.roaming;
}
static void abroad_set(bool on)
{
    struct phone_apn apn;
    if (!phone_apn(&apn)) return;
    apn.roaming = on;
    phone_apn_save(&apn);
}
static const char *no_service(void) { return cell().known ? NULL : N_("Not available yet"); }
static bool sharing(void) { return radio_on(DEVICE_HOTSPOT); }
static void tell_hotspot(void)
{
    device_hotspot(os_device, setting_text(TEXT_hotspot_name), setting_text(TEXT_hotspot_password));
}
static void share(bool on)
{
    if (on) tell_hotspot();
    radio_set(DEVICE_HOTSPOT, on);
}
static const char *in_flight(void) { return flight() ? N_("Turn flight mode off first") : no_service(); }
static const char *no_data(void) { return in_flight() ? in_flight() : data() ? NULL : N_("Turn mobile data on first"); }
static const char *no_hotspot(void) { return sharing() ? NULL : no_data() ? no_data() : hardware_missing(); }
static const char *sim_tag(void)
{
    static const char *const names[] = { N_("No SIM"), N_("Locked"), N_("Ready|SIM"), N_("Blocked") };
    struct phone_status s = cell();
    return s.known && s.sim >= 0 && s.sim < COUNT(names) ? T(names[s.sim]) : T("Unknown");
}
static const char *sim_fine(void) { return sim_locked() ? NULL : N_("The SIM doesn't ask for a PIN"); }
static void unlock_sim(int64_t now) { (void)now; sim_ask(); }
static const char *not_english(void) { return strcmp(lang_code(), "en") ? N_("Only in English so far") : NULL; }
static const char *no_pin(void) { return lock_enabled() ? NULL : N_("Set a PIN first"); }
static const char *not_matrix(void) { return setting(SET_theme) == UI_MATRIX ? NULL : N_("Only in the Matrix theme"); }

// --- Updates -----------------------------------------------------------------

static const char *update_tag(void)
{
    static char out[UPDATE_LABEL];
    update_label(&os_update, out);
    return out;
}
static const char *system_tag(void) { return os_update.state == UPDATE_READY ? T("Update ready") : ""; }
static bool update_auto(void) { return os_update.automatic; }
static void update_auto_set(bool on) { os_update_send(on ? UPDATE_AUTOMATIC_ON : UPDATE_AUTOMATIC_OFF); }
static const char *no_updates(void) { return os_update.known && os_update_send ? NULL : N_("Not available yet"); }
// What OK does on the row.
static const char *update_key(void)
{
    enum update_request action = update_action(&os_update);
    return no_updates() ? NULL : action == UPDATE_CHECK ? N_("Check") : action == UPDATE_INSTALL ? N_("Download") :
           action == UPDATE_RESTART ? N_("Restart") : NULL;
}

// --- PIN -------------------------------------------------------------------

static struct { enum { PIN_SET, PIN_REMOVE } want; enum { PIN_OLD, PIN_NEW, PIN_AGAIN } step; char first[PIN_MAX + 1], digits[PIN_MAX + 1]; const char *wrong; } pin;

static void pin_begin(int want)
{
    memset(&pin, 0, sizeof pin);
    pin.want = want;
    pin.step = lock_enabled() ? PIN_OLD : PIN_NEW;
    go(P_PIN, NULL);
}
static void pin_change(int64_t now) { (void)now; pin_begin(PIN_SET); }
static void pin_remove(int64_t now) { (void)now; pin_begin(PIN_REMOVE); }

static bool pin_key(enum handset_key key, int64_t now)
{
    int n = (int)strlen(pin.digits);
    if (key == HS_LEFT_SOFT || (key == HS_BACK && !n)) {
        memset(&pin, 0, sizeof pin);
        --top;
        return true;
    }
    if (ui_digits_key(pin.digits, PIN_MAX, key)) {
        pin.wrong = NULL;
        return true;
    }
    if (key != HS_OK || n < PIN_MIN) return false;
    pin.wrong = NULL;
    if (pin.step == PIN_OLD) {
        enum lock_answer answer = lock_try(pin.digits, now);
        if (answer != LOCK_RIGHT) pin.wrong = answer == LOCK_WAIT ? N_("Too many tries. Wait a little.") : N_("Wrong PIN");
        else if (pin.want == PIN_REMOVE) {
            lock_clear();
            memset(&pin, 0, sizeof pin);
            --top;
            say("PIN removed", now);
            return true;
        } else pin.step = PIN_NEW;
    } else if (pin.step == PIN_NEW) {
        strcpy(pin.first, pin.digits);
        pin.step = PIN_AGAIN;
    } else if (strcmp(pin.first, pin.digits)) {
        pin.wrong = N_("Those were different. Start again.");
        pin.step = PIN_NEW;
    } else {
        say(lock_set(pin.digits) ? "PIN set" : "The PIN could not be saved", now);
        memset(&pin, 0, sizeof pin);
        --top;
        return true;
    }
    memset(pin.digits, 0, sizeof pin.digits);
    return true;
}

static void pin_draw(void)
{
    static const char *const ask[] = { N_("Your PIN now"), N_("New PIN"), N_("New PIN again") };
    int n = (int)strlen(pin.digits);
    ui_icon((UI_W - 36)/2, 64, UI_L, UI_ICON_LOCK, UI_ACCENT);
    ui_text(0, 120, UI_W, UI_CENTRE, UI_BOLD, UI_INK, T(ask[pin.step]));
    ui_dots(158, n, n > PIN_MIN ? n : PIN_MIN);
    ui_para(UI_PAD*2, 194, UI_W - UI_PAD*4, UI_CENTRE, UI_SMALL, pin.wrong ? UI_ALERT : UI_MUTED,
            pin.wrong ? T(pin.wrong) : pin.step == PIN_NEW ? T("4 to 8 digits. There is no way in without it.") : NULL);
    ui_keys("Cancel", n >= PIN_MIN ? "Done" : NULL, n ? "Delete" : NULL);
}

// --- Clock -----------------------------------------------------------------

static struct time_entry entry;    // With the date behind it
static struct tm date;
enum { DAY, MONTH, YEAR, DATE_PARTS };
static int *const parts[DATE_PARTS] = { &date.tm_mday, &date.tm_mon, &date.tm_year };

static void clock_begin(int64_t now)
{
    time_t wall = (time_t)(wall_clock(now) / 1000);
    localtime_r(&wall, &date);
    if (date.tm_year < 126) date = (struct tm){ .tm_year = 127, .tm_mday = 1 };
    time_entry_open(&entry, date.tm_hour, date.tm_min, DATE_PARTS);
    go(P_CLOCK, NULL);
}

static int part_low(int part) { return (const int[]){ 1, 0, 126 }[part]; }
static int part_high(int part)
{
    if (part != DAY) return part == MONTH ? 11 : 199;
    struct tm end = { .tm_year = date.tm_year, .tm_mon = date.tm_mon + 1, .tm_hour = 12 };
    mktime(&end); // Day 0 of the next month
    return end.tm_mday;
}

static bool date_key(enum handset_key key)
{
    int part = entry.field - entry.own;
    if (part < 0) return false;
    int low = part_low(part), high = part_high(part), *value = parts[part];
    if (key == HS_UP) *value = *value >= high ? low : *value + 1;
    else if (key == HS_DOWN) *value = *value <= low ? high : *value - 1;
    else if (key >= HS_DIGIT_0 && key <= HS_DIGIT_9) {
        // The second digit completes a field and moves on.
        int digit = key - HS_DIGIT_0, shift = part == MONTH ? 1 : part == YEAR ? -100 : 0;
        int next = entry.typed ? (*value + shift) % 10 * 10 + digit - shift : digit - shift;
        bool full = entry.typed || (digit * 10 - shift > high && digit - shift >= low);
        *value = next > high ? high : next;
        entry.typed = !full;
        if (!full) return true;
        if (*value < low) *value = low;
        entry.field = (entry.field + 1) % entry.all;
    } else return false;
    entry.typed = false;
    return true;
}

static void clock_save(int64_t now)
{
    struct tm t = date;
    t.tm_hour = time_entry_hour(&entry);
    t.tm_min = entry.minute;
    t.tm_sec = 0;
    t.tm_isdst = -1;
    // Or the network would soon set it back. At the first start there is none yet.
    bool follows = setting(SET_time_auto) && top;
    if (!clock_set((int64_t)mktime(&t) * 1000)) say("The clock could not be set", now);
    else if (follows) {
        setting_set(SET_time_auto, 0);
        say("Clock set. Automatic is off now.", now);
    } else say("Clock set", now);
    --top;
}

static bool clock_key(enum handset_key key, int64_t now)
{
    // A half-typed date, such as day 0, becomes a real one first.
    if (key < HS_DIGIT_0 || key > HS_DIGIT_9)
        for (int i = 0; i < DATE_PARTS; ++i) if (*parts[i] < part_low(i)) *parts[i] = part_low(i);
    if (key == HS_LEFT_SOFT || key == HS_BACK) --top;
    else if (key == HS_OK) clock_save(now);
    else if (!date_key(key) && !time_entry_key(&entry, key)) return false;
    if (date.tm_mday > part_high(DAY)) date.tm_mday = part_high(DAY);
    return true;
}

static void clock_draw(void)
{
    static const short left[] = { 24, 86, 150 }, width[] = { 48, 50, 66 };
    int y = time_entry_draw(&entry, 76) + 28;
    for (int i = 0; i < DATE_PARTS; ++i) {
        char part[16];
        bool on = i == entry.field - entry.own;
        if (on && entry.typed) snprintf(part, sizeof part, i == YEAR ? "20%d" : "%d", (*parts[i] + (i == MONTH)) % 10);
        else if (i == MONTH) snprintf(part, sizeof part, "%s", when_month(date.tm_mon));
        else snprintf(part, sizeof part, i == YEAR ? "%d" : "%02d", *parts[i] + (i == YEAR ? 1900 : 0));
        if (on) ui_select(left[i], y, width[i], 40);
        ui_text(left[i], y + (40 - ui_height(UI_BOLD))/2, width[i], UI_CENTRE, UI_BOLD, on ? UI_ON_SELECT : UI_INK, part);
    }
    ui_keys("Cancel", "Save", NULL);
}

// --- Hotspot ---------------------------------------------------------------

static void hotspot_begin(void)
{
    // Ready before it is first switched on. Ten of 32 signs are 50 bits.
    if (!*setting_text(TEXT_hotspot_name)) setting_text_set(TEXT_hotspot_name, "OpenFlip");
    if (*setting_text(TEXT_hotspot_password)) return;
    unsigned char random[10];
    char out[11] = {0};
    random_bytes(random, sizeof random);
    for (int i = 0; i < 10; ++i) out[i] = "abcdefghijkmnpqrstuvwxyz23456789"[random[i] & 31];
    setting_text_set(TEXT_hotspot_password, out);
}

static void code_draw(void)
{
    // The format that phone cameras read. Four signs need a backslash.
    char code[32 + 2*2*TEXT_SIZE];
    int n = snprintf(code, sizeof code, "WIFI:T:WPA;S:");
    for (int part = 0; part < 2; ++part) {
        for (const char *c = setting_text(part ? TEXT_hotspot_password : TEXT_hotspot_name); *c; ++c) {
            if (strchr("\\;,:\"", *c)) code[n++] = '\\';
            code[n++] = *c;
        }
        n += snprintf(code + n, sizeof code - n, part ? ";;" : ";P:");
    }
    int y = ui_qr(code);
    y = ui_text(UI_PAD, y, UI_W - 2*UI_PAD, UI_CENTRE, UI_BOLD, UI_INK, setting_text(TEXT_hotspot_name));
    ui_text(UI_PAD, y, UI_W - 2*UI_PAD, UI_CENTRE, UI_BODY, UI_INK, setting_text(TEXT_hotspot_password));
    ui_keys("Back", NULL, NULL);
}

// --- Confirmations ---------------------------------------------------------

static void update_restart(void) { os_update_send(UPDATE_RESTART); }
static void lookup_on(void) { device_location_lookup(os_device, true); }
static void places_forget(void)
{
    spots_forget();
    device_location_forget(os_device);
}
static const struct question { enum ui_icon icon; const char *ask, *detail, *yes; enum os_power power; void (*run)(void); } questions[] = {
    { UI_ICON_RESTART, N_("Restart the phone?"), N_("It takes about half a minute."), N_("Restart"), OS_RESTART, NULL },
    { UI_ICON_POWER, N_("Power off?"), N_("Calls, messages and alarms stop until you turn it on again."), N_("Power off"), OS_POWER_OFF, NULL },
    { UI_ICON_WARNING, N_("Erase everything?"), N_("Contacts, messages, notes, sign-ins and settings are deleted. This can't be undone."), N_("Erase"), OS_ERASE, NULL },
    { UI_ICON_UPDATE, N_("Restart to update?"), N_("It takes about a minute. If the new version doesn't start, the old one comes back."), N_("Restart"), OS_STAY_ON, update_restart },
    { UI_ICON_PIN, N_("Look up online?"), N_("The phone asks BeaconDB about Wi-Fi and masts nearby that it doesn't know yet. No names are sent. It finds you sooner, also indoors."), N_("Turn on"), OS_STAY_ON, lookup_on },
    { UI_ICON_PIN, N_("Forget places?"), N_("The phone forgets where you went last and which Wi-Fi is where. Home and Work stay."), N_("Forget"), OS_STAY_ON, places_forget },
};
static const struct question *question;
static void restart(int64_t now) { (void)now; question = &questions[0]; go(P_CONFIRM, NULL); }
static void power_off(int64_t now) { (void)now; question = &questions[1]; go(P_CONFIRM, NULL); }
static void erase(int64_t now) { (void)now; question = &questions[2]; go(P_CONFIRM, NULL); }
static void forget(int64_t now) { (void)now; question = &questions[5]; go(P_CONFIRM, NULL); }

// Whether the phone may ask others what is near it. The owner says so again each time it's turned on.
static bool lookup(void) { return os_hardware.location_lookup == 1; }
static void lookup_set(bool on)
{
    if (!on) device_location_lookup(os_device, false);
    else question = &questions[4], go(P_CONFIRM, NULL);
}

// --- Tables ----------------------------------------------------------------

static const char *const profiles[] = { N_("Sound"), N_("Vibrate only"), N_("Silent") };
static const char *const themes[] = { "Matrix", "One Bit", "Minimal" };
static const char *const screen_names[] = { N_("15 seconds"), N_("30 seconds"), N_("1 minute"), N_("2 minutes"), N_("5 minutes") };
static const int screen_values[] = { 15, 30, 60, 120, 300 };
static const char *const cover_names[] = { N_("3 seconds"), N_("6 seconds"), N_("10 seconds"), N_("20 seconds") };
static const int cover_values[] = { 3, 6, 10, 20 };
static const char *const after_names[] = { N_("At once"), N_("After 1 minute"), N_("After 5 minutes"), N_("After 15 minutes") };
static const struct choice profile = { .title = N_("Profile"), .count = 3, .names = profiles, .sound = ALERT_MESSAGE };
static const struct choice theme = { .title = N_("Theme"), .count = UI_THEMES, .names = themes };
static const struct choice language = { .title = N_("Language"), .name = lang_name, .value = lang_number };
static const struct choice screen = { .title = N_("Screen off"), .count = 5, .names = screen_names, .values = screen_values };
static const struct choice cover = { .title = N_("Outside clock"), .count = 4, .names = cover_names, .values = cover_values };
static const struct choice after = { .title = N_("Auto-lock"), .count = 4, .names = after_names };
static const struct choice ring_tone = { .title = N_("Ringtone"), .count = RING_TONES, .name = ring_tone_name, .sound = ALERT_RING };
static const struct choice message_tone = { .title = N_("Message tone"), .count = MESSAGE_TONES, .name = message_tone_name, .sound = ALERT_MESSAGE };
static const struct choice alarm_tone = { .title = N_("Alarm tone"), .count = ALARM_TONES, .name = alarm_tone_name, .sound = ALERT_ALARM };
static const struct range ring_volume = { N_("Ring volume"), UI_ICON_VOLUME, 10, 100, "%", ALERT_RING };
static const struct range alarm_volume = { N_("Alarm volume"), UI_ICON_ALARM, 10, 100, "%", ALERT_ALARM };
static const struct range media_volume = { N_("Media volume"), UI_ICON_SPOTIFY, 10, 100, "%", ALERT_NONE };
static const struct range brightness = { N_("Brightness"), UI_ICON_BRIGHTNESS, 1, 14, "", ALERT_NONE };

static const struct onoff flight_switch = { flight, flight_set }, data_switch = { data, phone_data };
static const struct onoff abroad_switch = { abroad, abroad_set }, share_switch = { sharing, share }, auto_switch = { update_auto, update_auto_set };
static const struct onoff lookup_switch = { lookup, lookup_set };

static const struct item root[] = {
    { .text = N_("Network"), .kind = OPEN, .id = P_NETWORK },
    { .text = N_("Sound"), .kind = OPEN, .id = P_SOUND },
    { .text = N_("Display"), .kind = OPEN, .id = P_DISPLAY },
    { .text = N_("Tools"), .kind = OPEN, .id = P_TOOLS },
    { .text = N_("Keys"), .kind = OPEN, .id = P_KEYS },
    { .text = N_("Lock"), .kind = OPEN, .id = P_LOCK },
    { .text = N_("Location"), .kind = OPEN, .id = P_PLACE },
    { .text = N_("Time"), .kind = OPEN, .id = P_TIME },
    { .text = N_("Language"), .kind = CHOICE, .id = SET_language, .more = &language },
    { .text = N_("System"), .kind = OPEN, .id = P_SYSTEM, .tag = system_tag },
};
static const struct item network[] = {
    { .text = N_("Wi-Fi"), .kind = TO_APP, .id = 0, .more = &wifi_app, .tag = wifi_tag },
    { .text = N_("Mobile data"), .kind = SWITCH, .id = 0, .more = &data_switch, .blocked = in_flight },
    { .text = N_("Data abroad"), .kind = SWITCH, .id = 0, .more = &abroad_switch, .blocked = no_data },
    { .text = N_("Hotspot"), .kind = OPEN, .id = P_HOTSPOT, .tag = hotspot_tag },
    { .text = N_("Bluetooth"), .kind = TO_APP, .id = 0, .more = &bluetooth_app, .tag = bluetooth_tag },
    { .text = N_("VPN"), .kind = TO_APP, .id = 0, .more = &vpn_app, .tag = vpn_tag },
    { .text = N_("Flight mode"), .kind = SWITCH, .id = 0, .more = &flight_switch, .blocked = no_service },
    { .text = N_("SIM"), .kind = DO, .id = 0, .run = unlock_sim, .tag = sim_tag, .blocked = sim_fine },
};
static const struct item hotspot[] = {
    { .text = N_("Hotspot"), .kind = SWITCH, .id = 0, .more = &share_switch, .blocked = no_hotspot },
    { .text = N_("Name"), .kind = TEXT, .id = TEXT_hotspot_name },
    { .text = N_("Password"), .kind = TEXT, .id = TEXT_hotspot_password, .tag = no_password },
    { .text = N_("Show join code"), .kind = OPEN, .id = P_CODE },
};
static const struct item location[] = {
    { .text = N_("Online lookup"), .kind = SWITCH, .id = 0, .more = &lookup_switch, .blocked = hardware_missing },
    { .text = N_("Forget places"), .kind = DO, .id = 0, .run = forget, .blocked = hardware_missing },
};
static const struct item sound[] = {
    { .text = N_("Profile"), .kind = CHOICE, .id = SET_profile, .more = &profile },
    { .text = N_("Ring volume"), .kind = LEVEL, .id = SET_ring_volume, .more = &ring_volume },
    { .text = N_("Ringtone"), .kind = CHOICE, .id = SET_ring_tone, .more = &ring_tone },
    { .text = N_("Message tone"), .kind = CHOICE, .id = SET_message_tone, .more = &message_tone },
    { .text = N_("Alarm volume"), .kind = LEVEL, .id = SET_alarm_volume, .more = &alarm_volume },
    { .text = N_("Alarm tone"), .kind = CHOICE, .id = SET_alarm_tone, .more = &alarm_tone },
    { .text = N_("Media volume"), .kind = LEVEL, .id = SET_media_volume, .more = &media_volume },
    { .text = N_("Vibrate too"), .kind = TOGGLE, .id = SET_vibrate },
    { .text = N_("Key tones"), .kind = TOGGLE, .id = SET_key_tones },
};
static const struct item display[] = {
    { .text = N_("Theme"), .kind = CHOICE, .id = SET_theme, .more = &theme },
    { .text = N_("Large text"), .kind = TOGGLE, .id = SET_large_text },
    { .text = N_("Site layouts"), .kind = TOGGLE, .id = SET_web_layouts },
    { .text = N_("Matrix rain"), .kind = TOGGLE, .id = SET_rain, .blocked = not_matrix },
    { .text = N_("Brightness"), .kind = LEVEL, .id = SET_brightness, .more = &brightness },
    { .text = N_("Keypad light"), .kind = TOGGLE, .id = SET_keypad_light },
    { .text = N_("Screen off"), .kind = CHOICE, .id = SET_screen_off, .more = &screen },
    { .text = N_("Outside clock"), .kind = CHOICE, .id = SET_cover_seconds, .more = &cover },
};
static const struct item home_keys[] = {
    { .text = N_("Up"), .kind = OPEN, .id = P_TOOL, .tag = up_tag },
    { .text = N_("Left"), .kind = OPEN, .id = P_TOOL, .tag = left_tag },
    { .text = N_("Right"), .kind = OPEN, .id = P_TOOL, .tag = right_tag },
    { .text = N_("Word prediction"), .kind = TOGGLE, .id = SET_predict, .blocked = not_english },
};
static const struct item lock_off[] = {
    { .text = N_("Set a PIN"), .kind = DO, .id = 0, .run = pin_change, .tag = pin_tag },
    { .text = N_("Auto-lock"), .kind = CHOICE, .id = SET_lock_after, .more = &after, .blocked = no_pin },
    { .text = N_("Show alerts"), .kind = TOGGLE, .id = SET_lock_notices, .blocked = no_pin },
    { .text = N_("Names outside"), .kind = TOGGLE, .id = SET_cover_names },
};
static const struct item lock_on[] = {
    { .text = N_("Change PIN"), .kind = DO, .id = 0, .run = pin_change },
    { .text = N_("Auto-lock"), .kind = CHOICE, .id = SET_lock_after, .more = &after },
    { .text = N_("Show alerts"), .kind = TOGGLE, .id = SET_lock_notices },
    { .text = N_("Names outside"), .kind = TOGGLE, .id = SET_cover_names },
    { .text = N_("Remove PIN"), .kind = DO, .id = 0, .run = pin_remove },
};
static const struct item times[] = {
    { .text = N_("Set clock"), .kind = DO, .id = 0, .run = clock_begin, .tag = clock_tag },
    { .text = N_("Automatic"), .kind = TOGGLE, .id = SET_time_auto },
    { .text = N_("City"), .kind = OPEN, .id = P_ZONE, .tag = zone_tag },
    { .text = N_("12-hour clock"), .kind = TOGGLE, .id = SET_clock_12h },
};
static const struct item system_[] = {
    { .text = N_("Battery"), .kind = INFO, .id = 0, .tag = battery_tag },
    { .text = N_("Update"), .kind = UPDATE_NOW, .id = 0, .tag = update_tag, .blocked = no_updates },
    { .text = N_("Auto-update"), .kind = SWITCH, .id = 0, .more = &auto_switch, .blocked = no_updates },
    { .text = N_("About"), .kind = OPEN, .id = P_ABOUT },
    { .text = N_("Restart"), .kind = DO, .id = 0, .run = restart },
    { .text = N_("Power off"), .kind = DO, .id = 0, .run = power_off },
    { .text = N_("Erase everything"), .kind = DO, .id = 0, .run = erase },
};
static const struct table { const char *title; const struct item *items; int count; } tables[P_TABLES] = {
    [P_ROOT] = { N_("Settings"), root, COUNT(root) },
    [P_NETWORK] = { N_("Network"), network, COUNT(network) },
    [P_SOUND] = { N_("Sound"), sound, COUNT(sound) },
    [P_DISPLAY] = { N_("Display"), display, COUNT(display) },
    [P_KEYS] = { N_("Keys"), home_keys, COUNT(home_keys) },
    [P_LOCK] = { N_("Lock"), lock_off, COUNT(lock_off) },
    [P_TIME] = { N_("Time"), times, COUNT(times) },
    [P_SYSTEM] = { N_("System"), system_, COUNT(system_) },
    [P_HOTSPOT] = { N_("Hotspot"), hotspot, COUNT(hotspot) },
    [P_PLACE] = { N_("Location"), location, COUNT(location) },
};

static struct table table_of(enum page_id page)
{
    if (page == P_LOCK && lock_enabled()) return (struct table){ N_("Lock"), lock_on, COUNT(lock_on) };
    return tables[page];
}

// --- Choices ---------------------------------------------------------------

static const char *choice_name(const struct choice *c, int i) { return c->name ? c->name(i) : c->names[i]; }
static int choice_count(const struct choice *c) { return c->count ? c->count : lang_count(); }
static int choice_value(const struct choice *c, int i) { return c->values ? c->values[i] : c->value ? c->value(i) : i; }
static int choice_index(const struct choice *c, int value)
{
    int best = 0;
    for (int i = 0; i < choice_count(c); ++i) {
        if (choice_value(c, i) == value) return i;
        if (choice_value(c, i) < value) best = i;
    }
    return best;
}

static void item_row(int i, struct ui_row *out, void *ctx)
{
    const struct item *item = &((const struct table *)ctx)->items[i];
    out->text = T(item->text);
    out->dim = item->blocked && item->blocked();
    if (item->kind == TOGGLE) out->mark = setting(item->id) ? UI_ON : UI_OFF;
    else if (item->kind == SWITCH) out->mark = ((const struct onoff *)item->more)->get() ? UI_ON : UI_OFF;
    else if (item->kind == CHOICE) out->tag = T(choice_name(item->more, choice_index(item->more, setting(item->id))));
    else if (item->kind == TEXT) out->tag = setting_text(item->id);
    else if (item->kind == LEVEL) {
        out->level = setting(item->id);
        out->max = ((const struct range *)item->more)->max;
    } else if (item->tag) out->tag = item->tag();
}

static void choice_row(int i, struct ui_row *out, void *ctx)
{
    const struct item *item = ctx;
    out->text = T(choice_name(item->more, i));
    out->mark = choice_index(item->more, here()->before) == i ? UI_CHOSEN : UI_NOT_CHOSEN;
}

static void zone_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = home_zone_city(home_city(i));
    out->mark = home_city(i) == setting(SET_time_zone) ? UI_CHOSEN : UI_NOT_CHOSEN;
    if (home_city(i) == here()->before) out->tag = T("Suggested");
}

// Those that can be left out of Tools
static int optional[TOOLS_MAX];
static int optional_tools(void)
{
    int n = 0, all = tools_by_name(optional);
    for (int i = 0; i < all; ++i) if (!tool_stays(optional[i])) optional[n++] = optional[i];
    return n;
}

// What a key on Home can open. Nothing is the last choice.
static int for_key[TOOLS_MAX + 1];
static int key_tools(void)
{
    int all = tools_by_name(for_key);
    for_key[all] = -1;
    return all + 1;
}

static void optional_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = T(tool_at(optional[i])->name);
    out->mark = tool_listed(optional[i]) ? UI_ON : UI_OFF;
}

static void tool_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    const struct tool *t = tool_at(for_key[i]);
    out->text = T(t ? t->name : N_("Nothing"));
    out->mark = home_key_tool(here()->before) == for_key[i] ? UI_CHOSEN : UI_NOT_CHOSEN;
}

static void zone_begin(const struct item *item)
{
    // Begin at the city that the mobile network suggests, if it does.
    go(P_ZONE, item);
    home_cities_sort();
    int hint = here()->before = phone_zone_hint();
    for (int i = 0; i < home_cities(); ++i)
        if (home_city(i) == (hint < 0 ? setting(SET_time_zone) : hint)) here()->list.selected = i;
}

static void open_item(const struct item *item, int64_t now)
{
    const char *why = item->blocked ? item->blocked() : NULL;
    int index = here()->list.selected;
    if (why) { say(why, now); return; }
    switch (item->kind) {
    case TOGGLE:
        setting_set(item->id, !setting(item->id));
        break;
    case CHOICE:
        go(P_CHOICE, item);
        here()->before = setting(item->id);
        here()->list.selected = choice_index(item->more, here()->before);
        break;
    case LEVEL:
        go(P_LEVEL, item);
        here()->before = setting(item->id);
        break;
    case TEXT:
        snprintf(text, sizeof text, "%s", setting_text(item->id));
        ui_editor_open(&editor, text, item->id == TEXT_hotspot_name ? 33 : TEXT_SIZE);
        if (item->id == TEXT_hotspot_password) editor.mode = UI_LOWER;
        go(P_TEXT, item);
        break;
    case SWITCH: {
        const struct onoff *s = item->more;
        s->set(!s->get());
        break;
    }
    case UPDATE_NOW:
        if (update_action(&os_update) == UPDATE_RESTART) {
            question = &questions[3];
            go(P_CONFIRM, NULL);
        } else if (update_key()) os_update_send(update_action(&os_update));
        break;
    case TO_APP:
        app_go(item->more);
        break;
    case DO:
        item->run(now);
        break;
    case OPEN:
        if (item->id == P_HOTSPOT) hotspot_begin();
        if (item->id == P_ZONE) {
            zone_begin(item);
            break;
        }
        go(item->id, item);
        if (item->id == P_TOOL) {
            here()->before = index;
            for (int i = key_tools(); i--;) if (for_key[i] == home_key_tool(index)) here()->list.selected = i;
        }
        break;
    default: break;
    }
}

static bool level_key(const struct item *item, enum handset_key key, int64_t now)
{
    const struct range *r = item->more;
    int step = key == HS_UP || key == HS_RIGHT || key == HS_VOLUME_UP ? r->step :
               key == HS_DOWN || key == HS_LEFT || key == HS_VOLUME_DOWN ? -r->step : 0;
    if (step) {
        setting_set(item->id, setting(item->id) + step);
        play(r->sound, now);
        return true;
    }
    if (key == HS_LEFT_SOFT || key == HS_BACK) setting_set(item->id, here()->before);
    else if (key != HS_OK) return false;
    hush();
    --top;
    return true;
}

static bool text_key(const struct item *item, enum handset_key key, int64_t now)
{
    enum ui_edit edit = ui_editor_key(&editor, key, now);
    if (edit == UI_EDIT_CANCEL) --top;
    if (edit == UI_EDIT_DONE) {
        size_t n = strlen(text);
        bool password = item->id == TEXT_hotspot_password;
        if (password && n < 8) editor.error = N_("At least 8 letters or digits");
        else if (password && strspn(text, " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~") != n)
            editor.error = N_("Only plain letters and signs");
        else if (!n) editor.error = N_("Give it a name");
        else {
            setting_text_set(item->id, text);
            tell_hotspot();
            --top;
        }
    }
    return edit != UI_EDIT_IGNORED;
}

static const char *city_name(int i) { return home_zone_city(home_city(i)); }

static bool page_key(enum handset_key key, int64_t now)
{
    struct place *p = here();
    bool back = key == HS_BACK || key == HS_LEFT || key == HS_LEFT_SOFT, open = key == HS_OK || key == HS_RIGHT;
    struct ui_list *list = &p->list;
    switch (p->page) {
    case P_PIN: return pin_key(key, now);
    case P_CLOCK: return clock_key(key, now);
    case P_LEVEL: return level_key(p->item, key, now);
    case P_TEXT: return text_key(p->item, key, now);
    case P_CHOICE: {
        const struct choice *c = p->item->more;
        list->count = choice_count(c);
        // Show or play the choice at once. Back returns to the old one.
        if (ui_list_key(list, key)) {
            setting_set(p->item->id, choice_value(c, list->selected));
            play(c->sound, now);
        } else if (back || open) {
            if (back) setting_set(p->item->id, p->before);
            hush();
            --top;
        } else return false;
        return true;
    }
    case P_ZONE:
        list->count = home_cities();
        if (ui_list_key(list, key) || ui_list_jump(list, key, true, city_name)) return true;
        if (open) setting_set(SET_time_zone, home_city(list->selected));
        break;
    case P_TOOLS:
        list->count = optional_tools();
        if (ui_list_key(list, key)) return true;
        if (open) tool_list(optional[list->selected], !tool_listed(optional[list->selected]));
        if (open) return true;
        break;
    case P_TOOL:
        list->count = key_tools();
        if (ui_list_key(list, key)) return true;
        if (open) home_key_set(p->before, for_key[list->selected] < 0 ? "" : tool_at(for_key[list->selected])->id);
        break;
    case P_CONFIRM:
        if (key == HS_OK && question->run) question->run();
        else if (key == HS_OK) os_power = question->power;
        open = key == HS_OK;
        break;
    case P_CODE: case P_ABOUT: open = false; break;
    default: {
        struct table t = table_of(p->page);
        list->count = t.count;
        if (ui_list_key(list, key)) return true;
        if (open) open_item(&t.items[list->selected], now);
        if (open) return true;
    } }
    if (!back && !open) return false;
    --top;
    return true;
}

static enum app_action key(enum handset_key k, int64_t now)
{
    bool said = note != NULL;
    note = NULL;
    bool changed = page_key(k, now);
    if (top < 0) {
        top = 0;
        return APP_BACK;
    }
    return changed || said ? APP_DRAW : APP_IGNORED;
}

static void about_draw(void)
{
    const struct power_snapshot *p = &os_phone()->power;
    static const char *const network_state[] = {
        N_("Not registered"), N_("Home network"), N_("Searching"), N_("Refused"), N_("Unknown"), N_("Roaming")
    };
    struct phone_status c = cell();
    char level[16] = "", volts[16] = "";
    if (ui_status.battery >= 0) snprintf(level, sizeof level, "%d%%  ", ui_status.battery);
    if (p->voltage_uv > 0) snprintf(volts, sizeof volts, "%d%c%02d V", p->voltage_uv / 1000000, *T(".|decimal point"), p->voltage_uv / 10000 % 100);
    strcat(level, volts);
    ui_text(UI_PAD, 42, UI_W - 2*UI_PAD, UI_LEFT, UI_BOLD, UI_INK, "OpenFlip " OPENFLIP_VERSION);
    const char *lines[][2] = {
        { T("Phone"), "Nokia 2720 Flip" },
        { T("SIM"), sim_tag() },
        { T("Network"), T(c.known && c.registration >= 0 && c.registration < COUNT(network_state) ?
                          network_state[c.registration] : N_("Unknown")) },
        { T("Battery"), *level ? level : T("Unknown") },
        { T("Charger"), p->usb_online == 1 ? T("Connected") : p->usb_online == 0 ? T("Not connected") : T("Unknown") },
    };
    int y = 42 + ui_height(UI_BOLD) + 12, step = ui_height(UI_SMALL) + 8;
    for (int i = 0; i < COUNT(lines); ++i, y += step) {
        ui_text(UI_PAD, y, 76, UI_LEFT, UI_SMALL, UI_MUTED, lines[i][0]);
        ui_text(UI_PAD + 76, y, UI_W - 2*UI_PAD - 76, UI_RIGHT, UI_SMALL, UI_INK, lines[i][1]);
    }
    ui_keys("Back", NULL, NULL);
}

static void draw(int64_t now)
{
    struct place *p = here();
    const struct item *item = p->item;
    switch (p->page) {
    case P_PIN: ui_title(T("Screen lock")); pin_draw(); break;
    case P_CLOCK: ui_title(T("Set clock")); clock_draw(); break;
    case P_CODE: code_draw(); break;
    case P_ABOUT: ui_title(T("About")); about_draw(); break;
    case P_CONFIRM:
        ui_confirm(question->icon, question->ask, T(question->detail));
        ui_keys("Back", question->yes, NULL);
        break;
    case P_CHOICE:
        ui_title(T(((const struct choice *)item->more)->title));
        p->list.count = choice_count(item->more);
        ui_list_draw(&p->list, 1, choice_row, (void *)item);
        ui_keys("Back", "Choose", NULL);
        break;
    case P_ZONE:
        ui_title(T("City"));
        p->list.count = home_cities();
        ui_list_draw(&p->list, 1, zone_row, NULL);
        ui_keys("Back", "Choose", NULL);
        break;
    case P_TOOLS:
        ui_title(T("Tools"));
        p->list.count = optional_tools();
        ui_list_draw(&p->list, 1, optional_row, NULL);
        ui_keys("Back", tool_listed(optional[p->list.selected]) ? "Turn off" : "Turn on", NULL);
        break;
    case P_TOOL:
        ui_title(T(item->text));
        p->list.count = key_tools();
        ui_list_draw(&p->list, 1, tool_row, NULL);
        ui_keys("Back", "Choose", NULL);
        break;
    case P_LEVEL: {
        const struct range *r = item->more;
        char value[16];
        ui_title(T(r->title));
        snprintf(value, sizeof value, "%d%s", setting(item->id), r->unit);
        ui_icon((UI_W - 36)/2, 78, UI_L, setting(item->id) ? r->icon : UI_ICON_MUTE, UI_ACCENT);
        ui_bar(UI_PAD*2, 142, UI_W - UI_PAD*4, 20, setting(item->id), r->max);
        ui_text(0, 182, UI_W, UI_CENTRE, UI_BOLD, UI_INK, value);
        ui_keys("Back", "Done", NULL);
        break;
    }
    case P_TEXT:
        ui_title(T(item->text));
        ui_editor_draw(&editor, UI_TOP + 12, 120);
        ui_editor_hint(&editor, UI_TOP + 140);
        ui_keys("Cancel", "Save", "Delete");
        break;
    default: {
        struct table t = table_of(p->page);
        ui_title(T(t.title));
        p->list.count = t.count;
        ui_list_draw(&p->list, 1, item_row, &t);
        item = &t.items[p->list.selected];
        bool on = item->kind == TOGGLE ? setting(item->id) : item->kind == SWITCH && ((const struct onoff *)item->more)->get();
        ui_keys("Back", item->kind == TOGGLE || item->kind == SWITCH ? on ? "Turn off" : "Turn on" :
                item->kind == UPDATE_NOW ? update_key() :
                item->kind == OPEN || item->kind == DO || item->kind == TO_APP ? "Open" : item->kind == INFO ? NULL : "Change", NULL);
    } }
    if (note && now < note_until) ui_note(note);
}

static int64_t next(int64_t now)
{
    int64_t at = APP_IDLE;
    if (quiet_at && now >= quiet_at) hush();
    if (quiet_at) at = quiet_at;
    if (note && now < note_until && note_until < at) at = note_until;
    if (here()->page == P_TEXT) {
        if (ui_editor_tick(&editor, now)) return now;
        int64_t due = ui_editor_due(&editor);
        if (due && due < at) at = due;
    }
    return at;
}

static void open(int64_t now)
{
    (void)now;
    top = 0;
    stack[0] = (struct place){ .page = P_ROOT };
    note = NULL;
}
// One page alone, for the first start and Clock. Back leaves the app.
static void show(const char *page)
{
    top = -1;
    if (!strcmp(page, "city")) zone_begin(NULL);
    else if (!strcmp(page, "clock")) clock_begin(os_now());
    else if (!strcmp(page, "pin")) pin_begin(PIN_SET);
    else if (!strcmp(page, "time")) go(P_TIME, NULL);
    else top = 0;
}
static void close(void)
{
    // End in the middle of a preview leaves things as they were.
    for (; top > 0; --top)
        if (here()->page == P_CHOICE || here()->page == P_LEVEL) setting_set(here()->item->id, here()->before);
    hush();
    memset(&pin, 0, sizeof pin);
}
static bool typing(void) { return here()->page == P_TEXT && ui_editor_holds(&editor); }

const struct app settings_app = {
    .name = N_("Settings"), .open = open, .close = close, .key = key, .draw = draw, .next = next, .typing = typing, .show = show
};
