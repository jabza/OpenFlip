// Alarms: when they ring, the popup that rings, and the pages to change them.
// The first of these is Clock's, where the timer has a row above the alarms.
#define _POSIX_C_SOURCE 200809L
#include "alarms.h"
#include "app.h"
#include "home.h"
#include "lang.h"
#include "notices.h"
#include "os.h"
#include "platform.h"
#include "settings.h"
#include "text.h"
#include "timer.h"
#include "ui.h"
#include "wake.h"
#include "when.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

enum {
    MOST = 12, VERSION = 1, LABEL = 33, TRIES = 3,
    MINUTE = 60000, SNOOZE = 9*MINUTE, RING = 10*MINUTE, LATE = 10*MINUTE, NOTE = 3000
};

// All times are wall clock in ms. A time of day is kept as such, so that it
// stays 07:30 in summer and in another city.
struct alarm {
    int64_t from;    // Everything before this has rung or was reported
    int64_t again;   // When a snoozed one rings again, or 0
    uint8_t hour, minute;
    uint8_t days;    // A bit for each tm_wday. None rings once.
    uint8_t on, sound;
    uint8_t due;     // It rings, or waits for a call or another alarm to end
    uint8_t tries;   // How often nobody answered
    char label[LABEL];
};
static struct { int version, count; struct alarm list[MOST]; } saved;
static int64_t soonest;  // The next moment that one is due, or 0
static int zone = -1;    // The city that this was worked out for

int64_t clock_now(int64_t now)
{
    int64_t wall = wall_clock(now);
    return wall > 1735689600000 ? wall : 0;
}

// --- when it rings ---

// The first time after another. Each day is worked out by itself, because a
// day on which the clocks change doesn't have 24 hours.
static int64_t next_ring(const struct alarm *a, int64_t after)
{
    struct tm first, hour_ago;
    localtime_r(&(time_t){ (time_t)(after / 1000) }, &first);
    for (int day = 0; day <= 7; ++day) {
        struct tm t = { .tm_year = first.tm_year, .tm_mon = first.tm_mon, .tm_mday = first.tm_mday + day,
                        .tm_hour = a->hour, .tm_min = a->minute, .tm_isdst = -1 };
        // An hour that is skipped in spring comes out as the one after it. One
        // that comes twice in autumn can be either. Take the first.
        time_t at = mktime(&t);
        localtime_r(&(time_t){ at - 3600 }, &hour_ago);
        if (hour_ago.tm_hour == t.tm_hour) at -= 3600;
        int64_t ms = (int64_t)at * 1000;
        if (ms > after && (!a->days || a->days >> t.tm_wday & 1)) return ms;
    }
    return 0;
}

static int64_t due_at(const struct alarm *a)
{
    if (a->due || !a->on || !a->from) return 0;
    return a->again ? a->again : next_ring(a, a->from);
}

static void plan(void)
{
    zone = setting(SET_time_zone);
    soonest = 0;
    ui_status.alarm = false;
    for (int i = 0; i < saved.count; ++i) {
        int64_t at = due_at(&saved.list[i]);
        if (at && (!soonest || at < soonest)) soonest = at;
        ui_status.alarm |= saved.list[i].on;
    }
    wake_want(WAKE_ALARMS, soonest);
}

static void keep(void)
{
    saved.version = VERSION;
    store_save("alarms", &saved, sizeof saved);
    plan();
}

void alarms_load(void)
{
    bool good = store_load("alarms", &saved, sizeof saved) == (int)sizeof saved && saved.version == VERSION &&
                saved.count >= 0 && saved.count <= MOST;
    for (int i = 0; good && i < saved.count; ++i) {
        struct alarm *a = &saved.list[i];
        a->due = false;
        good = a->hour < 24 && a->minute < 60 && a->days < 128 && !a->label[LABEL - 1];
    }
    if (!good) memset(&saved, 0, sizeof saved);
    zone = -1;
}

static void time_text(char *out, int size, int hour, int minute)
{
    if (setting(SET_clock_12h)) snprintf(out, size, "%d:%02d%s", (hour + 11) % 12 + 1, minute, hour < 12 ? "am" : "pm");
    else snprintf(out, size, "%02d:%02d", hour, minute);
}

