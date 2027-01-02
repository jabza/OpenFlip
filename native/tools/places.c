#include "places.h"
#include "app.h"
#include "hardware.h"
#include "home.h"
#include "lang.h"
#include "platform.h"
#include "settings.h"
#include "text.h"
#include "ui.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

enum { NEAR_M = 60, FRESH_MS = 600000 };
static struct spot kept[SPOTS];
static bool loaded;

static void load(void)
{
    if (loaded) return;
    loaded = true;
    if (store_load("places", kept, sizeof kept) != sizeof kept) memset(kept, 0, sizeof kept);
    for (int i = 0; i < SPOTS; ++i) kept[i].name[sizeof kept->name - 1] = kept[i].address[sizeof kept->address - 1] = 0;
}

static void save(void) { store_save("places", kept, sizeof kept); }

const struct spot *spot_at(int i)
{
    load();
    return *kept[i].name ? &kept[i] : NULL;
}

void spot_keep(int i, const struct spot *s)
{
    load();
    kept[i] = *s;
    save();
}

void spot_drop(int i)
{
    load();
    if (i < SPOT_LAST) kept[i] = (struct spot){0};
    else {
        memmove(kept + i, kept + i + 1, (size_t)(SPOTS - 1 - i) * sizeof *kept);
        kept[SPOTS - 1] = (struct spot){0};
    }
    save();
}

void spots_forget(void)
{
    load();
    memset(kept + SPOT_LAST, 0, sizeof kept - SPOT_LAST * sizeof *kept);
    save();
}

static double apart(double lat, double lon, double to_lat, double to_lon)
{
    double north = (lat - to_lat) * 111320, east = (lon - to_lon) * 111320 * cos(lat * 0.0174533);
    return sqrt(north * north + east * east);
}

void spot_used(const struct spot *s)
{
    struct spot new = *s;           // may lie in the list itself
    load();
    int at = SPOT_HOME;
    while (at < SPOTS - 1 && (!*kept[at].name || apart(kept[at].latitude, kept[at].longitude, new.latitude, new.longitude) > NEAR_M)) ++at;
    if (at < SPOT_LAST) return;     // it has a row already
    memmove(kept + SPOT_LAST + 1, kept + SPOT_LAST, (size_t)(at - SPOT_LAST) * sizeof *kept);
    kept[SPOT_LAST] = new;
    save();
}

double spot_metres(double latitude, double longitude)
{
    struct position here;
    return place_get(&here) && here.age < FRESH_MS ? apart(here.latitude, here.longitude, latitude, longitude) : -1;
}

double spot_apart(const struct spot *a, const struct spot *b) { return apart(a->latitude, a->longitude, b->latitude, b->longitude); }

bool spot_region(double *latitude, double *longitude)
{
    struct position here;
    if (place_get(&here)) {
        *latitude = here.latitude;
        *longitude = here.longitude;
        return true;
    }
    for (int i = 0; i < SPOTS; ++i) {
        const struct spot *s = spot_at(i);
        if (!s) continue;
        *latitude = s->latitude;
        *longitude = s->longitude;
        return true;
    }
    return home_zone_place(setting(SET_time_zone), latitude, longitude);
}

void spot_distance(char *out, int size, double latitude, double longitude) { spot_length(out, size, spot_metres(latitude, longitude)); }

void spot_length(char *out, int size, double metres)
{
    if (metres < 0) *out = 0;
    else if (metres < 950) snprintf(out, (size_t)size, "%d m", (int)(metres / 10 + 0.5) * 10);
    else if (metres < 9950) snprintf(out, (size_t)size, "%d%c%d km", (int)(metres / 100 + 0.5) / 10, *T(".|decimal point"), (int)(metres / 100 + 0.5) % 10);
    else snprintf(out, (size_t)size, "%d km", (int)(metres / 1000 + 0.5));
}

// --- The page of one ---------------------------------------------------------

static struct spot shown;
static const char *const *rows;
static struct ui_list list;
static void (*chosen)(const struct spot *s, int row);

static enum app_action key(enum handset_key k, int64_t now)
{
    (void)now;
    if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) return APP_BACK;
    if (ui_list_key(&list, k)) return APP_DRAW;
    if (k != HS_OK) return APP_IGNORED;
    chosen(&shown, list.selected);
    return APP_DRAW;
}

static void row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = T(rows[i]);
}

static void draw(int64_t now)
{
    (void)now;
    int step = setting(SET_large_text) ? 43 : 37, top = UI_BOTTOM - list.count * step, w = UI_W - 2*UI_PAD;
    char far[16];
    spot_distance(far, sizeof far, shown.latitude, shown.longitude);
    ui_title(shown.name);
    int y = UI_TOP + 10;
    if (*shown.address) y = ui_para(UI_PAD, y, w, UI_LEFT, UI_BODY, UI_INK, shown.address) + 2;
    ui_text(UI_PAD, y, w, UI_LEFT, UI_SMALL, UI_MUTED, far);
    ui_text(UI_PAD, y, w, UI_RIGHT, UI_SMALL, UI_MUTED, "\u00a9 OpenStreetMap"); // as its licence asks
    ui_list_draw_in(&list, 1, top, UI_BOTTOM, row, NULL);
    ui_keys("Back", "Choose", NULL);
}

static const struct app spot_app = { .name = N_("Place"), .key = key, .draw = draw };

void spot_open(const struct spot *s, const char *const *what, int count, void (*go)(const struct spot *s, int row))
{
    shown = *s;
    rows = what;
    chosen = go;
    list = (struct ui_list){ .count = count };
    app_go(&spot_app);
}
