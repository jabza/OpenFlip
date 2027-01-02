// The calendar's screens: a month, a day and an event. What they show and
// change is kept in events.c, which also posts the reminders. Events of Google and
// other calendars come from the mail service and go back to it.
#include "calendar.h"
#include "app.h"
#include "events.h"
#include "lang.h"
#include "mail/mail.h"
#include "os.h"
#include "platform.h"
#include "settings.h"
#include "text.h"
#include "ui.h"
#include "when.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { NOTE_MS = 3000, GRID_TOP = UI_TOP + 24, BELOW = 212, CELL_W = 32, GRID_LEFT = (UI_W - 7*CELL_W)/2 };
enum { OTHERS = 40, CALENDARS = 24, AN_HOUR = 60*60000 };
enum row { TITLE, DATE, TIME, REPEAT, REMINDER, CALENDAR, ROWS }; // The last one is only for a new event.
static enum { MONTH, DAY, VIEW, FORM, NAME, CHOICE, DELETE } page;
static int chosen;                     // The day
static bool picking;                   // The month is open to choose the event's date
static int before;                     // The day to return to then
static struct agenda others[OTHERS];   // Its events from other calendars
static struct entry { short at; short minute; bool other; } listed[EVENTS + OTHERS]; // All of them by time
static int found;
static struct ui_list day_list, form, choice;
static struct event draft;             // Being looked at or made
static struct agenda base;             // The same if it's in another calendar. Without an id it's new there.
static bool elsewhere;                 // It is
static struct calendar calendars[CALENDARS];
static int calendar_count;             // That new events can go to
static struct { char title[MAIL_SUBJECT]; int64_t start; } fresh; // Just saved, and not in the list yet
static bool edited;
static char typed[5], name[sizeof draft.title];
static struct ui_editor editor;
static const char *note;
static int64_t note_until;

static void say(const char *what, int64_t now)
{
    note = what;
    note_until = now + NOTE_MS;
}

static bool noted(int64_t now) { return note && now < note_until; }

static int today(int64_t now)
{
    int64_t wall = wall_clock(now);
    return wall > 0 ? when_today(wall) : 0;
}

static int month_start(int day, int months)
{
    struct tm t = when_date(day);
    t.tm_mday = 1;
    t.tm_mon += months;
    return when_number(&t);
}

struct place calendar_place(int day)
{
    int start = month_start(day, 0), blank = (when_date(start).tm_wday + 6) % 7, at = blank + day - start;
    return (struct place){ at % 7, at / 7, (blank + month_start(day, 1) - start + 6) / 7 };
}

static void choose(int day) { chosen = day < FIRST_DAY ? FIRST_DAY : day > LAST_DAY ? LAST_DAY : day; }

// The same day of another month, or that month's last.
static void step_month(int way)
{
    int day = month_start(chosen, way) + when_date(chosen).tm_mday - 1, last = month_start(chosen, way + 1) - 1;
    choose(day < last ? day : last);
}

static void add(int i, int minute, bool other)
{
    int at = found++;
    for (; at && listed[at-1].minute > minute; --at) listed[at] = listed[at-1];
    listed[at] = (struct entry){ (short)i, (short)minute, other };
}

static void collect(void)
{
    found = 0;
    for (int i = 0; i < event_count(); ++i) if (event_next(event_at(i), chosen) == chosen) add(i, event_at(i)->minute, false);
    int64_t begins = when_moment(chosen, 0), ends = when_moment(chosen + 1, 0);
    int count = mail_agenda(chosen, chosen, others, OTHERS);
    for (int i = 0; i < count; ++i) {
        const struct agenda *e = &others[i];
        bool whole = e->all_day || (e->start < begins && e->end >= ends);
        add(i, whole ? ALL_DAY : e->start < begins ? 0 : (int)((e->start - begins) / 60000), true);
        if (fresh.start && e->start == fresh.start && !strcmp(e->title, fresh.title)) {
            for (int k = 0; k < found; ++k) if (listed[k].other && listed[k].at == i) day_list.selected = k;
            fresh.start = 0;
        }
    }
    day_list.count = found;
    if (day_list.selected >= found) day_list.selected = found ? found - 1 : 0;
}