static void missed(const struct alarm *a)
{
    struct notice n = { .tool = "clock", .when = a->again };
    char at[12];
    time_text(at, sizeof at, a->hour, a->minute);
    COPY(n.title, T("Alarm missed"));
    snprintf(n.key, sizeof n.key, "alarm%02d%02d", a->hour, a->minute);
    snprintf(n.text, sizeof n.text, "%s%s%s", at, *a->label ? " " : "", a->label);
    notice_post(&n);
}

static void finish(struct alarm *a, int64_t wall)
{
    a->from = wall;
    a->again = 0;
    a->due = a->tries = 0;
    if (!a->days) a->on = false;
}

static void take_due(int64_t wall)
{
    for (int i = 0; i < saved.count; ++i) {
        struct alarm *a = &saved.list[i];
        int64_t at = due_at(a);
        if (!at || at > wall) continue;
        // After days without power only the last one counts.
        for (int64_t later; a->days && !a->again && (later = next_ring(a, at)) <= wall;) at = later;
        a->again = at;
        a->from = wall;
        a->due = wall - at < LATE;
        if (a->due) continue;
        missed(a);
        finish(a, wall);
    }
    keep();
}

// The clock was set for the first time, or set back. A correction of a few
// seconds doesn't count, or the alarm that has just rung would ring again.
static bool rewound(int64_t wall)
{
    bool any = false;
    for (int i = 0; i < saved.count; ++i) {
        struct alarm *a = &saved.list[i];
        if (!a->on || (a->from && wall > a->from - LATE)) continue;
        any = true;
        a->from = wall;
        if (a->again > wall + SNOOZE) a->again = wall + SNOOZE;
    }
    return any;
}

// --- ringing ---
static const struct app popup;
static struct alarm *ringing;
static bool heard;      // False while a call has the sound and the screen
static int64_t since;   // Monotonic

static void quiet(void)
{
    alert_stop();
    ringing = NULL;
    keep();
}

static void snooze(int64_t now)
{
    ringing->again = clock_now(now) + SNOOZE;
    ringing->due = false;
    quiet();
}

static void stop(int64_t now)
{
    finish(ringing, clock_now(now));
    quiet();
}

static void unanswered(int64_t now)
{
    if (ringing->tries++ < TRIES) snooze(now);
    else {
        missed(ringing);
        stop(now);
    }
    os_popup_done(&popup);
}

// One at a time, in front of anything but a call. It waits for that to end.
static void ring(int64_t now)
{
    const struct phone *s = os_phone();
    if (s->call) {
        heard = false;
        return;
    }
    if (!ringing) {
        for (int i = 0; i < saved.count; ++i) {
            struct alarm *a = &saved.list[i];
            if (a->due && (!ringing || a->again < ringing->again)) ringing = a;
        }
        if (!ringing) return;
        heard = false;
    }
    if (s->popup != &popup) {
        os_popup(&popup);
        heard = false;
    }
    if (!heard) {
        heard = true;
        since = now;
        if (ringing->sound) alert_play(ALERT_ALARM);
        else alert_stop();
    }
    if (now - since >= RING) unanswered(now);
}

void alarms_tick(int64_t now)
{
    int64_t wall = clock_now(now);
    if (wall) {
        if (rewound(wall)) keep();
        if (zone != setting(SET_time_zone)) plan();
        if (soonest && wall >= soonest) take_due(wall);
    }
    ring(now);
}

int64_t alarms_next(int64_t now)
{
    const struct phone *s = os_phone();
    if (ringing) return s->call ? APP_IDLE : heard && s->popup == &popup ? since + RING : now;
    int64_t wall = clock_now(now);
    if (!wall || !soonest) return APP_IDLE;
    return soonest > wall ? now + soonest - wall : now;
}

// Only the left softkey stops it. Any other way out may be a hand in the dark.
static enum app_action popup_key(enum handset_key k, int64_t now)
{
    if (k == HS_LEFT_SOFT) stop(now);
    else if (k == HS_OK || k == HS_VOLUME_UP || k == HS_VOLUME_DOWN || k == HS_END || k == HS_POWER) {
        ringing->tries = 0;
        snooze(now);
    } else return APP_IGNORED;
    return APP_BACK;
}

