#include "lookup.h"
#include "app.h"
#include "find/find.h"
#include "hardware.h"
#include "lang.h"
#include "text.h"
#include "ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum { POLL_MS = 200, PATIENCE_MS = 25000, PLACE_MS = 45000, LOST_MS = 4000, FRESH_MS = 600000, FIELDS = 4, SAME_M = 50, SEARCH = -2, HERE = -1 };

static struct {
    char what;                       // as find.h names it, or s for where a way begins
    const char *title;
    enum handset_key first;
    void (*spot)(const struct spot *s);
    void (*article)(const char *article);
} ask;

static enum { WORDS, KINDS, STARTS, WAIT, RESULTS, FAILED } page;
static struct ui_editor editor;
static char words[100];
static struct ui_list kinds, starts, list;
static bool starting;                // a place to begin at is being chosen, here or by name
static struct spot around;           // look near this place instead of where the phone is
static struct spot way_to;           // where the way goes, which is no start
static char answer[FIND_ANSWER_MAX + 1], *found[FIND_RESULTS][FIELDS];
static int64_t until, began;
static bool asked, lost;             // lost: the phone doesn't know where it is

// What the map calls them. An amenity needs no key.
static const struct { const char *name, *tag; } kind[] = {
    { N_("Café"), "cafe" }, { N_("Restaurant"), "restaurant" }, { N_("Takeaway"), "fast_food" }, { N_("Pub"), "pub" },
    { N_("Supermarket"), "shop=supermarket" }, { N_("Pharmacy"), "pharmacy" }, { N_("Cash machine"), "atm" },
    { N_("Toilets"), "toilets" }, { N_("Bus stop"), "highway=bus_stop" }, { N_("Railway station"), "railway=station" },
    { N_("Petrol station"), "fuel" }, { N_("Car park"), "parking" }, { N_("Hospital"), "hospital" }, { N_("Post office"), "post_office" }
};

static bool here(struct position *p) { return place_get(p) && p->age < FRESH_MS; }

static bool near(void) { return ask.what == 'n' && !starting; }

static void start(int64_t now)
{
    page = WAIT;
    asked = lost = false;
    began = now;
    until = now + PLACE_MS;
}

// What is near needs the place first. A name only needs to know the region.
static void send(int64_t now)
{
    struct position p = {0};
    bool known = near() ? here(&p) : spot_region(&p.latitude, &p.longitude);
    if (near() && !known && *around.address) known = true, p.latitude = around.latitude, p.longitude = around.longitude;
    if (near() && !known) return;
    find_ask(starting ? 'p' : ask.what, known, p.latitude, p.longitude, lang_code(), near() ? kind[kinds.selected].tag : words);
    asked = true;
    until = now + PATIENCE_MS;
}

// The rows of where to begin: search, where the phone is, and then the owner's places.
static bool can_start(int i) { return spot_at(i) && (ask.what != 's' || spot_apart(spot_at(i), &way_to) > SAME_M); }
static int start_at(int row)
{
    for (int i = 0; row > 1 && i < SPOTS; ++i) if (can_start(i) && row-- == 2) return i;
    return row ? HERE : SEARCH;
}

static void starts_open(void)
{
    struct position p;
    starting = true;
    page = STARTS;
    starts = (struct ui_list){ .count = 2 };
    for (int i = 0; i < SPOTS; ++i) starts.count += can_start(i);
    starts.selected = here(&p) ? 1 : starts.count > 2 ? 2 : 0;
}

static void begin_at(const struct spot *s, int64_t now)
{
    if (ask.what == 's') { ask.spot(s); return; }
    starting = false;
    around = s ? *s : (struct spot){0};
    if (s && !*around.address) COPY(around.address, around.name);
    start(now), send(now);
}

static void words_open(enum handset_key first, int64_t now)
{
    *words = 0;
    page = WORDS;
    ui_editor_open(&editor, words, sizeof words);
    if (first != HS_NONE) ui_editor_key(&editor, first, now);
}