static const char *title_of(const struct entry *e) { return !e->other ? event_at(e->at)->title : *others[e->at].title ? others[e->at].title : T("No title"); }
static const char *time_of(const struct entry *e)
{
    static char out[40];
    if (e->minute == ALL_DAY) return T("All day");
    const struct agenda *o = e->other ? &others[e->at] : NULL;
    if (o && o->day < chosen) {
        char end[12];
        when_time(end, sizeof end, o->end);
        snprintf(out, sizeof out, T("Until %s"), end);
    } else when_time(out, sizeof out, o ? o->start : when_moment(chosen, e->minute));
    return out;
}

static void date_text(char *out, int size, int day, enum when_date form)
{
    struct tm t = when_date(day);
    when_date_text(out, size, form, &t);
}

// Ids of the other calendars' events are numbers of their own.
static void show_day(uint32_t id, int64_t other)
{
    page = DAY;
    day_list = (struct ui_list){0};
    collect();
    for (int i = 0; i < found; ++i)
        if (listed[i].other ? others[listed[i].at].id == other : event_at(listed[i].at)->id == id) day_list.selected = i;
}

static bool known(void) { return elsewhere ? base.id != 0 : draft.id != 0; }
static void open_form(const struct event *e, enum row row)
{
    draft = *e;
    edited = false;
    *typed = 0;
    form = (struct ui_list){ .count = known() || !calendar_count ? CALENDAR : ROWS, .selected = row };
    page = FORM;
}

// Their reminders are any number of minutes before. What isn't one of ours stays
// as it is until another one is chosen.
enum { OWN_MINUTES = REMINDS };
static int minutes_of(int remind, bool all_day)
{
    static const int timed[] = { MAIL_NO_REMINDER, 0, 10, 60, 24*60 }, days[] = { MAIL_NO_REMINDER, -MORNING, -MORNING, -MORNING, 24*60 - MORNING };
    return remind == OWN_MINUTES ? base.remind : (all_day ? days : timed)[remind];
}
static void open_other(void)
{
    struct event e = { .day = base.day, .minute = ALL_DAY, .remind = OWN_MINUTES };
    if (!base.all_day) e.minute = (int16_t)((base.start - when_moment(base.day, 0)) / 60000);
    COPY(e.title, base.title);
    for (int i = REMINDS - 1; i >= 0; --i) if (minutes_of(i, base.all_day) == base.remind) e.remind = (uint8_t)i;
    open_form(&e, TITLE);
}

static void to_calendar(int64_t id)
{
    elsewhere = id > 0;
    base = (struct agenda){ .calendar = id, .remind = MAIL_NO_REMINDER };
}

static void type_name(void)
{
    COPY(name, draft.title);
    ui_editor_open(&editor, name, sizeof name);
    page = NAME;
}

static void new_event(int64_t now)
{
    struct calendar all[CALENDARS];
    int count = mail_calendars(all, CALENDARS), last = setting(SET_event_calendar);
    calendar_count = 0;
    for (int i = 0; i < count; ++i) if (all[i].writable && all[i].shown) calendars[calendar_count++] = all[i];
    to_calendar(last < 0 || !calendar_count ? 0 : calendars[0].id);
    for (int i = 0; i < calendar_count; ++i) if (calendars[i].id == last) to_calendar(last);
    if (!elsewhere && event_count() == EVENTS) {
        say("The calendar is full. Delete an old event first.", now);
        return;
    }
    // The time is what comes after the name.
    open_form(&(struct event){ .day = chosen, .minute = ALL_DAY }, TIME);
    type_name();
}

// --- month ---
static enum app_action picked(int day)
{
    edited |= day != draft.day;
    draft.day = day;
    chosen = before;
    picking = false;
    page = FORM;
    return APP_DRAW;
}