static void popup_draw(int64_t now)
{
    bool closed = os_phone()->closed;
    char text[12];
    int y = closed ? 38 : 62, w = UI_W - 2*UI_PAD;
    ui_icon((UI_W - 36)/2, y, UI_L, UI_ICON_ALARM, UI_ACCENT);
    clock_text(text, sizeof text, now);
    y = ui_text(0, y + 48, UI_W, UI_CENTRE, UI_DIGITS, UI_INK, text) + 10;
    if (*ringing->label) y = ui_text(UI_PAD, y, w, UI_CENTRE, UI_BOLD, UI_INK, ringing->label) + 2;
    if (closed) ui_text(UI_PAD, y, w, UI_CENTRE, UI_BODY, UI_MUTED, T("Alarm"));
    else ui_keys("Stop", "Snooze", NULL);
}

static int64_t popup_next(int64_t now) { return now + MINUTE - wall_clock(now) % MINUTE; }

static const struct app popup = { .name = N_("Alarm"), .key = popup_key, .draw = popup_draw, .next = popup_next };

// --- pages ---
enum { TIME, REPEAT, NAME, SOUND, DELETE, ROWS };
static enum { LIST, EDIT, CLOCK, WEEK, WORDS, CONFIRM } page;
static struct ui_list list, rows, week;
static struct ui_editor editor;
static char text[LABEL], note[80];
static int64_t note_until;
static const char *const days[] = {
    N_("Sunday"), N_("Monday"), N_("Tuesday"), N_("Wednesday"), N_("Thursday"), N_("Friday"), N_("Saturday")
};
static const struct { const char *name, *key; uint8_t days; } presets[] = {
    { N_("Weekdays"), N_("Mon-Fri"), 0x3e }, { N_("Weekends"), N_("Sat-Sun"), 0x41 },
    { N_("Every day"), N_("All|days"), 0x7f }, { N_("Once"), N_("None|days"), 0 }
};
enum { PRESETS = sizeof presets / sizeof *presets };

// The list's first row is the timer.
static struct alarm *chosen(void) { return &saved.list[list.selected - 1]; }

static void say(const char *what, int64_t now)
{
    COPY(note, what);
    note_until = now + NOTE;
}

static void tell_next(int64_t now)
{
    int64_t wall = clock_now(now);
    if (!wall) { say("It rings once the clock is set", now); return; }
    int minutes = (int)((next_ring(chosen(), wall) - wall + MINUTE - 1) / MINUTE);
    int d = minutes / 1440, h = minutes / 60 % 24, m = minutes % 60;
    int n = snprintf(note, sizeof note, "%s", T("Rings in"));
    if (d) n += snprintf(note + n, sizeof note - n, d > 1 ? T(" %d days") : T(" %d day"), d);
    if (h) n += snprintf(note + n, sizeof note - n, T(" %d h"), h);
    if (m && !d) snprintf(note + n, sizeof note - n, T(" %d min"), m);
    note_until = now + NOTE;
}

static void switch_on(struct alarm *a, int64_t now)
{
    finish(a, clock_now(now));
    a->on = true;
    keep();
}

// Mon to Sun as a list shows them. tm_wday starts on Sunday.
static int day_of(int row) { return (row + 1) % 7; }

static void repeat_text(char *out, int size, int set)
{
    for (int i = 0; i < PRESETS; ++i)
        if (presets[i].days == set) { snprintf(out, size, "%s", T(presets[i].name)); return; }
    int n = 0;
    for (int i = 0; i < 7; ++i)
        if (set >> day_of(i) & 1) n += snprintf(out + n, size - n, "%s%s", n ? " " : "", when_weekday(day_of(i)));
}

static int next_preset(int set)
{
    for (int i = 0; i < PRESETS; ++i) if (presets[i].days == set) return (i + 1) % PRESETS;
    return 0;
}

// --- the time of day ---
// The hour as it is typed, which is 1 to 12 with am or pm.
static struct { int hour, minute, field; bool pm, typed, fresh; } entry;

static int entry_hour(void) { return setting(SET_clock_12h) ? entry.hour % 12 + 12*entry.pm : entry.hour; }
static void set_hour(int hour)
{
    entry.pm = hour >= 12;
    entry.hour = setting(SET_clock_12h) ? (hour + 11) % 12 + 1 : hour;
}

