// Clock: the time here, the way to the alarms and the timer, and the time in
// other cities. Settings has the page that sets it.
#define _POSIX_C_SOURCE 200809L
#include "alarms.h"
#include "app.h"
#include "home.h"
#include "lang.h"
#include "platform.h"
#include "settings.h"
#include "text.h"
#include "timer.h"
#include "ui.h"
#include "when.h"
#include "zone-hint.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

enum { ALARMS, TIMER, CITIES, MOST = 12, MINUTE = 60000, NOTE = 3000 };
static short cities[MOST]; // Their numbers, in the order they were added
static int count;
static enum { FIRST, CITY, ADD } page;
static struct ui_list list, all;
static const char *note;
static int64_t note_until;

static void load(void)
{
    int size = store_load("cities", cities, sizeof cities);
    count = size < 0 ? 0 : size / (int)sizeof *cities;
}
static void keep(void) { store_save("cities", cities, count * (int)sizeof *cities); }

static int chosen(void) { return cities[list.selected - CITIES]; }

// Minutes that a city is ahead of this phone.
static int ahead(int city, int64_t wall)
{
    return zone_offset(home_zone_rule(city), wall) - zone_offset(home_zone_rule(setting(SET_time_zone)), wall);
}

static struct tm there(int city, int64_t wall)
{
    time_t local = (time_t)(wall / 1000 + zone_offset(home_zone_rule(city), wall) * 60);
    struct tm t;
    gmtime_r(&local, &t);
    return t;
}

// "13:12", or "Sun 03:12" if that isn't today.
static void city_row(int city, struct ui_row *out, int64_t now)
{
    static char tag[20];
    int64_t wall = clock_now(now);
    out->text = home_zone_city(city);
    out->tag = wall ? tag : "--:--";
    if (!wall) return;
    struct tm t = there(city, wall);
    int n = when_number(&t) == when_today(wall) ? 0 : snprintf(tag, sizeof tag, "%s ", when_weekday(t.tm_wday));
    when_clock(tag + n, (int)sizeof tag - n, t.tm_hour, t.tm_min);
}

static const char *city_name(int i) { return home_zone_city(home_city(i)); }

// --- keys ---
static enum app_action first_key(enum handset_key k, int64_t now)
{
    list.count = CITIES + count;
    if (k == HS_BACK || k == HS_LEFT) return APP_BACK;
    if (ui_list_key(&list, k)) return APP_DRAW;
    if (k == HS_LEFT_SOFT) app_show("settings", "time");
    else if (k == HS_RIGHT_SOFT && count == MOST) {
        note = N_("Delete one first. There is room for 12.");
        note_until = now + NOTE;
    } else if (k == HS_RIGHT_SOFT) {
        home_cities_sort();
        all = (struct ui_list){ .count = home_cities() };
        page = ADD;
    } else if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    else if (list.selected >= CITIES) page = CITY;
    else app_go(list.selected == ALARMS ? &alarms_app : &timer_app);
    return APP_DRAW;
}

static void add(int city)
{
    int i = 0;
    while (i < count && cities[i] != city) ++i;
    list.selected = CITIES + i;
    if (i < count) return;
    cities[count++] = (short)city;
    keep();
}

static enum app_action key(enum handset_key k, int64_t now)
{
    bool said = note;
    note = NULL;
    if (page == FIRST) {
        enum app_action action = first_key(k, now);
        return action == APP_IGNORED && said ? APP_DRAW : action;
    }
    if (page == ADD && (ui_list_key(&all, k) || ui_list_jump(&all, k, true, city_name))) return APP_DRAW;
    if (page == ADD && (k == HS_OK || k == HS_RIGHT)) add(home_city(all.selected));
    else if (page == CITY && k == HS_RIGHT_SOFT) {
        int i = list.selected - CITIES;
        memmove(cities + i, cities + i + 1, (size_t)(--count - i) * sizeof *cities);
        keep();
    } else if (k != HS_BACK && k != HS_LEFT && k != HS_LEFT_SOFT) return APP_IGNORED;
    page = FIRST;
    return APP_DRAW;
}