static enum app_action month_key(enum handset_key k, int64_t now)
{
    switch (k) {
    case HS_LEFT: choose(chosen - 1); break;
    case HS_RIGHT: choose(chosen + 1); break;
    case HS_UP: choose(chosen - 7); break;
    case HS_DOWN: choose(chosen + 7); break;
    case HS_STAR: step_month(-1); break;
    case HS_HASH: step_month(1); break;
    case HS_LEFT_SOFT:
        if (!today(now) || chosen == today(now)) return month_key(HS_BACK, now);
        choose(today(now));
        break;
    case HS_RIGHT_SOFT:
        if (picking) return APP_IGNORED;
        new_event(now);
        break;
    case HS_OK:
        if (picking) return picked(chosen);
        show_day(0, 0);
        break;
    case HS_BACK: return picking ? picked(draft.day) : APP_BACK;
    default: return APP_IGNORED;
    }
    return APP_DRAW;
}

// One bit for each day of the month that has an event.
static uint32_t busy_days(int start, int end)
{
    uint32_t days = 0;
    for (int i = 0; i < event_count(); ++i)
        for (int day = event_next(event_at(i), start); day >= 0 && day < end; day = event_next(event_at(i), day + 1))
            days |= 1u << (day - start);
    return days | mail_agenda_days(start);
}

static void draw_grid(int today)
{
    int start = month_start(chosen, 0), end = month_start(chosen, 1);
    int rows = calendar_place(chosen).rows, h = rows > 5 ? 26 : 31;
    // Six weeks leave no room for the large body font.
    enum ui_font font = ui_height(UI_BODY) > 22 ? UI_SMALL : UI_BODY;
    uint32_t busy = busy_days(start, end);
    const char *letter = T("MTWTFSS|from Monday");
    for (int i = 0; i < 7 && *letter; ++i) {
        char one[5] = { *letter++ };
        for (int n = 1; n < 4 && (*letter & 0xc0) == 0x80; ++n) one[n] = *letter++;
        ui_text(GRID_LEFT + i*CELL_W, UI_TOP + 3, CELL_W, UI_CENTRE, UI_SMALL, UI_MUTED, one);
    }
    for (int day = start; day < end; ++day) {
        struct place p = calendar_place(day);
        int x = GRID_LEFT + p.column*CELL_W, y = GRID_TOP + p.row*h;
        int inset = day == chosen, at = y + (h - ui_height(font))/2 - 2;
        enum ui_tone ink = day == chosen ? UI_ON_SELECT : UI_INK;
        char number[12];
        snprintf(number, sizeof number, "%d", day - start + 1);
        if (day == chosen) ui_select(x, y, CELL_W, h);
        if (day == today) ui_box(x + inset, y + inset, CELL_W - 2*inset, h - 2*inset, inset ? ink : UI_ACCENT);
        ui_text(x, at, CELL_W, UI_CENTRE, font, ink, number);
        if (busy >> (day - start) & 1) ui_fill(x + CELL_W/2 - 2, at + ui_height(font) - 2, 4, 3, ink);
    }
}

static void draw_month(int64_t now)
{
    char title[32];
    date_text(title, sizeof title, chosen, WHEN_MONTH);
    ui_title(title);
    draw_grid(today(now));
    collect();
    int h = ui_height(UI_SMALL) + 3, y = BELOW + 4, lines = (UI_BOTTOM - 4 - y) / h, left = 0;
    for (int i = 0; i < found && i < lines; ++i) {
        int w = ui_width(UI_SMALL, time_of(&listed[i])) + 10;
        if (w > left) left = w;
    }
    ui_fill(UI_PAD, BELOW, UI_W - 2*UI_PAD, 1, UI_LINE);
    for (int i = 0; i < found && i < lines; ++i, y += h) {
        char more[32];
        if (i == lines - 1 && found > lines) {
            snprintf(more, sizeof more, T("%d more"), found - i);
            ui_text(UI_PAD, y, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_MUTED, more);
            break;
        }
        ui_text(UI_PAD, y, left, UI_LEFT, UI_SMALL, UI_MUTED, time_of(&listed[i]));
        ui_text(UI_PAD + left, y, UI_W - 2*UI_PAD - left, UI_LEFT, UI_SMALL, UI_INK, title_of(&listed[i]));
    }
    if (!found) ui_text(0, y + 8, UI_W, UI_CENTRE, UI_SMALL, UI_MUTED, T("No events"));
    ui_keys(today(now) && chosen != today(now) ? "Today" : "Back", picking ? "Choose" : "Open", picking ? NULL : "New");
}