static void clock_open(bool fresh)
{
    memset(&entry, 0, sizeof entry);
    entry.fresh = fresh;
    set_hour(fresh ? 7 : chosen()->hour);
    entry.minute = fresh ? 0 : chosen()->minute;
    page = CLOCK;
}

// The second digit completes a field. So does a first one that can't be
// followed, such as 7 for the hour. After 2, a 5 belongs to the minutes.
static void type(int digit)
{
    int *value = entry.field ? &entry.minute : &entry.hour;
    int high = entry.field ? 59 : setting(SET_clock_12h) ? 12 : 23;
    if (entry.typed && *value*10 + digit > high) {
        entry.typed = false;
        entry.field = 1;
        type(digit);
        return;
    }
    *value = entry.typed ? *value*10 + digit : digit;
    entry.typed = !entry.typed && digit*10 <= high;
    if (entry.typed) return;
    if (!entry.field && setting(SET_clock_12h) && !entry.hour) entry.hour = 12;
    entry.field = entry.field && !setting(SET_clock_12h) ? 0 : entry.field + 1;
}

static void clock_save(int64_t now)
{
    if (entry.fresh) {
        list.selected = ++saved.count;
        *chosen() = (struct alarm){ .sound = true };
    }
    struct alarm a = *chosen();
    a.hour = (uint8_t)entry_hour();
    a.minute = (uint8_t)entry.minute;
    // The list stays in the order of the day.
    int at = list.selected - 1, from = a.hour*60 + a.minute;
    for (; at > 0 && saved.list[at-1].hour*60 + saved.list[at-1].minute > from; --at) saved.list[at] = saved.list[at-1];
    for (; at + 1 < saved.count && saved.list[at+1].hour*60 + saved.list[at+1].minute < from; ++at) saved.list[at] = saved.list[at+1];
    saved.list[at] = a;
    list.selected = at + 1;
    switch_on(chosen(), now);
    tell_next(now);
    page = entry.fresh ? LIST : EDIT;
}

static bool clock_key(enum handset_key k, int64_t now)
{
    int fields = setting(SET_clock_12h) ? 3 : 2, step = k == HS_UP ? 1 : k == HS_DOWN ? -1 : 0;
    if (k == HS_LEFT_SOFT || k == HS_BACK) page = entry.fresh ? LIST : EDIT;
    else if (k == HS_OK) clock_save(now);
    else if (k == HS_LEFT || k == HS_RIGHT) entry.field = (entry.field + (k == HS_RIGHT ? 1 : fields - 1)) % fields;
    else if (step && entry.field == 1) entry.minute = (entry.minute + 60 + step) % 60;
    else if (step) set_hour((entry_hour() + 24 + (entry.field ? 12 : step)) % 24);
    else if (k >= HS_DIGIT_0 && k <= HS_DIGIT_9 && entry.field < 2) {
        type(k - HS_DIGIT_0);
        return true;
    } else return false;
    entry.typed = false;
    return true;
}

static void clock_draw(void)
{
    bool half = setting(SET_clock_12h);
    int pair = ui_width(UI_DIGITS, "00") + 4, colon = ui_width(UI_DIGITS, ":"), side = half ? ui_width(UI_BOLD, "pm") + 8 : 0;
    int high = ui_height(UI_DIGITS), small = ui_height(UI_BOLD) + 8, y = 116;
    int x[] = { (UI_W - 2*pair - colon - side)/2, 0, 0 }, width[] = { pair, pair, side };
    x[1] = x[0] + pair + colon;
    x[2] = x[1] + pair;
    char part[3][4];
    snprintf(part[0], sizeof *part, "%02d", entry.hour % 100);
    snprintf(part[1], sizeof *part, "%02d", entry.minute % 100);
    snprintf(part[2], sizeof *part, "%s", entry.pm ? "pm" : "am");
    for (int i = 0; i < (half ? 3 : 2); ++i) {
        bool on = i == entry.field;
        int top = i < 2 ? y : y + high - small;
        if (on) ui_select(x[i], top, width[i], i < 2 ? high : small);
        ui_text(x[i], i < 2 ? top : top + 4, width[i], UI_CENTRE, i < 2 ? UI_DIGITS : UI_BOLD, on ? UI_ON_SELECT : UI_INK, part[i]);
    }
    ui_text(x[0] + pair, y, colon + 1, UI_LEFT, UI_DIGITS, UI_INK, ":");
    ui_keys("Cancel", "Save", NULL);
}