// --- drawing ---
static void row(int i, struct ui_row *out, void *ctx)
{
    int64_t now = *(int64_t *)ctx;
    if (page == ADD) city_row(home_city(i), out, now);
    else if (i == ALARMS) alarms_row(out, now);
    else if (i == TIMER) timer_row(out, now);
    else city_row(cities[i - CITIES], out, now);
}

static void city_draw(int64_t now)
{
    char text[40] = "--:--";
    int64_t wall = clock_now(now);
    struct tm t = there(chosen(), wall);
    ui_title(home_zone_city(chosen()));
    if (wall) when_clock(text, sizeof text, t.tm_hour, t.tm_min);
    // The large letters are only digits, so am and pm stand beside them.
    char *half = strpbrk(text, "ap");
    char side[3] = "";
    if (half) { COPY(side, half); *half = 0; }
    int w = ui_width(UI_DIGITS, text), beside = *side ? ui_width(UI_BOLD, side) + 6 : 0, x = (UI_W - w - beside) / 2;
    int y = ui_text(x, 84, w + 1, UI_LEFT, UI_DIGITS, UI_INK, text);
    if (*side) ui_text(x + w + 6, y - ui_height(UI_BOLD) - 4, beside, UI_LEFT, UI_BOLD, UI_ACCENT, side);
    ui_keys("Back", NULL, "Delete");
    if (!wall) return;
    when_date_text(text, sizeof text, WHEN_DAY, &t);
    y = ui_text(0, y + 12, UI_W, UI_CENTRE, UI_BODY, UI_INK, text);
    int off = ahead(chosen(), wall), far = off < 0 ? -off : off, n = 0;
    char time[32] = "";
    if (far >= 60) n = snprintf(time, sizeof time, T(" %d h"), far / 60);
    if (far % 60) snprintf(time + n, sizeof time - n, T(" %d min"), far % 60);
    if (!off) COPY(text, T("The same time as here"));
    else snprintf(text, sizeof text, off > 0 ? T("%s ahead") : T("%s behind"), time + 1);
    ui_text(0, y + 8, UI_W, UI_CENTRE, UI_SMALL, UI_MUTED, text);
}

static void draw(int64_t now)
{
    list.count = CITIES + count;
    if (page == CITY) city_draw(now);
    else if (page == ADD) {
        ui_title(T("Add city"));
        ui_list_draw(&all, 1, row, &now);
        ui_keys("Back", "Choose", NULL);
    } else {
        int y = home_clock(UI_TOP + 4, now) + 4, rows = 4; // Three in large text
        while (ui_list_top(rows) < y) --rows;
        ui_list_draw_in(&list, 1, ui_list_top(rows), UI_BOTTOM, row, &now);
        ui_keys("Set time|clock", "Open", "Add city");
    }
    if (note && now < note_until) ui_note(note);
}

static int64_t next(int64_t now)
{
    int64_t wall = clock_now(now), at = wall ? now + MINUTE - wall % MINUTE : APP_IDLE;
    int64_t timer = page == FIRST && list.first <= TIMER ? timer_app.next(now) : APP_IDLE;
    if (note && note_until > now && note_until < at) at = note_until;
    return timer < at ? timer : at;
}

static void open(int64_t now)
{
    (void)now;
    load();
    page = FIRST;
    list = (struct ui_list){0};
    note = NULL;
}

// A notice opens the page that it came from.
static void show(const char *arg)
{
    if (!strcmp(arg, "alarms")) app_go(&alarms_app);
    else if (!strcmp(arg, "timer")) app_go(&timer_app);
}

const struct app clock_app = { .name = N_("Clock"), .open = open, .key = key, .draw = draw, .next = next, .show = show };