// --- day ---
static enum app_action day_key(enum handset_key k, int64_t now)
{
    collect();
    if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) page = MONTH;
    else if (ui_list_key(&day_list, k)) return APP_DRAW;
    else if ((k == HS_OK || k == HS_RIGHT) && found) {
        const struct entry *e = &listed[day_list.selected];
        elsewhere = e->other;
        calendar_count = 0;
        if (elsewhere) base = others[e->at], page = VIEW;
        else open_form(event_at(e->at), TITLE);
    }
    else if (k == HS_RIGHT_SOFT) new_event(now);
    else return APP_IGNORED;
    return APP_DRAW;
}

static void day_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = title_of(&listed[i]);
    out->detail = time_of(&listed[i]);
}

static void draw_day(int64_t now)
{
    char title[32];
    date_text(title, sizeof title, chosen, WHEN_DAY);
    ui_title(chosen == today(now) ? T("Today") : title);
    collect();
    if (found) ui_list_draw(&day_list, 2, day_row, NULL);
    else ui_empty(UI_ICON_CALENDAR, "No events", NULL);
    ui_keys("Back", found ? "Open" : NULL, "New");
}

// --- an event of another calendar ---
static enum app_action view_key(enum handset_key k)
{
    if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) show_day(0, base.id);
    else if (k == HS_OK && base.writable && !base.repeats) open_other();
    else if (k == HS_RIGHT_SOFT && base.writable) page = DELETE;
    else return APP_IGNORED;
    return APP_DRAW;
}

static const char *minutes_text(int minutes)
{
    static char out[40];
    if (minutes < 120 || minutes % 60) snprintf(out, sizeof out, T("%d min"), minutes);
    else if (minutes < 48*60 || minutes % (24*60)) snprintf(out, sizeof out, T("%d hours"), minutes / 60);
    else snprintf(out, sizeof out, T("%d days"), minutes / (24*60));
    return out;
}
// "10 min before", "At the time", or for a whole day "Sun 03 Jan, 09:00".
static const char *reminder_text(void)
{
    static char out[64];
    if (base.remind == MAIL_NO_REMINDER) return NULL;
    if (base.all_day) {
        int64_t at = base.start - base.remind * 60000LL;
        char day[32], time[12];
        date_text(day, sizeof day, when_today(at), WHEN_DAY);
        when_time(time, sizeof time, at);
        snprintf(out, sizeof out, "%s, %s", day, time);
    } else if (!base.remind) return T("At the time");
    else snprintf(out, sizeof out, T("%s before"), minutes_text(base.remind));
    return out;
}

static int view_line(int y, const char *name, const char *value)
{
    if (!value || !*value) return y;
    int left = ui_width(UI_SMALL, name) + 10, h = ui_height(UI_SMALL);
    ui_text(UI_PAD, y, left, UI_LEFT, UI_SMALL, UI_MUTED, name);
    // A long one goes below its name, as long as the other lines still have room.
    if (ui_width(UI_SMALL, value) > UI_W - 2*UI_PAD - left && y + 3*(h + 6) <= UI_BOTTOM) left = 0, y += h;
    ui_text(UI_PAD + left, y, UI_W - 2*UI_PAD - left, UI_RIGHT, UI_SMALL, UI_INK, value);
    return y + h + 6;
}