static void receive(char *text)
{
    text_copy(answer, sizeof answer, text);
    char *at = answer;
    list = (struct ui_list){0};
    while (list.count < FIND_RESULTS && find_line(&at, found[list.count], FIELDS)) ++list.count;
    page = RESULTS;
}

static void open(int64_t now)
{
    kinds = (struct ui_list){ .count = COUNT(kind) };
    around = (struct spot){0};
    starting = false;
    words_open(ask.first, now);
    if (ask.what == 'n') page = KINDS;
    if (ask.what == 's') starts_open();
}

static void closed(void) { find_ask(0, false, 0, 0, "", ""); }

static void choose(int64_t now)
{
    char **f = found[list.selected];
    if (ask.what == 'w') { ask.article(f[0]); return; }
    struct spot s = { .latitude = atof(f[0]), .longitude = atof(f[1]) };
    COPY(s.name, f[2]);
    COPY(s.address, f[3]);
    if (starting) begin_at(&s, now);
    else ask.spot(&s);
}

static enum app_action key(enum handset_key k, int64_t now)
{
    bool back = k == HS_BACK || k == HS_LEFT_SOFT;
    if (page == WORDS) {
        enum ui_edit edit = ui_editor_key(&editor, k, now);
        if (edit == UI_EDIT_CANCEL && !starting) return APP_BACK;
        if (edit == UI_EDIT_CANCEL) page = STARTS;
        if (edit == UI_EDIT_DONE && words[strspn(words, " ")]) start(now), send(now);
        return edit == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
    }
    if (page == KINDS) {
        if (back || k == HS_LEFT) return APP_BACK;
        if (k == HS_OK || k == HS_RIGHT) start(now), send(now);
        else if (!ui_list_key(&kinds, k)) return APP_IGNORED;
        return APP_DRAW;
    }
    if (page == STARTS) {
        struct position p;
        int i = start_at(starts.selected);
        bool go = k == HS_OK || k == HS_RIGHT;
        if (back || k == HS_LEFT) {
            if (ask.what == 's') return APP_BACK;
            starting = false;
            page = KINDS;
        } else if (k >= HS_DIGIT_0 && k <= HS_DIGIT_9) words_open(k, now);
        else if (go && i == SEARCH) words_open(HS_NONE, now);
        else if (go && i == HERE && !here(&p)) return APP_IGNORED;
        else if (go) begin_at(i == HERE ? NULL : spot_at(i), now);
        else if (!ui_list_key(&starts, k)) return APP_IGNORED;
        return APP_DRAW;
    }
    if (back || (k == HS_LEFT && page == RESULTS)) {
        closed();
        page = near() ? KINDS : WORDS;
    }
    else if (page == RESULTS && list.count && (k == HS_OK || k == HS_RIGHT)) choose(now);
    else if (page == RESULTS && list.count && ui_list_key(&list, k)) {}
    else if (page == FAILED && k == HS_OK && lost) starts_open();
    else if (page == FAILED && (k == HS_OK || (k == HS_RIGHT_SOFT && lost))) start(now), send(now);
    else return APP_IGNORED;
    return APP_DRAW;
}

static void kind_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = T(kind[i].name);
}

static void start_row(int row, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static char far[16];
    struct position p;
    int i = start_at(row);
    const struct spot *s = i >= 0 ? spot_at(i) : NULL;
    if (i == SEARCH) out->text = T("Find a place");
    else if (i == HERE) {
        out->text = T("Use my location");
        out->mark = UI_HERE;
        out->dim = !here(&p);
        out->tag = out->dim && place_lost() ? "?" : NULL;
    } else if (i < SPOT_LAST) out->text = i == SPOT_HOME ? T("Home|place") : T("Work|place"), out->tag = s->name;
    else {
        spot_distance(far, sizeof far, s->latitude, s->longitude);
        out->text = s->name;
        out->tag = far;
    }
}