// --- keys ---
static enum app_action list_key(enum handset_key k, int64_t now)
{
    if (k == HS_BACK || k == HS_LEFT || (k == HS_LEFT_SOFT && !list.selected)) return APP_BACK;
    if (k == HS_RIGHT_SOFT) {
        if (saved.count < MOST) clock_open(true);
        else say("Delete one first. There is room for 12.", now);
        return APP_DRAW;
    }
    if (ui_list_key(&list, k)) return APP_DRAW;
    if (!list.selected) {
        if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
        app_go(&timer_app);
    } else if (k == HS_RIGHT || k == HS_LEFT_SOFT) {
        rows = (struct ui_list){ .count = ROWS };
        page = EDIT;
    } else if (k == HS_OK) {
        struct alarm *a = chosen();
        if (a->on) {
            // A snoozed one only stops for today.
            if (!a->again) a->on = false;
            finish(a, clock_now(now));
            keep();
        } else {
            switch_on(a, now);
            tell_next(now);
        }
    } else return APP_IGNORED;
    return APP_DRAW;
}

static bool edit_key(enum handset_key k)
{
    struct alarm *a = chosen();
    if (ui_list_key(&rows, k)) return true;
    if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) page = LIST;
    else if (k != HS_OK && k != HS_RIGHT) return false;
    else if (rows.selected == TIME) clock_open(false);
    else if (rows.selected == REPEAT) {
        week = (struct ui_list){ .count = 7 };
        page = WEEK;
    } else if (rows.selected == NAME) {
        COPY(text, a->label);
        ui_editor_open(&editor, text, sizeof text);
        page = WORDS;
    } else if (rows.selected == SOUND) {
        a->sound = !a->sound;
        keep();
    } else page = CONFIRM;
    return true;
}

static bool week_key(enum handset_key k, int64_t now)
{
    struct alarm *a = chosen();
    if (ui_list_key(&week, k)) return true;
    if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) {
        if (a->on) tell_next(now);
        page = EDIT;
        return true;
    }
    if (k == HS_RIGHT_SOFT) a->days = presets[next_preset(a->days)].days;
    else if (k == HS_OK || k == HS_RIGHT) a->days ^= 1 << day_of(week.selected);
    else return false;
    switch_on(a, now);
    return true;
}

static bool words_key(enum handset_key k, int64_t now)
{
    enum ui_edit edit = ui_editor_key(&editor, k, now);
    if (edit == UI_EDIT_DONE) {
        COPY(chosen()->label, text);
        keep();
    }
    if (edit == UI_EDIT_DONE || edit == UI_EDIT_CANCEL) page = EDIT;
    return edit != UI_EDIT_IGNORED;
}

static bool confirm_key(enum handset_key k)
{
    if (k == HS_OK) {
        memmove(chosen(), chosen() + 1, (size_t)(saved.count-- - list.selected) * sizeof *saved.list);
        if (list.selected > saved.count) --list.selected;
        keep();
        page = LIST;
    } else if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) page = EDIT;
    else return false;
    return true;
}

static enum app_action key(enum handset_key k, int64_t now)
{
    bool said = now < note_until;
    note_until = 0;
    list.count = saved.count + 1;
    if (page == LIST) {
        enum app_action action = list_key(k, now);
        return action == APP_IGNORED && said ? APP_DRAW : action;
    }
    bool changed = page == EDIT ? edit_key(k) : page == CLOCK ? clock_key(k, now) : page == WEEK ? week_key(k, now) :
                   page == WORDS ? words_key(k, now) : confirm_key(k);
    return changed || said ? APP_DRAW : APP_IGNORED;
}

// --- drawing ---
static void list_row(int i, struct ui_row *out, void *ctx)
{
    static char at[12], detail[80];
    if (!i) { timer_row(out, *(int64_t *)ctx); return; }
    const struct alarm *a = &saved.list[i - 1];
    time_text(at, sizeof at, a->hour, a->minute);
    if (a->again) {
        char again[12];
        when_time(again, sizeof again, a->again);
        snprintf(detail, sizeof detail, T("Snoozed until %s"), again);
    } else if (!a->days && *a->label) COPY(detail, a->label);
    else {
        repeat_text(detail, sizeof detail, a->days);
        size_t n = strlen(detail);
        if (*a->label) snprintf(detail + n, sizeof detail - n, ", %s", a->label);
    }
    *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = at, .detail = detail, .mark = a->on ? UI_ON : UI_OFF,
                            .strong = a->on, .dim = !a->on };
}