static void draw_view(void)
{
    enum { W = UI_W - 2*UI_PAD };
    // Somebody may have changed it in the meantime.
    mail_event(base.id, &base);
    char day[32], last[32], text[80], from[12], to[12];
    ui_title(T("Event"));
    int y = ui_para(UI_PAD, UI_TOP + 8, W, UI_LEFT, UI_BOLD, UI_INK, *base.title ? base.title : T("No title")) + 6;
    date_text(day, sizeof day, base.day, WHEN_DAY);
    date_text(last, sizeof last, base.last, WHEN_DAY);
    when_time(from, sizeof from, base.start);
    when_time(to, sizeof to, base.end);
    if (base.last > base.day) snprintf(text, sizeof text, base.all_day ? "%s \u2013 %s" : "%s, %s \u2013", day, base.all_day ? last : from);
    else snprintf(text, sizeof text, "%s", day);
    y = ui_para(UI_PAD, y, W, UI_LEFT, UI_BODY, UI_INK, text);
    if (base.last > base.day) snprintf(text, sizeof text, base.all_day ? "%s" : "%s, %s", base.all_day ? "" : last, to);
    else if (base.all_day) snprintf(text, sizeof text, "%s", T("All day"));
    else snprintf(text, sizeof text, base.end > base.start ? "%s \u2013 %s" : "%s", from, to);
    if (*text) y = ui_para(UI_PAD, y, W, UI_LEFT, UI_BODY, UI_INK, text);
    if (*base.place) y = ui_para(UI_PAD, y + 4, W, UI_LEFT, UI_SMALL, UI_MUTED, base.place);
    struct calendar all[CALENDARS];
    const char *name = NULL;
    for (int i = mail_calendars(all, CALENDARS) - 1; i >= 0; --i) if (all[i].id == base.calendar) name = all[i].name;
    y += 8;
    ui_fill(UI_PAD, y, W, 1, UI_LINE);
    y = view_line(y + 8, T("Reminder"), reminder_text());
    y = view_line(y, T("Calendar"), name);
    if (base.repeats) ui_text(UI_PAD, y, W, UI_LEFT, UI_SMALL, UI_MUTED, T("Repeats"));
    ui_keys("Back", base.writable && !base.repeats ? "Change" : NULL, base.writable ? "Delete" : NULL);
}

// --- digits typed on the date and the time ---
static void set_minute(int minute)
{
    draft.minute = (int16_t)minute;
    if (minute == ALL_DAY && (draft.remind == TEN_MINUTES || draft.remind == ONE_HOUR)) draft.remind = AT_THE_TIME;
    edited = true;
}

static bool on(enum row row) { return page == FORM && form.selected == (int)row; }
static int pair(int i) { return (typed[2*i] - '0')*10 + typed[2*i + 1] - '0'; }

static void type_time(void) { set_minute(pair(0)*60 + pair(1)); }

// The next such date in the year it has now or later, but not one that's over.
// Another year is chosen in the month.
static bool type_date(void)
{
    struct tm t = { .tm_year = 100, .tm_mon = pair(1) - 1, .tm_mday = pair(0) }; // 2000 had a 29 February.
    int day = when_number(&t), now = today(os_now());
    struct tm real = when_date(day), year = { .tm_year = when_date(draft.day).tm_year, .tm_mday = 1 };
    if (real.tm_mday != t.tm_mday || real.tm_mon != t.tm_mon) return false;
    int from = when_number(&year);
    day = event_next(&(struct event){ .day = day, .repeat = YEARLY }, from > now ? from : now);
    if (day < 0) return false;
    draft.day = day;
    return edited = true;
}

static void type(int digit, int64_t now)
{
    static const int most[2][2] = { { 31, 12 }, { 23, 59 } };
    bool time = on(TIME);
    size_t n = strlen(typed);
    // A digit that can't begin a number, such as 9 for the hour, means 09.
    if (n % 2 == 0 && digit*10 > most[time][n/2]) typed[n++] = '0';
    typed[n++] = (char)('0' + digit);
    typed[n] = 0;
    bool good = n % 2 || pair((int)n/2 - 1) <= most[time][n/2 - 1];
    if (good && n < 4) return;
    if (good && time) type_time();
    else if (good) good = type_date();
    if (!good) say(time ? "No such time" : "No such date", now);
    *typed = 0;
}

// "9" and "10" are whole hours, and "103" is half past ten. Half a date is dropped.
static void finish_typing(void)
{
    if (on(TIME) && *typed) {
        size_t n = strlen(typed);
        if (n == 1) {
            typed[n++] = *typed;
            *typed = '0';
        }
        while (n < 4) typed[n++] = '0';
        type_time();
    }
    *typed = 0;
}

