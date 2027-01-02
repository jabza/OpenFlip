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
enum { POLL_MS = 200, PATIENCE_MS = 25000, PLACE_MS = 45000, FRESH_MS = 600000, FIELDS = 4 };

static struct {
    char what;                       // as find.h names it
    const char *title;
    enum handset_key first;
    void (*spot)(const struct spot *s);
    void (*article)(const char *article);
} ask;

static enum { WORDS, KINDS, WAIT, RESULTS, FAILED } page;
static struct ui_editor editor;
static char words[100];
static struct ui_list kinds, list;
static char answer[FIND_ANSWER_MAX + 1], *found[FIND_RESULTS][FIELDS];
static int64_t until;
static bool asked, lost;             // lost: the phone doesn't know where it is

// What the map calls them. An amenity needs no key.
static const struct { const char *name, *tag; } kind[] = {
    { N_("Café"), "cafe" }, { N_("Restaurant"), "restaurant" }, { N_("Takeaway"), "fast_food" }, { N_("Pub"), "pub" },
    { N_("Supermarket"), "shop=supermarket" }, { N_("Pharmacy"), "pharmacy" }, { N_("Cash machine"), "atm" },
    { N_("Toilets"), "toilets" }, { N_("Bus stop"), "highway=bus_stop" }, { N_("Railway station"), "railway=station" },
    { N_("Petrol station"), "fuel" }, { N_("Car park"), "parking" }, { N_("Hospital"), "hospital" }, { N_("Post office"), "post_office" }
};

static bool here(struct position *p) { return place_get(p) && p->age < FRESH_MS; }

static void start(int64_t now)
{
    page = WAIT;
    asked = lost = false;
    until = now + PLACE_MS;
}

// What is near needs the place first. The rest is better with it, but doesn't wait.
static void send(int64_t now)
{
    struct position p = {0};
    bool known = here(&p);
    if (ask.what == 'n' && !known) return;
    find_ask(ask.what, known, p.latitude, p.longitude, lang_code(), ask.what == 'n' ? kind[kinds.selected].tag : words);
    asked = true;
    until = now + PATIENCE_MS;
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
    *words = 0;
    kinds = (struct ui_list){ .count = COUNT(kind) };
    page = ask.what == 'n' ? KINDS : WORDS;
    ui_editor_open(&editor, words, sizeof words);
    if (ask.first != HS_NONE) ui_editor_key(&editor, ask.first, now);
}

static void closed(void) { find_ask(0, false, 0, 0, "", ""); }

static void choose(void)
{
    char **f = found[list.selected];
    if (ask.what == 'w') { ask.article(f[0]); return; }
    struct spot s = { .latitude = atof(f[0]), .longitude = atof(f[1]) };
    COPY(s.name, f[2]);
    COPY(s.address, f[3]);
    ask.spot(&s);
}

static enum app_action key(enum handset_key k, int64_t now)
{
    bool back = k == HS_BACK || k == HS_LEFT_SOFT;
    if (page == WORDS) {
        enum ui_edit edit = ui_editor_key(&editor, k, now);
        if (edit == UI_EDIT_CANCEL) return APP_BACK;
        if (edit == UI_EDIT_DONE && words[strspn(words, " ")]) start(now), send(now);
        return edit == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
    }
    if (page == KINDS) {
        if (back || k == HS_LEFT) return APP_BACK;
        if (k == HS_OK || k == HS_RIGHT) start(now), send(now);
        else if (!ui_list_key(&kinds, k)) return APP_IGNORED;
        return APP_DRAW;
    }
    if (back || (k == HS_LEFT && page == RESULTS)) {
        closed();
        page = ask.what == 'n' ? KINDS : WORDS;
    }
    else if (page == RESULTS && list.count && (k == HS_OK || k == HS_RIGHT)) choose();
    else if (page == RESULTS && list.count && ui_list_key(&list, k)) {}
    else if (page == FAILED && k == HS_OK) start(now), send(now);
    else return APP_IGNORED;
    return APP_DRAW;
}

static void kind_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = T(kind[i].name);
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
    ui_title(ask.what == 'n' && page != KINDS ? T(kind[kinds.selected].name) : T(ask.title));
    switch (page) {
    case WORDS:
        ui_editor_draw(&editor, UI_TOP + 12, 40);
        ui_editor_hint(&editor, UI_TOP + 60);
        ui_keys("Back", "Search", UI_ERASE);
        break;
    case KINDS:
        ui_list_draw(&kinds, 1, kind_row, NULL);
        ui_keys("Back", "Search", NULL);
        break;
    case WAIT:
        ui_empty(asked ? UI_ICON_SEARCH : UI_ICON_MAP, asked ? N_("Searching") : N_("Looking for where you are"),
                 ask.what == 'w' ? "Wikipedia" : "\u00a9 OpenStreetMap");
        ui_keys("Back", NULL, NULL);
        break;
    case RESULTS:
        if (list.count) ui_list_draw(&list, 2, result_row, NULL);
        else ui_empty(UI_ICON_SEARCH, "Nothing found", NULL);
        ui_keys("Back", list.count ? "Choose" : NULL, NULL);
        break;
    case FAILED:
        if (lost) ui_empty(UI_ICON_MAP, "Can't tell where you are", T("Near a window it's easier."));
        else ui_empty(UI_ICON_WIFI, "Can't search now", T("Check Wi-Fi or mobile data."));
        ui_keys("Back", "Try again", NULL);
    }
}

static int64_t next(int64_t now)
{
    if (page == WORDS) {
        if (ui_editor_tick(&editor, now)) return now;
        int64_t due = ui_editor_due(&editor);
        return due ? due : APP_IDLE;
    }
    if (page != WAIT) return APP_IDLE;
    if (!asked) send(now);
    if (!asked && now >= until) lost = true;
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