static void result_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static char far[16];
    char **f = found[i];
    bool article = ask.what == 'w';
    out->text = f[article ? 0 : 2];
    out->detail = f[article ? 1 : 3];
    if (article) return;
    spot_distance(far, sizeof far, atof(f[0]), atof(f[1]));
    out->tag = far;
}

static void draw(int64_t now)
{
    (void)now;
    ui_title(near() && page != KINDS ? T(kind[kinds.selected].name) : starting ? T(ask.what == 'n' ? "Near where" : "Where from") : T(ask.title));
    switch (page) {
    case WORDS:
        ui_editor_draw(&editor, UI_TOP + 12, 40);
        ui_editor_hint(&editor, UI_TOP + 60);
        ui_keys("Back", "Search", "Delete");
        break;
    case KINDS:
        ui_list_draw(&kinds, 1, kind_row, NULL);
        ui_keys("Back", "Search", NULL);
        break;
    case STARTS:
        ui_list_draw(&starts, 1, start_row, NULL);
        ui_keys("Back", "Choose", NULL);
        break;
    case WAIT:
        ui_empty(asked ? UI_ICON_SEARCH : UI_ICON_PIN, asked ? N_("Searching") : N_("Looking for where you are"),
                 ask.what == 'w' ? "Wikipedia" : "\u00a9 OpenStreetMap");
        ui_keys("Back", NULL, NULL);
        break;
    case RESULTS:
        if (list.count) ui_list_draw(&list, 2, result_row, NULL);
        else ui_empty(UI_ICON_SEARCH, "Nothing found", NULL);
        ui_keys("Back", list.count ? "Choose" : NULL, NULL);
        break;
    case FAILED:
        if (lost) ui_empty(UI_ICON_PIN, "Can't tell where you are", T("Near a window it's easier."));
        else ui_empty(UI_ICON_WIFI, "Can't search now", T("Check Wi-Fi or mobile data."));
        ui_keys("Back", lost ? "Choose" : "Try again", lost ? "Try again|key" : NULL);
    }
}

static int64_t next(int64_t now)
{
    if (page == WORDS) {
        if (ui_editor_tick(&editor, now)) return now;
        int64_t due = ui_editor_due(&editor);
        return due ? due : APP_IDLE;
    }
    if (page == STARTS) return now + 1000;      // the phone may find out where it is
    if (page != WAIT) return APP_IDLE;
    if (!asked) send(now);
    if (!asked && (now >= until || (place_lost() && now - began >= LOST_MS))) lost = true;
    char *text;
    enum find_state state = asked ? find_look(&text) : lost ? FIND_FAILED : FIND_BUSY;
    if (state == FIND_DONE) receive(text);
    else if (state != FIND_BUSY || now >= until) page = FAILED;
    return page == WAIT ? now + POLL_MS : now;
}

static bool typing(void) { return page == WORDS && ui_editor_holds(&editor); }

static const struct app lookup_app = {
    .name = N_("Search"), .open = open, .close = closed, .key = key, .draw = draw, .next = next, .typing = typing
};

void lookup_place(const char *title, enum handset_key first, void (*then)(const struct spot *s))
{
    ask.what = 'p', ask.title = title, ask.first = first, ask.spot = then;
    app_go(&lookup_app);
}

void lookup_near(void (*then)(const struct spot *s))
{
    ask.what = 'n', ask.title = N_("Nearby"), ask.first = HS_NONE, ask.spot = then;
    app_go(&lookup_app);
}

void lookup_article(const char *title, enum handset_key first, void (*then)(const char *article))
{
    ask.what = 'w', ask.title = title, ask.first = first, ask.article = then;
    app_go(&lookup_app);
}

void lookup_start(const struct spot *to, void (*then)(const struct spot *s))
{
    way_to = *to;
    ask.what = 's', ask.title = "Where from", ask.first = HS_NONE, ask.spot = then;
    starts_open();              // may be open behind the place that the way goes to, and then only comes back
    app_go(&lookup_app);
}
