#define _POSIX_C_SOURCE 200809L
#include "home.h"
#include "lang.h"
#include "os.h"
#include "phone/phone.h"
#include "platform.h"
#include "settings.h"
#include "when.h"
#include "zones.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

// Kept by name: an update may move a tool, and a build may lack one.
static char keys[HOME_KEYS][16];
static bool loaded;

int home_key_tool(enum home_key key)
{
    static const char *const first[] = { "settings", "messages", "contacts" };
    if (!loaded) {
        for (int i = 0; i < HOME_KEYS; ++i) strcpy(keys[i], first[i]);
        char saved[sizeof keys + sizeof *keys]; // There was a fourth once
        if (store_load("home-keys", saved, sizeof saved) >= (int)sizeof keys)
            for (int i = 0; i < HOME_KEYS; ++i)
                if (memchr(saved + i*sizeof *keys, 0, sizeof *keys)) strcpy(keys[i], saved + i*sizeof *keys);
        loaded = true;
    }
    return tool_find(keys[key]);
}

void home_key_set(enum home_key key, const char *id)
{
    home_key_tool(key);
    memset(keys[key], 0, sizeof *keys);
    snprintf(keys[key], sizeof *keys, "%s", id);
    store_save("home-keys", keys, sizeof keys);
}

static const struct zone *zone_of(int id)
{
    const struct zone *first = NULL;
    for (size_t i = 0; i < sizeof zones / sizeof *zones; ++i) {
        if (zones[i].id == id) return &zones[i];
        if (!zones[i].id) first = &zones[i];
    }
    return first;
}
void home_zone(int id) { zone_set(zone_of(id)->rule, zone_of(id)->name); }
bool home_zone_place(int id, double *latitude, double *longitude)
{
    *latitude = zone_of(id)->north / 100.0;
    *longitude = zone_of(id)->east / 100.0;
    return zone_of(id)->north || zone_of(id)->east;
}
const char *home_zone_city(int id) { return T(zone_of(id)->city); }

static unsigned char by_name[COUNT(zones)];
static int zone_order(const void *a, const void *b)
{
    return phone_name_order(T(zones[*(const unsigned char *)a].city), T(zones[*(const unsigned char *)b].city));
}
void home_cities_sort(void)
{
    for (int i = 0; i < COUNT(zones); ++i) by_name[i] = (unsigned char)i;
    qsort(by_name, COUNT(zones), sizeof *by_name, zone_order);
}
int home_cities(void) { return COUNT(zones); }
int home_city(int i) { return zones[by_name[i]].id; }

const char *home_zone_rule(int id) { return zone_of(id)->rule; }
const char *home_zone_name(int id) { return zone_of(id)->name; }

static bool local(struct tm *t, int64_t now)
{
    time_t wall = (time_t)(wall_clock(now) / 1000);
    return wall > 1735689600 && localtime_r(&wall, t);
}

void clock_text(char *out, int size, int64_t now)
{
    struct tm t;
    if (!local(&t, now)) snprintf(out, size, "--:--");
    else if (setting(SET_clock_12h)) snprintf(out, size, "%d:%02d", (t.tm_hour + 11) % 12 + 1, t.tm_min);
    else snprintf(out, size, "%02d:%02d", t.tm_hour, t.tm_min);
}

void date_text(char *out, int size, int64_t now)
{
    struct tm t;
    if (!local(&t, now)) snprintf(out, size, "%s", T("Clock not set"));
    else when_date_text(out, size, WHEN_DAY, &t);
}

int home_clock(int y, int64_t now)
{
    char text[40];
    clock_text(text, sizeof text, now);
    y = ui_text(0, y, UI_W, UI_CENTRE, UI_DIGITS, UI_INK, text);
    date_text(text, sizeof text, now);
    return ui_text(0, y + 12, UI_W, UI_CENTRE, UI_BODY, UI_MUTED, text);
}

bool home_alerts(int bottom)
{
    int missed = ui_status.missed, unread = ui_status.unread, mails = ui_status.mails, y = bottom - ALERTS_H;
    bool update = missed < 1 && unread < 1 && mails < 1 && os_update.state == UPDATE_READY;
    if (missed < 1 && unread < 1 && mails < 1 && !update) return false;
    ui_fill(0, y, UI_W, ALERTS_H, UI_BG);
    ui_fill(0, y, UI_W, 1, UI_LINE);
    char text[4][32];
    snprintf(text[0], sizeof *text, T("%d missed"), missed > 99 ? 99 : missed);
    snprintf(text[1], sizeof *text, T("%d new"), unread > 99 ? 99 : unread);
    snprintf(text[2], sizeof *text, T("%d mail|new"), mails > 99 ? 99 : mails);
    snprintf(text[3], sizeof *text, "%s", T("Update ready"));
    const enum ui_icon icons[] = { UI_ICON_CALL_MISSED, UI_ICON_MESSAGES, UI_ICON_MAIL, UI_ICON_UPDATE };
    bool shown[] = { missed > 0, unread > 0, mails > 0, update };
    int total = -16;
    for (int i = 0; i < COUNT(icons); ++i) if (shown[i]) total += 30 + ui_width(UI_SMALL, text[i]) + 16;
    if (total > UI_W - 2*UI_PAD) {
        // All three at once: the signs say what the numbers are.
        total = -16;
        for (int i = 0; i < COUNT(icons); ++i) {
            text[i][strcspn(text[i], " ")] = 0;
            if (shown[i]) total += 30 + ui_width(UI_SMALL, text[i]) + 16;
        }
    }
    int x = (UI_W - total) / 2;
    for (int i = 0; i < COUNT(icons); ++i) {
        if (!shown[i]) continue;
        int w = ui_width(UI_SMALL, text[i]);
        ui_icon(x, y + 3, UI_M, icons[i], UI_ACCENT);
        ui_text(x + 30, y + (ALERTS_H - ui_height(UI_SMALL))/2 + 1, w + 1, UI_LEFT, UI_SMALL, UI_INK, text[i]);
        x += 30 + w + 16;
    }
    return true;
}