static void list_draw(int64_t now)
{
    bool set = clock_now(now);
    list.count = saved.count + 1;
    const char *wrong = set ? "" : saved.count ? T("The clock isn't set, so they can't ring yet.") :
                        T("The clock isn't set. Do that first in Settings, Time.");
    int w = UI_W - 2*UI_PAD, y = UI_BOTTOM - (set ? 0 : ui_para_height(w, UI_SMALL, wrong) + 6);
    ui_list_draw_in(&list, 2, UI_TOP, y, list_row, &now);
    if (!saved.count) ui_empty(UI_ICON_ALARM, "No alarms", NULL);
    if (!set) ui_para(UI_PAD, y, w, UI_CENTRE, UI_SMALL, UI_ALERT, wrong);
    if (!list.selected) ui_keys("Back", "Open", "New");
    else ui_keys("Change", chosen()->again ? "Stop" : chosen()->on ? "Turn off" : "Turn on", "New");
}

static void edit_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static const char *const names[] = { N_("Time"), N_("Repeat"), N_("Label"), N_("Sound"), N_("Delete") };
    static char tag[40];
    const struct alarm *a = chosen();
    *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = T(names[i]), .tag = tag };
    *tag = 0;
    if (i == TIME) time_text(tag, sizeof tag, a->hour, a->minute);
    else if (i == REPEAT) repeat_text(tag, sizeof tag, a->days);
    else if (i == NAME) COPY(tag, *a->label ? a->label : T("None|label"));
    else if (i == SOUND) out->mark = a->sound ? UI_ON : UI_OFF;
}

static void week_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = T(days[day_of(i)]),
                            .mark = chosen()->days >> day_of(i) & 1 ? UI_ON : UI_OFF };
}

static void draw(int64_t now)
{
    char detail[32];
    switch (page) {
    case LIST: list_draw(now); break;
    case EDIT:
        ui_title(T("Alarm"));
        ui_list_draw(&rows, 1, edit_row, NULL);
        ui_keys("Back", rows.selected == SOUND ? chosen()->sound ? "Turn off" : "Turn on" :
                rows.selected == DELETE ? "Delete" : "Change", NULL);
        break;
    case CLOCK:
        ui_title(entry.fresh ? T("New alarm") : T("Time"));
        clock_draw();
        break;
    case WEEK:
        ui_title(T("Repeat"));
        ui_list_draw(&week, 1, week_row, NULL);
        ui_keys("Back", chosen()->days >> day_of(week.selected) & 1 ? "Turn off" : "Turn on", presets[next_preset(chosen()->days)].key);
        break;
    case WORDS:
        ui_title(T("Label"));
        ui_editor_draw(&editor, UI_TOP + 12, 44);
        ui_editor_hint(&editor, UI_TOP + 64);
        ui_keys("Cancel", "Save", UI_ERASE);
        break;
    case CONFIRM:
        time_text(detail, sizeof detail, chosen()->hour, chosen()->minute);
        ui_confirm(UI_ICON_DELETE, "Delete this alarm?", detail);
        ui_keys("Back", "Delete", NULL);
        break;
    }
    if (now < note_until) ui_note(note);
}

static int64_t next(int64_t now)
{
    int64_t at = now < note_until ? note_until : APP_IDLE;
    if (page == LIST) { // The timer's row counts down with it.
        int64_t due = list.first ? APP_IDLE : timer_app.next(now);
        return due < at ? due : at;
    }
    if (page != WORDS) return at;
    if (ui_editor_tick(&editor, now)) return now;
    int64_t due = ui_editor_due(&editor);
    return due && due < at ? due : at;
}

static void open(int64_t now)
{
    (void)now;
    page = LIST;
    list = (struct ui_list){0};
    note_until = 0;
}

static bool typing(void) { return page == WORDS && ui_editor_holds(&editor); }

const struct app clock_app = { .name = N_("Clock"), .open = open, .key = key, .draw = draw, .next = next, .typing = typing };