static const char *typed_text(void)
{
    static char out[6];
    const char *digit = typed;
    strcpy(out, on(TIME) ? "__:__" : "__/__");
    for (char *c = out; *c && *digit; ++c) if (*c == '_') *c = *digit++;
    return out;
}

// --- an event ---
static const char *const repeats[REPEATS] = {
    N_("Never"), N_("Every day"), N_("Every week"), N_("Every 2 weeks"), N_("Every month"), N_("Every year")
};

static const char *reminder(int which)
{
    static const char *const names[REMINDS] = { N_("None|reminder"), N_("At the time"), N_("10 min"), N_("1 hour"), N_("1 day") };
    static char out[32];
    if (which == OWN_MINUTES) return base.all_day ? reminder_text() : minutes_text(base.remind);
    if (which != AT_THE_TIME || draft.minute != ALL_DAY) return T(names[which]);
    char time[12];
    when_time(time, sizeof time, when_moment(draft.day, MORNING));
    snprintf(out, sizeof out, T("At %s"), time);
    return out;
}

// Minutes before midnight would help nobody, so an event without a time has
// three of them.
static int reminders(void) { return draft.minute == ALL_DAY ? 3 : REMINDS; }
static int reminder_of(int row) { return draft.minute == ALL_DAY && row == 2 ? ONE_DAY : row; }
static int reminder_row(void) { return draft.remind < reminders() ? draft.remind : reminders() - 1; }

static void save_other(void)
{
    struct agenda e = base;
    bool days = draft.minute == ALL_DAY;
    int64_t length = base.id && !base.all_day ? base.end - base.start : AN_HOUR;
    e.remind = minutes_of(draft.remind, days);
    e.all_day = days;
    e.day = draft.day;
    e.repeat = draft.repeat;
    // A longer one than fits here stays whole unless it was changed.
    char same[sizeof draft.title];
    COPY(same, base.title);
    if (strcmp(same, draft.title)) COPY(e.title, draft.title);
    e.last = e.day + (days && base.all_day ? base.last - base.day : 0);
    e.start = when_moment(e.day, days ? 0 : draft.minute);
    e.end = days ? when_moment(e.last + 1, 0) : e.start + length;
    if (!days && length) e.last = when_today(e.end - 1);
    mail_event_save(&e);
    COPY(fresh.title, e.title);
    fresh.start = e.start;
}

static bool keep(void)
{
    finish_typing();
    if (edited && elsewhere) {
        save_other();
        edited = false;
    }
    if (edited) edited = !event_save(&draft, os_now());
    return !edited;
}

// The phone's own comes first.
static int calendar_row(void)
{
    for (int i = 0; i < calendar_count; ++i) if (elsewhere && calendars[i].id == base.calendar) return i + 1;
    return 0;
}
static const char *calendar_name(int row) { return row ? calendars[row - 1].name : T("This phone"); }

static enum app_action form_key(enum handset_key k, int64_t now)
{
    if (k >= HS_DIGIT_0 && k <= HS_DIGIT_9 && (on(DATE) || on(TIME))) {
        type(k - HS_DIGIT_0, now);
        return APP_DRAW;
    }
    if (*typed && (k == HS_BACK || k == HS_OK || k == HS_RIGHT)) {
        if (k == HS_BACK) typed[strlen(typed) - 1] = 0;
        else if (on(DATE)) return APP_IGNORED;
        else finish_typing();
        return APP_DRAW;
    }
    if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) {
        if (!keep()) {
            say("Not saved. Try again.", now);
            return APP_DRAW;
        }
        // Follow it to another day, unless it repeats on this one.
        if (event_next(&draft, chosen) != chosen) choose(draft.day);
        show_day(draft.id, base.id);
    } else if (k == HS_UP || k == HS_DOWN) {
        finish_typing();
        ui_list_key(&form, k);
    } else if (k == HS_OK || k == HS_RIGHT) {
        if (on(TITLE)) type_name();
        else if (on(DATE)) {
            before = chosen;
            chosen = draft.day;
            page = MONTH;
            picking = true;
        } else if (!on(TIME)) {
            choice = (struct ui_list){ .selected = on(REPEAT) ? draft.repeat : on(CALENDAR) ? calendar_row() : reminder_row() };
            page = CHOICE;
        } else set_minute(draft.minute == ALL_DAY ? MORNING : ALL_DAY);
    } else if (k == HS_RIGHT_SOFT && known()) page = DELETE;
    else return APP_IGNORED;
    return APP_DRAW;
}

