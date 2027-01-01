#define _POSIX_C_SOURCE 200809L
#include "home.h"
#include "os.h"
#include "platform.h"
#include "settings.h"
#include "zones.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

// Kept by name: an update may move a tool, and a build may lack one.
static char keys[HOME_KEYS][16];
static bool loaded;

int home_key_tool(enum home_key key)
{
    static const char *const first[] = { "settings", "messages", "contacts", "notices" };
    if (!loaded) {
        for (int i = 0; i < HOME_KEYS; ++i) strcpy(keys[i], first[i]);
        char saved[sizeof keys];
        if (store_load("home-keys", saved, sizeof saved) == (int)sizeof saved)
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
const char *home_zone_city(int id) { return zone_of(id)->city; }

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

void date_text(char *out, int size, int64_t now, bool short_day)
{
    struct tm t;
    if (!local(&t, now)) snprintf(out, size, "Clock not set");
    else {
        char day[12], month[12];
        strftime(day, sizeof day, short_day ? "%a" : "%A", &t);
        strftime(month, sizeof month, short_day ? "%b" : "%B", &t);
        snprintf(out, size, "%s %d %s", day, t.tm_mday, month);
    }
}

int home_clock(int y, int64_t now)
{
    char text[28];
    clock_text(text, sizeof text, now);
    y = ui_text(0, y, UI_W, UI_CENTRE, UI_DIGITS, UI_INK, text);
    date_text(text, sizeof text, now, false);
    return ui_text(0, y + 12, UI_W, UI_CENTRE, UI_BODY, UI_MUTED, text);
}

bool home_alerts(int bottom)
{
    int missed = ui_status.missed, unread = ui_status.unread, y = bottom - ALERTS_H;
    bool update = missed < 1 && unread < 1 && os_update.state == UPDATE_READY;
    if (missed < 1 && unread < 1 && !update) return false;
    ui_fill(0, y, UI_W, ALERTS_H, UI_BG);
    ui_fill(0, y, UI_W, 1, UI_LINE);
    char text[3][20] = { "", "", "Update ready" };
    snprintf(text[0], sizeof *text, "%d missed", missed > 99 ? 99 : missed);
    snprintf(text[1], sizeof *text, "%d new", unread > 99 ? 99 : unread);
    const enum ui_icon icons[] = { UI_ICON_CALL_MISSED, UI_ICON_MESSAGES, UI_ICON_RESTART };
    bool shown[] = { missed > 0, unread > 0, update };
    int total = -16;
    for (int i = 0; i < COUNT(icons); ++i) if (shown[i]) total += 30 + ui_width(UI_SMALL, text[i]) + 16;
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