static void form_row(int i, struct ui_row *out, void *ctx)
{
    static char date[32], time[12], where[MAIL_NAME];
    (void)ctx;
    bool near = when_date(draft.day).tm_year == when_date(today(os_now())).tm_year;
    switch (i) {
    case TITLE: out->text = draft.title; return;
    case DATE:
        date_text(date, sizeof date, draft.day, near ? WHEN_DAY : WHEN_YEAR);
        out->text = draft.repeat ? T("Starts") : T("Date");
        out->tag = *typed && on(DATE) ? typed_text() : date;
        return;
    case TIME:
        when_time(time, sizeof time, when_moment(draft.day, draft.minute));
        out->text = T("Time");
        out->tag = *typed && on(TIME) ? typed_text() : draft.minute == ALL_DAY ? T("All day") : time;
        return;
    case REPEAT: out->text = T("Repeat"); out->tag = T(repeats[draft.repeat]); return;
    case CALENDAR: // Google names the first one by the whole address. The choice shows that.
        COPY(where, calendar_name(calendar_row()));
        where[strcspn(where, "@")] = 0;
        out->text = T("Calendar");
        out->tag = where;
        return;
    default: out->text = T("Reminder"); out->tag = reminder(draft.remind);
    }
}

static void draw_form(int64_t now)
{
    enum { LIST_END = 246 };
    ui_title(known() ? T("Event") : T("New event"));
    ui_list_draw_in(&form, 1, UI_TOP, LIST_END, form_row, NULL);
    bool cut = on(TITLE) && ui_width(UI_BOLD, draft.title) > UI_W - 2*UI_PAD;
    ui_para(UI_PAD, LIST_END, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_MUTED, cut && !noted(now) ? draft.title : NULL);
    ui_keys("Back", *typed ? on(TIME) ? "Done" : NULL : !on(TIME) ? "Change" : draft.minute == ALL_DAY ? "Set time" : "All day",
            known() ? "Delete" : NULL);
}

static enum app_action name_key(enum handset_key k, int64_t now)
{
    enum ui_edit did = ui_editor_key(&editor, k, now);
    if (did == UI_EDIT_CANCEL) page = *draft.title ? FORM : DAY;
    else if (did == UI_EDIT_DONE && !name[strspn(name, " ")]) editor.error = N_("Give it a name");
    else if (did == UI_EDIT_DONE) {
        edited |= strcmp(draft.title, name) != 0;
        COPY(draft.title, name);
        page = FORM;
    }
    return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
}

static int choices(void) { return form.selected == REPEAT ? (int)REPEATS : form.selected == CALENDAR ? calendar_count + 1 : reminders(); }

static enum app_action choice_key(enum handset_key k)
{
    bool repeat = form.selected == REPEAT;
    choice.count = choices();
    if (ui_list_key(&choice, k)) return APP_DRAW;
    if ((k == HS_OK || k == HS_RIGHT) && form.selected == CALENDAR) {
        int64_t id = choice.selected ? calendars[choice.selected - 1].id : 0;
        if (!id && event_count() == EVENTS) {
            say("The calendar is full. Delete an old event first.", os_now());
            return APP_DRAW;
        }
        to_calendar(id);
        setting_set(SET_event_calendar, id ? (int)id : -1);
    } else if (k == HS_OK || k == HS_RIGHT) {
        uint8_t *value = repeat ? &draft.repeat : &draft.remind;
        uint8_t wanted = (uint8_t)(repeat ? choice.selected : reminder_of(choice.selected));
        edited |= *value != wanted;
        *value = wanted;
    } else if (k != HS_BACK && k != HS_LEFT && k != HS_LEFT_SOFT) return APP_IGNORED;
    page = FORM;
    return APP_DRAW;
}

static void choice_row(int i, struct ui_row *out, void *ctx)
{
    static char text[48];
    (void)ctx;
    if (form.selected == CALENDAR) {
        out->text = calendar_name(i);
        out->mark = i == calendar_row() ? UI_CHOSEN : UI_NOT_CHOSEN;
        return;
    }
    bool repeat = form.selected == REPEAT;
    int value = repeat ? i : reminder_of(i);
    snprintf(text, sizeof text, !repeat && value > AT_THE_TIME ? T("%s before") : "%s", repeat ? T(repeats[value]) : reminder(value));
    out->text = text;
    out->mark = value == (repeat ? draft.repeat : draft.remind) ? UI_CHOSEN : UI_NOT_CHOSEN;
}

static enum app_action delete_key(enum handset_key k, int64_t now)
{
    if (k == HS_OK) {
        edited = false;
        if (elsewhere) mail_event_delete(base.id);
        else if (!event_delete(draft.id, now)) say("Not saved. Try again.", now);
        show_day(0, 0);
    } else if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) page = elsewhere ? VIEW : FORM;
    else return APP_IGNORED;
    return APP_DRAW;
}

// --- the app ---
static enum app_action key(enum handset_key k, int64_t now)
{
    bool said = note != NULL;
    note = NULL;
    enum app_action did = page == MONTH ? month_key(k, now) : page == DAY ? day_key(k, now) : page == VIEW ? view_key(k) : page == FORM ? form_key(k, now) :
                          page == NAME ? name_key(k, now) : page == CHOICE ? choice_key(k) : delete_key(k, now);
    return did == APP_IGNORED && said ? APP_DRAW : did;
}

static void draw(int64_t now)
{
    switch (page) {
    case MONTH: draw_month(now); break;
    case DAY: draw_day(now); break;
    case VIEW: draw_view(); break;
    case FORM: draw_form(now); break;
    case NAME:
        ui_title(*draft.title ? T("Event name") : T("New event"));
        ui_editor_draw(&editor, UI_TOP + 12, 120);
        ui_editor_hint(&editor, UI_TOP + 140);
        ui_keys("Cancel", *draft.title ? "Save" : "Next", "Delete");
        break;
    case CHOICE:
        ui_title(form.selected == REPEAT ? T("Repeat") : form.selected == CALENDAR ? T("Calendar") : T("Reminder"));
        choice.count = choices();
        ui_list_draw(&choice, 1, choice_row, NULL);
        ui_keys("Back", "Choose", NULL);
        break;
    case DELETE: {
        char detail[sizeof base.title + 80];
        ui_title(T("Event"));
        snprintf(detail, sizeof detail, "%s\n%s", elsewhere ? base.title : draft.title,
                 elsewhere ? base.repeats ? T("Only this time. The others stay.") : "" : draft.repeat ? T("Every repeat goes too.") : "");
        ui_confirm(UI_ICON_DELETE, "Delete this event?", detail);
        ui_keys("Back", "Delete", NULL);
    } }
    if (noted(now)) ui_note(note);
}

static int64_t next(int64_t now)
{
    int64_t due = noted(now) ? note_until : APP_IDLE;
    if (page != NAME) return due;
    if (ui_editor_tick(&editor, now)) return now;
    int64_t letter = ui_editor_due(&editor);
    return letter && letter < due ? letter : due;
}

static void open(int64_t now)
{
    page = MONTH;
    chosen = today(now) ? today(now) : FIRST_DAY;
    picking = edited = false;
    note = NULL;
}
static void close(void) { keep(); }
static bool typing(void) { return page == NAME && ui_editor_holds(&editor); }

// A reminder opens its day, with the event selected. "740280 5", or "740280 m5" for
// another calendar's.
static void show(const char *arg)
{
    char *id;
    keep();
    choose((int)strtol(arg, &id, 10));
    picking = false;
    id += strspn(id, " ");
    if (*id == 'm') show_day(0, atoll(id + 1));
    else show_day((uint32_t)strtoul(id, NULL, 10), 0);
}

const struct app calendar_app = {
    .name = N_("Calendar"), .open = open, .close = close, .key = key, .draw = draw, .next = next, .typing = typing, .show = show
};
