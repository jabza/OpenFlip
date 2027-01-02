#define _POSIX_C_SOURCE 200809L
#include "app.h"
#include "address.h"
#include "glide.h"
#include "ride.h"
#include "../hardware.h"
#include "../find/find.h"
#include "../lang.h"
#include "../mail/mail.h"
#include "../media.h"
#include "../os.h"
#include "../platform.h"
#include "../text.h"
#include "../tools/lookup.h"
#include "../tools/track.h"
#include "../tools/trains.h"
#include "../ui.h"
#include <limits.h>
#include <math.h>
#include <stdlib.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum {
    BOOKMARKS = 24, ZOOMS = 16, ROWS = 400, TITLE_MAX = 96, FIELD_MAX = 1000,
    BAR_H = 60, GRID_H = 110,     // typing below a page, and the symbols under it
    TYPING_H = UI_BOTTOM - UI_TOP - BAR_H, // what is left of the page then
    ENTER_MS = 400,
    SETTLE_MS = 900,              // the page's own changes wait this long while typing
    SCROLL_MS = 2500,             // and a busy page shows what a key did after this at the latest
    HEARD_MS = 1000,              // once its script did it, the picture is there sooner
    PLACE_MS = 1000, PLACE_NEW = 60000, NEAR_M = 300,
    REST_MS = 600,
    FIND_MS = 200, FIND_TRIES = 2,
    LAST_SPOTS = 2, LAST_WORDS = 4, FIELD_H = 38
};
enum over { NOTHING, ENTRY, MENU, QUESTION, PROBLEM, KEYS, CLEAR, FETCH };
enum command { M_FILM, M_SUBTITLES, M_CHANGE, M_FORGET, M_SEARCH, M_FRONT, M_BOOKMARK, M_RELOAD, M_FORWARD, M_SITE, M_ZOOM, M_POINTER, M_ADS,
               M_FULL, M_KEYS, M_CLEAR, M_CLOSE, M_COUNT };
struct bookmark { char url[512], title[64]; };
struct zoom { char id[24]; int percent; };

static uint16_t pictures[2][WEB_PIXELS];
static uint16_t *page = pictures[0], *coming = pictures[1];     // whole, and a newer one while it arrives
static int page_rows;
static struct glide glide;
static struct { int64_t until, heard; bool sideways; struct glide_way way; } scroll;    // a key was pressed that may move the page
static const struct web_tool *tool;     // NULL is Browser
static bool glance;             // the start screen was opened from the page, and Back returns there
static bool on_page, painted, loading, ready, asked, full, playing, can_back, can_forward;
static bool map;                        // the page is one, so the bar belongs to it
static int blocking = -1;               // ads on this page's site, -1 if the host can't
static int film;                        // on the page: see message v in link.h
static struct { bool told; int64_t until; } hint;       // that the top left key makes it larger, once
static enum over over;
static int progress, drawn_progress, selected, opened;
static char url[WEB_URL_MAX], title[TITLE_MAX];
// A page that hangs, by the host's word or because Back got no answer. Giving up
// ends the host with it.
enum { BACK_MS = 700, LINE_H = 32, CHECK_H = 50, HINT_MS = 4000 };
enum { TAPPED_MS = 4000 };              // from OK until the page shows a field for it
static struct { bool stuck, ended; int64_t back_at; } grip;
// The site checks the browser before it lets anybody in: since when
static struct { bool on; int64_t since; } check;
static struct { bool set; const struct web_tool *tool; char url[WEB_URL_MAX]; } from;
// For what wants to be dragged and isn't a map, such as a slider: the finger that pulls a map, and the owner moves it.
// The step grows while an arrow is held.
enum { POINT_FIRST = 2, POINT_MORE = 2, POINT_MOST = 16, POINT_HELD_MS = 300 };
static struct { bool on, held; int x, y, step; enum handset_key last; int64_t at; } pointer;

// Lists: the start screen, the menu and the rows of a question.
static struct ui_list front, menu, choices;
static enum command commands[M_COUNT];
static char question[WEB_TEXT_MAX + 1], kind;
static const char *rows[ROWS];
static char problem;
// A file that the page gives. It comes to the host first, then Files gets a copy.
static struct { enum { FETCH_NONE, FETCH_COMES, FETCH_COPIES } at; int got, all; char name[96]; } fetch;

static struct bookmark bookmarks[BOOKMARKS];
static int bookmark_count = -1;

// Text entry on the start screen, or for a field in the page.
static struct ui_editor editor;
static const struct web_action *entry;
static char text[FIELD_MAX];
static struct { bool focused, typing, more, secret, later; char kind; int bottom; int64_t typed_at, left_at, enter_at, tapped_at; } field;
static char reported[FIELD_MAX];
static int reported_at;

// Where the phone is. A tool's file says if it may know. In Browser each site
// asks. Only a page that is on the screen is told.
static struct {
    char site[40];              // the last one in Browser that was allowed to know
    bool used, told, touched;   // for the page that is open
    struct position at, last;      // where the page opened, and what it was told last
    int64_t next;
} here;

// What a tool's start screen has opened out of sight, as the choice rested on a row
static struct { const struct web_action *row; int64_t due; bool placed, told; char url[WEB_URL_MAX]; } ahead;

// Where from and where to, on a screen of their own before a page that needs both. An action that is NULL has none.
static struct {
    const struct web_action *action;
    struct spot from, to;
    bool chosen;                // the owner said where from. Otherwise it is where the phone is, once it knows
    bool there;                 // the page of just these two is the one that is open
    enum { TRIP_FROM, TRIP_TO, TRIP_GO, TRIP_ROWS } row;
} trip;
// What the site said when its page came without what it's for
static char lacks[200];

// The address there, for who comes to fetch something or somebody.
static struct { char text[120]; double latitude, longitude; bool asked; int tries; } street;

static const struct web_action search_action = { .shape = WEB_FIELD, .ask = WEB_WORDS, .label = N_("Search or address") };
static const struct web_action login_action = { .label = N_("Sign in") };

// The page that told of the ride that goes on. It stays open, out of sight when the tool is left.
static struct { const struct web_tool *tool; char url[WEB_URL_MAX]; } ride;
static bool riding(const struct web_tool *t) { return t && t == ride.tool && live_now(t->id); }

static const char *name(void) { return tool ? T(tool->name) : T("Browser"); }
static bool direct(void) { return tool && tool->direct; }
static bool editing(void) { return over == ENTRY || (field.typing && over == NOTHING && on_page); }

static bool send_text(char letter, const char *value)
{
    char packet[WEB_URL_MAX + 2];
    int n = snprintf(packet, sizeof packet, "%c%s", letter, value);
    return n > 1 && n < (int)sizeof packet && web_link_send(packet, (size_t)n);
}

static bool send_number(char letter, int value)
{
    char number[12];
    snprintf(number, sizeof number, "%d", value);
    return send_text(letter, number);
}

// Zoom and bookmarks stay on the phone, outside the browser's own storage.
static const int steps[] = { 50, 60, 67, 75, 85, 100, 125, 150, 200 };
static struct zoom *zooms(void)
{
    static struct zoom saved[ZOOMS];
    static bool loaded;
    if (!loaded && store_load("web-zoom", saved, sizeof saved) != sizeof saved) memset(saved, 0, sizeof saved);
    loaded = true;
    return saved;
}

static int zoom(void)
{
    const char *id = tool ? tool->id : "browser";
    for (struct zoom *z = zooms(); z < zooms() + ZOOMS; ++z)
        if (!strncmp(z->id, id, sizeof z->id)) return z->percent >= 50 && z->percent <= 200 ? z->percent : 100;
    return tool && tool->zoom ? tool->zoom : 75;
}

static bool zoom_step(int way)
{
    const char *id = tool ? tool->id : "browser";
    int now = zoom(), next = now;
    for (int i = 0; i < COUNT(steps) && next == now; ++i) {
        int step = steps[way > 0 ? i : COUNT(steps) - 1 - i];
        if (way > 0 ? step > now : step < now) next = step;
    }
    if (next == now) return false;
    struct zoom *z = zooms(), *end = z + ZOOMS;
    while (z < end - 1 && *z->id && strncmp(z->id, id, sizeof z->id)) ++z;
    snprintf(z->id, sizeof z->id, "%s", id);
    z->percent = next;
    store_save("web-zoom", zooms(), ZOOMS * sizeof *z);
    send_number('z', next);
    return true;
}

static void bookmarks_load(void)
{
    if (bookmark_count >= 0) return;
    int size = store_load("bookmarks", bookmarks, sizeof bookmarks);
    bookmark_count = size > 0 && size % (int)sizeof *bookmarks == 0 ? size / (int)sizeof *bookmarks : 0;
    for (int i = 0; i < bookmark_count; ++i) {
        bookmarks[i].url[sizeof bookmarks[i].url - 1] = 0;
        bookmarks[i].title[sizeof bookmarks[i].title - 1] = 0;
    }
}

static int bookmark_find(const char *address)
{
    for (int i = 0; i < bookmark_count; ++i)
        if (!strcmp(bookmarks[i].url, address)) return i;
    return -1;
}

static void bookmark_drop(int at)
{
    memmove(bookmarks + at, bookmarks + at + 1, (size_t)(--bookmark_count - at) * sizeof *bookmarks);
    store_save("bookmarks", bookmarks, bookmark_count * (int)sizeof *bookmarks);
}

// Cuts at a whole letter, and keeps what a page sent on one line.
static void copy_line(char *out, size_t size, const char *in)
{
    size_t n = strnlen(in, size - 1);
    if (in[n]) while (n && ((unsigned char)in[n] & 0xc0) == 0x80) --n;
    for (size_t i = 0; i < n; ++i) out[i] = (unsigned char)in[i] < ' ' || in[i] == 127 ? ' ' : in[i];
    out[n] = 0;
}

static void bookmark_toggle(void)
{
    int at = bookmark_find(url);
    if (at >= 0) { bookmark_drop(at); return; }
    if (strlen(url) >= sizeof bookmarks->url) return;
    if (bookmark_count == BOOKMARKS) --bookmark_count;
    memmove(bookmarks + 1, bookmarks, (size_t)bookmark_count++ * sizeof *bookmarks);
    char site[40];
    strcpy(bookmarks[0].url, url);
    copy_line(bookmarks[0].title, sizeof bookmarks[0].title, *title ? title : address_site(url, site, sizeof site));
    store_save("bookmarks", bookmarks, bookmark_count * (int)sizeof *bookmarks);
}

// Opening and leaving a page.
static void field_close(void)
{
    // A password or a card number must not outlive its field.
    if (over != ENTRY) memset(text, 0, sizeof text);
    memset(reported, 0, sizeof reported);
    memset(&field, 0, sizeof field);
    field.bottom = -1;
}

static bool bar(void) { return tool && tool->bar; }

enum { PART, WHOLE, TURNED };
static void size_page(int whole)
{
    full = whole;
    send_text('v', whole == TURNED ? WEB_TURNED_SIZE : whole ? "240x320" : bar() ? WEB_SHORT_SIZE : WEB_PAGE_SIZE);
}

static int page_height(void) { return full ? WEB_HEIGHT : bar() ? WEB_SHORT_H : WEB_PAGE_H; }

static void page_ask(void)
{
    if (!ready || asked || (!on_page && !(riding(tool) && *url))) return;
    size_page(PART);
    send_number('z', zoom());
    asked = send_text('o', url);
}

static void fetch_drop(void)
{
    if (fetch.at == FETCH_COMES) send_text('d', "nofile");
    if (fetch.at == FETCH_COPIES) media_untake();
    fetch.at = FETCH_NONE;
}

static void pointer_hide(void);

static void page_open(const char *address)
{
    pointer_hide();
    fetch_drop();
    snprintf(url, sizeof url, "%s", address);
    *title = 0;
    glance = false;
    on_page = loading = true;
    painted = asked = full = can_back = can_forward = false;
    film = 0;
    grip.stuck = check.on = false;
    grip.back_at = 0;
    map = bar();
    here.touched = trip.there = false;
    progress = drawn_progress = 0;
    over = NOTHING;
    field_close();
    page_ask();
}

void web_app_start(const char *address)
{
    opened = -1;
    page_open(address);
}

static bool visit;              // Another app sent the owner here with a link
static void (*visitor)(const char *address);

static void page_drop(void)
{
    pointer_hide();
    trip.there = false;
    grip.stuck = check.on = false;
    grip.back_at = 0;
    on_page = painted = loading = asked = full = playing = can_back = can_forward = glance = false;
    film = 0;
    *url = *ahead.url = 0;
    opened = -1;
    field_close();
}

static int front_start(void);
static void action_open(const struct web_action *a, enum handset_key first);

// Whether nobody is signed in to the tool's site, as its pages said last.
static struct { const struct web_tool *tool; char in; } account;
static const char *account_file(void)
{
    static char file[32];
    snprintf(file, sizeof file, "web-in-%s", tool->id);
    return file;
}

static bool signed_out(void)
{
    if (!tool || !tool->login) return false;
    if (account.tool != tool && store_load(account_file(), &account.in, 1) != 1) account.in = 0;
    account.tool = tool;
    return account.in != 1;
}

// Whether the tool is of no use before that
static bool locked(void) { return signed_out() && tool->actions->account; }

static bool account_set(bool in)
{
    if (!tool || !tool->login || signed_out() != in) return false;
    account.in = in;
    store_save(account_file(), &account.in, 1);
    return true;
}

static void switch_tool(const struct web_tool *next)
{
    if (next != tool) ready = false;
    tool = next;
    trip.action = NULL;
    page_drop();
    over = NOTHING;
    selected = front.first = 0;
    street.asked = false;
    street.tries = 0;
}

// Back to the page of the ride, from wherever the tools have gone meanwhile.
static void ride_return(void)
{
    if (tool != ride.tool) switch_tool(ride.tool);
    if (strcmp(url, ride.url)) page_open(ride.url);
    on_page = true;
}

void web_app_choose(const struct web_tool *next)
{
    // The same tool may still have its page, if it was left a moment ago.
    if (next != tool) switch_tool(next);
    from.set = visit = false;
    trip.action = NULL;
    on_page = glance = false;
    over = NOTHING;
    bookmarks_load();
    front.first = 0;
    selected = front_start();
    if (direct()) action_open(tool->actions, HS_NONE);
    if (riding(next)) ride_return();
}

void web_app_visit(const char *address, void (*answered)(const char *))
{
    web_app_choose(NULL);
    app_go(&web_app);
    web_app_start(address);
    visit = true;
    visitor = answered;
}

static void front_show(void)
{
    on_page = false;
    glance = *url;
    // A row that only opens its page is still where it was. The others moved.
    if (tool && opened >= 0) return;
    front.first = 0;
    selected = front_start();
}

// A link opened Browser, or a place on the map another tool. Return to the one that it came from.
static void page_return(void)
{
    char address[WEB_URL_MAX];
    snprintf(address, sizeof address, "%s", from.url);
    from.set = false;
    switch_tool(from.tool);
    page_open(address);
}

static void page_end(void)
{
    from.set = false;
    page_drop();
    grip.ended = true;
}

// True if there is nothing to go back to but the list of tools.
static bool page_back(int64_t now)
{
    if ((grip.stuck && !check.on) || (grip.back_at && now - grip.back_at >= BACK_MS)) {
        page_end();
        return direct() || visit;
    }
    if (full) {
        send_text('d', "window");
        size_page(PART);
    } else if (can_back) {
        field_close();
        if (!grip.back_at) grip.back_at = now;
        send_text('d', "back");
    } else if (from.set && !trip.action) page_return();
    else {
        if (visit || (direct() && opened >= 0)) return true;
        front_show();
        glance = false;
    }
    return false;
}

// What was looked up last in each tool, for its start screen.
static struct words { char tool[12], text[84]; } words[12];
static void words_load(void)
{
    static bool loaded;
    if (!loaded && store_load("web-words", words, sizeof words) != sizeof words) memset(words, 0, sizeof words);
    loaded = true;
    for (int i = 0; i < COUNT(words); ++i) words[i].tool[sizeof words->tool - 1] = words[i].text[sizeof words->text - 1] = 0;
}

static void words_drop(int at)
{
    memmove(words + at, words + at + 1, (size_t)(COUNT(words) - 1 - at) * sizeof *words);
    memset(words + COUNT(words) - 1, 0, sizeof *words);
    store_save("web-words", words, sizeof words);
}

static void words_keep(const char *text)
{
    struct words new = {0};
    if (strlen(text) >= sizeof new.text) return;    // half a title is no article
    COPY(new.tool, tool->id);
    COPY(new.text, text);
    words_load();
    for (int i = 0; i < COUNT(words); ++i) if (!memcmp(&words[i], &new, sizeof new)) { words_drop(i); break; }
    memmove(words + 1, words, sizeof words - sizeof *words);
    *words = new;
    store_save("web-words", words, sizeof words);
}

// The start screen: the field, then the owner's own rows, then the tool's others.
// Browser lists its bookmarks there and offers the page that is still open.
enum item_kind { ITEM_ACTION, ITEM_RESUME, ITEM_BOOKMARK, ITEM_SPOT, ITEM_WORDS, ITEM_TRAIN, ITEM_JOURNEY };
struct item { enum item_kind what; const struct web_action *action; int index; };
static struct item items[BOOKMARKS + 12];
static int item_count;

static void item_add(enum item_kind what, const struct web_action *a, int index)
{
    if (item_count < COUNT(items)) items[item_count++] = (struct item){ what, a, index };
}

static void items_build(void)
{
    item_count = 0;
    if (!tool) {
        item_add(ITEM_ACTION, &search_action, 0);
        if (painted && *url) item_add(ITEM_RESUME, NULL, 0);
        for (int i = 0; i < bookmark_count; ++i) item_add(ITEM_BOOKMARK, NULL, i);
        return;
    }
    words_load();
    bool out = signed_out(), login = false;      // where others need an account, one row offers to sign in
    for (const struct web_action *a = tool->actions + direct(); a < tool->actions + tool->action_count; ++a) {
        if (a->shape == WEB_WAY) continue;
        if (a->ask == WEB_TRAIN && track_trip()) item_add(ITEM_JOURNEY, NULL, 0);
        if (!out || !a->account || a->shape == WEB_FIELD) item_add(ITEM_ACTION, a, 0);
        if (a == tool->actions && riding(tool)) item_add(ITEM_RESUME, NULL, 0);
        if (out && a->account && !login) {
            item_add(ITEM_ACTION, &login_action, 0);
            login = true;
        }
        if (a->ask == WEB_PLACE)
            for (int i = 0; i < SPOT_LAST + LAST_SPOTS; ++i) if (i < SPOT_LAST || spot_at(i)) item_add(ITEM_SPOT, a, i);
        if (a->ask == WEB_ARTICLE || a->ask == WEB_WORDS)
            for (int i = 0, n = 0; i < COUNT(words) && n < LAST_WORDS; ++i)
                if (!strcmp(words[i].tool, tool->id)) item_add(ITEM_WORDS, a, i), ++n;
        if (a->ask == WEB_TRAIN)
            for (int i = 0; i < JOURNEYS; ++i) if (trains_last(i)) item_add(ITEM_TRAIN, a, i);
    }
    if (direct()) item_add(ITEM_ACTION, tool->actions, 0);
}

static bool has_field(void) { return item_count && items[0].what == ITEM_ACTION && items[0].action->shape == WEB_FIELD; }

// The first of the owner's own rows, as that is the most likely one. Before all, a ride that goes on or to sign in.
static int front_start(void)
{
    items_build();
    for (int i = 0; tool && i < item_count; ++i)
        if (items[i].what == ITEM_RESUME || items[i].what == ITEM_JOURNEY || (items[i].action == &login_action && locked()) || items[i].what == ITEM_WORDS || items[i].what == ITEM_TRAIN || (items[i].what == ITEM_SPOT && spot_at(items[i].index))) return i;
    return 0;
}

static void front_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static char site[40];
    struct item item = items[i + has_field()];
    const struct spot *s = item.what == ITEM_SPOT ? spot_at(item.index) : NULL;
    switch (item.what) {
    case ITEM_ACTION: out->text = T(item.action->label); break;
    case ITEM_RESUME:
        out->text = tool ? live_now(tool->id)->title : *title ? title : address_site(url, site, sizeof site);
        out->tag = T("Open");
        break;
    case ITEM_BOOKMARK: out->text = bookmarks[item.index].title; break;
    case ITEM_WORDS: out->text = words[item.index].text; break;
    case ITEM_TRAIN: out->text = trains_last(item.index); break;
    case ITEM_JOURNEY:
        out->text = live_now(tool->id) ? live_now(tool->id)->title : T("Journey");
        out->tag = live_now(tool->id) && *live_now(tool->id)->tag ? live_now(tool->id)->tag : T("Open");
        out->strong = true;
        break;
    case ITEM_SPOT:
        if (item.index >= SPOT_LAST) { out->text = s->name; break; }
        out->text = item.index == SPOT_HOME ? T("Home|place") : T("Work|place");
        out->tag = s ? s->name : T("Set");
    }
}

static void front_draw(void)
{
    items_build();
    if (selected >= item_count) selected = item_count - 1;
    int y = UI_TOP, field = has_field();
    if (field) {
        bool on = !selected;
        enum ui_tone ink = on ? UI_ON_SELECT : UI_MUTED;
        if (on) ui_select(UI_PAD - 6, y + 3, UI_W - 2*UI_PAD + 12, FIELD_H - 5);
        else ui_box(UI_PAD - 6, y + 3, UI_W - 2*UI_PAD + 12, FIELD_H - 5, UI_LINE);
        ui_icon(UI_PAD, y + (FIELD_H - 24)/2, UI_M, items[0].action->once ? UI_ICON_ASSISTANT : UI_ICON_SEARCH, ink);
        ui_text(UI_PAD + 32, y + (FIELD_H - ui_height(UI_BODY))/2, UI_W - 2*UI_PAD - 34, UI_LEFT, UI_BODY, ink, T(items[0].action->label));
        y += FIELD_H;
    }
    front.count = item_count - field;
    front.selected = selected - field;
    if (front.count) ui_list_draw_in(&front, 1, y, UI_BOTTOM, front_row, NULL);
    else ui_text(0, 150, UI_W, UI_CENTRE, UI_BODY, UI_MUTED, T("No bookmarks yet"));
    bool unset = items[selected].what == ITEM_SPOT && !spot_at(items[selected].index);
    ui_keys("Back", unset ? "Set" : field && !selected && !items[0].action->once ? "Search" : "Open", "Options");
}

static double apart(const struct position *a, double latitude, double longitude)
{
    double north = (a->latitude - latitude) * 111320, east = (a->longitude - longitude) * 111320 * cos(a->latitude * 0.0174533);
    return sqrt(north * north + east * east);
}

// Where the phone is, for the start of a way. An old place is only good for where
// a map opens.
static const struct spot *start_here(const struct web_action *a)
{
    static struct spot s;
    if ((!a->here && !a->start) || !place_get(&here.at) || (here.at.age > 10 * PLACE_NEW && !(direct() && a == tool->actions))) return NULL;
    s = (struct spot){ .latitude = here.at.latitude, .longitude = here.at.longitude };
    COPY(s.address, *street.text && apart(&here.at, street.latitude, street.longitude) < NEAR_M ? street.text : T("My location"));
    return &s;
}

// The address of an action. One that needs an account goes there first while nobody is signed in, and then on.
// It begins where the phone is, unless the owner chose where from.
static const char *action_url(const struct web_action *a, const char *text, const struct spot *to, const struct spot *begin)
{
    static char address[WEB_URL_MAX], login[WEB_URL_MAX];
    struct address_fill with = { lang_code(), text, begin ? begin : start_here(a), to, NULL };
    here.used = with.here && !begin;
    const char *go = a != &login_action && address_fill(address, sizeof address, here.used && a->here ? a->here : a->url, &with) ? address : tool->url;
    return (a == &login_action || (a->account && signed_out())) && address_login(login, sizeof login, tool->login, go) ? login : go;
}

// Its number among the tool's own
static int action_index(const struct web_action *a) { return a == &login_action ? tool->action_count : (int)(a - tool->actions); }

static void action_go(const struct web_action *a, const char *text, const struct spot *to, const struct spot *begin)
{
    page_open(action_url(a, text, to, begin));
    opened = -1;
    app_go(&web_app);       // the screen that asked may lie on top
}

// A place was chosen. Maps has a page for it, with more than one thing to do there.
static const struct web_tool *other(const char *id)
{
    int i = tool_find(id);
    return i >= 0 && tool_listed(i) ? tool_at(i)->web : NULL;
}

static const struct web_action *ask_place(void)
{
    const struct web_action *a = tool->actions;
    while (a->ask != WEB_PLACE) ++a;
    return a;
}

// Where the trip begins, or NULL. The phone's own place only changes here if the phone moves, or learns the street.
static const struct spot *trip_from(void)
{
    const struct spot *s = trip.chosen ? NULL : start_here(trip.action);
    if (s && (spot_apart(s, &trip.from) > NEAR_M || (*street.text && strcmp(s->address, trip.from.address)))) {
        trip.from = *s;
        trip.there = false;
    }
    return *trip.from.address || *trip.from.name ? &trip.from : NULL;
}

static void trip_begin(const struct spot *s)
{
    trip.from = s ? *s : (struct spot){0};
    trip.chosen = s != NULL;
    if (s) spot_used(s);
    trip.there = false;
    trip.row = TRIP_GO;
    app_go(&web_app);
}

static void trip_open(const struct web_action *a, const struct spot *to)
{
    if (trip.action != a) memset(&trip, 0, sizeof trip);
    trip.action = a;
    trip.to = *to;
    trip.there = false;
    trip.row = TRIP_GO;
    on_page = false;
    over = NOTHING;
    if (trip_from()) app_go(&web_app);
    else lookup_start(&trip.to, trip_begin);
}

static void trip_go(void)
{
    if (!trip_from()) { lookup_start(&trip.to, trip_begin); return; }
    if (trip.there && painted) { on_page = true; return; }      // as it was left
    action_go(trip.action, "", &trip.to, &trip.from);
    trip.there = true;
}

// What the two lie apart shows a place of the same name in another country.
static void trip_draw(void)
{
    enum { BLOCK_H = 82, GO_H = 40, WIDE_M = 300000 };
    const struct spot *from = trip_from(), *at[] = { from, &trip.to };
    for (int i = TRIP_FROM; i <= TRIP_TO; ++i) {
        bool on = (int)trip.row == i;
        enum ui_tone ink = on ? UI_ON_SELECT : UI_INK, pale = on ? UI_ON_SELECT : UI_MUTED;
        int y = UI_TOP + 8 + i * (BLOCK_H + 6), w = UI_W - 2*UI_PAD;
        if (on) ui_select(UI_PAD - 6, y, w + 12, BLOCK_H);
        else ui_box(UI_PAD - 6, y, w + 12, BLOCK_H, UI_LINE);
        ui_text(UI_PAD, y + 5, w, UI_LEFT, UI_SMALL, pale, i == TRIP_FROM ? T("From|place") : T("To|place"));
        if (i == TRIP_TO && from) {
            char far[16];
            double metres = spot_apart(from, &trip.to);
            spot_length(far, sizeof far, metres);
            ui_text(UI_PAD, y + 5, w, UI_RIGHT, UI_SMALL, on ? ink : metres > WIDE_M ? UI_ALERT : UI_MUTED, far);
        }
        bool me = !at[i] || !*at[i]->name;      // the phone's own place, or still looking for it
        const char *title = !at[i] ? T("Choose a place") : me ? T("My location") : at[i]->name;
        const char *more = at[i] ? at[i]->address : place_lost() ? T("Can't tell where you are") : T("Looking for where you are");
        if (me) ui_icon(UI_W - UI_PAD - 22, y + 7 + ui_height(UI_SMALL) + (ui_height(UI_BODY) - 24) / 2, UI_M, UI_ICON_PIN, ink);
        int below = ui_text(UI_PAD, y + 7 + ui_height(UI_SMALL), me ? w - 28 : w, UI_LEFT, UI_BODY, ink, title);
        ui_text(UI_PAD, below + 3, w, UI_LEFT, UI_SMALL, pale, strcmp(more, title) ? more : "");
    }
    bool on = trip.row == TRIP_GO;
    int y = UI_BOTTOM - GO_H - 8;
    if (on) ui_select(UI_PAD - 6, y, UI_W - 2*UI_PAD + 12, GO_H);
    else ui_box(UI_PAD - 6, y, UI_W - 2*UI_PAD + 12, GO_H, UI_LINE);
    ui_text(UI_PAD, y + (GO_H - ui_height(UI_BODY)) / 2, UI_W - 2*UI_PAD, UI_CENTRE, UI_BODY, on ? UI_ON_SELECT : UI_INK, T(trip.action->go));
    ui_keys("Back", on ? "Open" : "Change", from ? "Swap|stations" : NULL);
}

static const struct web_action *ways[6];
static int way_count;
static struct { const struct web_action *action; struct spot to; } way;
static void way_begin(const struct spot *s)
{
    struct spot begin = s ? *s : (struct spot){0};
    if (s) spot_used(s);
    action_go(way.action, "", &way.to, s ? &begin : NULL);
}
static void way_chosen(const struct spot *s, int row)
{
    if (row < way_count) {
        way.action = ways[row];
        way.to = *s;
        if (way.action->start && !start_here(way.action)) lookup_start(&way.to, way_begin);
        else way_begin(NULL);
        return;
    }
    from.set = true;
    from.tool = tool;
    snprintf(from.url, sizeof from.url, "%s", *url ? url : tool->url);
    switch_tool(other("uber"));
    trip_open(ask_place(), s);
}

static void spot_chosen(const struct spot *s)
{
    static const char *names[COUNT(ways) + 1];
    struct spot at = *s;
    spot_used(s);
    way_count = 0;
    for (const struct web_action *a = tool->actions; a < tool->actions + tool->action_count && way_count < COUNT(ways); ++a)
        if (a->shape == WEB_WAY) names[way_count] = a->label, ways[way_count++] = a;
    if (!way_count && ask_place()->go) { trip_open(ask_place(), &at); return; }
    if (!way_count) { action_go(ask_place(), "", &at, NULL); return; }
    if (other("uber")) names[way_count] = N_("Uber there");
    spot_open(&at, names, way_count + (other("uber") != NULL), way_chosen);
}

static int own_spot;
static void own_chosen(const struct spot *s)
{
    spot_keep(own_spot, s);
    app_go(&web_app);
}

static void own_ask(int i, enum handset_key first)
{
    own_spot = i;
    lookup_place(i == SPOT_HOME ? N_("Home|place") : N_("Work|place"), first, own_chosen);
}

// The title of an article, what to search for, or a question
static void words_chosen(const char *these)
{
    char go[FIELD_MAX];
    const struct web_action *a = tool->actions;
    while (a->ask != WEB_ARTICLE && a->ask != WEB_WORDS) ++a;
    COPY(go, these);
    if (!a->once) words_keep(go);
    for (char *c = go; a->ask == WEB_ARTICLE && *c; ++c) if (*c == ' ') *c = '_';
    action_go(a, go, NULL, NULL);
}

static void train_chosen(const struct journey *j)
{
    static char address[WEB_URL_MAX];
    const struct web_action *a = tool->actions;
    while (a->ask != WEB_TRAIN) ++a;
    struct address_fill with = { .language = lang_code(), .journey = j };
    page_open(address_fill(address, sizeof address, j->back ? a->back : a->url, &with) ? address : tool->url);
    opened = -1;
    app_go(&web_app);
}

static void entry_open(const struct web_action *a)
{
    over = ENTRY;
    entry = a;
    *text = 0;
    ui_editor_open(&editor, text, sizeof text);
    editor.mode = UI_LOWER;
}

static void action_open(const struct web_action *a, enum handset_key first)
{
    switch (a->ask) {
    case WEB_WORDS: entry_open(a); break;
    case WEB_ARTICLE: lookup_article(a->label, first, words_chosen); break;
    case WEB_PLACE: lookup_place(a->label, first, spot_chosen); break;
    case WEB_NEAR: lookup_near(spot_chosen); break;
    case WEB_TRAIN: trains_ask(first, train_chosen); break;
    case WEB_TICKETS: app_go(&tickets_app); break;
    default:
        over = NOTHING;
        if ((painted || loading) && opened == action_index(a)) on_page = true; // as it was left
        else {
            const char *address = action_url(a, "", NULL, NULL);
            page_open(*ahead.url && ahead.told && ahead.row == a && ahead.placed == here.used ? ahead.url : address);
            opened = action_index(a);
        }
    }
}

static void choose(struct item item)
{
    switch (item.what) {
    case ITEM_ACTION: action_open(item.action, HS_NONE); break;
    case ITEM_RESUME:
        if (tool) ride_return();
        on_page = true;
        break;
    case ITEM_BOOKMARK: opened = -1; page_open(bookmarks[item.index].url); break;
    case ITEM_SPOT: {
        const struct spot *s = spot_at(item.index);
        if (s) spot_chosen(s);
        else own_ask(item.index, HS_NONE);
        break;
    }
    case ITEM_TRAIN: trains_again(item.index, train_chosen); break;
    case ITEM_JOURNEY: track_open(track_trip()); break;
    case ITEM_WORDS: {
        char again[sizeof words->text];
        COPY(again, words[item.index].text);
        words_chosen(again);
    }
    }
}

static bool trip_key(enum handset_key key)
{
    switch (key) {
    case HS_DOWN: trip.row = (trip.row + 1) % TRIP_ROWS; return true;
    case HS_UP: trip.row = (trip.row + TRIP_ROWS - 1) % TRIP_ROWS; return true;
    case HS_OK: case HS_RIGHT:
        if (trip.row == TRIP_FROM) lookup_start(&trip.to, trip_begin);
        else if (trip.row == TRIP_TO) lookup_place(trip.action->label, HS_NONE, spot_chosen);
        else trip_go();
        return true;
    case HS_RIGHT_SOFT: {
        if (!trip_from()) return false;
        struct spot to = trip.to;
        trip.to = trip.from;
        trip.from = to;
        trip.chosen = true;
        trip.there = false;
        return true;
    }
    default: return false;
    }
}

static bool front_key(enum handset_key key, int64_t now)
{
    items_build();
    if (selected >= item_count) selected = item_count - 1;
    if (key >= HS_DIGIT_0 && key <= HS_DIGIT_9 && has_field()) {
        // Start typing without going to the field first.
        selected = 0;
        action_open(items[0].action, key);
        return over != ENTRY || ui_editor_key(&editor, key, now) != UI_EDIT_IGNORED;
    }
    switch (key) {
    case HS_DOWN: selected = (selected + 1) % item_count; return true;
    case HS_UP: selected = (selected + item_count - 1) % item_count; return true;
    case HS_OK: case HS_RIGHT: choose(items[selected]); return true;
    case HS_RIGHT_SOFT:
        over = MENU;
        menu.selected = menu.first = 0;
        return true;
    default: return false;
    }
}

// Asks for the address where the phone is, for the tools that send somebody there.
static int64_t street_tick(int64_t now)
{
    bool wanted = false;
    for (int i = 0; tool && i < tool->action_count; ++i)
        wanted |= tool->actions[i].start && strstr(tool->actions[i].url, "{from}");
    struct position p;
    if (!wanted || on_page || street.tries > FIND_TRIES) return APP_IDLE;
    if (!place_get(&p) || p.age > PLACE_NEW) return now + PLACE_MS;
    if (*street.text && apart(&p, street.latitude, street.longitude) < NEAR_M / 4) return APP_IDLE;
    if (!street.asked) {
        find_ask('a', true, p.latitude, p.longitude, lang_code(), "");
        street.latitude = p.latitude;
        street.longitude = p.longitude;
        *street.text = 0;
        street.asked = true;
        ++street.tries;
    }
    char *answer, *part[4];
    enum find_state state = find_look(&answer);
    if (state == FIND_BUSY) return now + FIND_MS;
    street.asked = false;
    if (state == FIND_DONE && find_line(&answer, part, COUNT(part)))
        snprintf(street.text, sizeof street.text, "%.60s%s%.50s", part[2], *part[3] ? ", " : "", part[3]);
    return *street.text ? APP_IDLE : now + PLACE_MS;
}

// Opens what will probably be next while the owner still chooses: the page of a row, or for one that asks
// for a place first, the page that can go on from there. While nobody is signed in that is where they do, since
// a site may check the browser for minutes before it shows the form. A browser that ends over it isn't asked
// again, so a phone without the memory doesn't try for ever.
static int64_t ahead_tick(int64_t now)
{
    if (!tool || !tool->ahead || on_page || *url || !ready || over != NOTHING || riding(tool)) return APP_IDLE;
    if (trip.action && (signed_out() || !trip_from())) return APP_IDLE;
    // The street comes a moment after the place. Without it the page would begin twice.
    if (trip.action && !trip.chosen && !*street.text && street.tries <= FIND_TRIES) return now + PLACE_MS;
    struct item item = items[selected];
    const struct web_action *row = trip.action ? NULL : locked() ? &login_action : item.what == ITEM_ACTION && item.action->ask == WEB_OPEN ? item.action : NULL;
    const char *address = trip.action ? action_url(trip.action, "", &trip.to, &trip.from) : row ? action_url(row, "", NULL, NULL) : tool->ahead;
    if (!*ahead.url || row != ahead.row || (trip.action && strcmp(address, ahead.url)) || (row && here.used != ahead.placed)) {
        snprintf(ahead.url, sizeof ahead.url, "%s", address);
        ahead.row = row;
        ahead.placed = here.used;
        ahead.due = now + REST_MS;
        ahead.told = false;
    }
    if (ahead.told) return APP_IDLE;
    if (now < ahead.due) return ahead.due;
    size_page(PART);
    send_number('z', zoom());
    ahead.told = send_text('w', ahead.url);
    return APP_IDLE;
}

static void entry_done(void)
{
    char address[WEB_URL_MAX];
    if (tool) {
        const char *these = text + strspn(text, " ");
        struct address_fill with = { .language = lang_code(), .text = these };
        if (!*these) return;
        if (address_fill(address, sizeof address, entry->url, &with)) words_chosen(these);
        else editor.error = N_("This is too long");
    } else if (address_typed(address, sizeof address, text)) {
        opened = -1;
        page_open(address);
    } else editor.error = N_("Use words or a web address");
}

static void entry_draw(void)
{
    ui_title(T(entry->label));
    ui_editor_draw(&editor, UI_TOP + 12, 40);
    ui_editor_hint(&editor, UI_TOP + 60);
    ui_keys("Back", entry->once ? "Open" : "Search", "Delete");
}

static void pointer_send(char what)
{
    char line[24];
    snprintf(line, sizeof line, "%c %d %d", what, pointer.x, pointer.y);
    send_text('i', line);
}

static void pointer_hide(void)
{
    if (pointer.held) pointer_send('r');
    if (pointer.on) pointer_send('l');
    pointer.on = pointer.held = false;
}

static void pointer_show(int x, int y)
{
    if (x < 0 || x >= UI_W || y < 0 || y >= UI_BOTTOM - UI_TOP) return;
    pointer.on = true;
    pointer.held = false;
    pointer.x = x;
    pointer.y = y;
    pointer_send('m');
}

enum { POINT_W = 12, POINT_H = 18 };
// Draws it over pixels with w to a row. They begin at left and top of the page and end at right and bottom.
static void pointer_paint(uint16_t *to, int w, int left, int top, int right, int bottom)
{
    static const char shape[POINT_H][POINT_W + 1] = {
        "#", "##", "#.#", "#..#", "#...#", "#....#", "#.....#", "#......#", "#.......#", "#........#", "#.........#", "#......####",
        "#...#..#", "#..##..#", "#.#  #..#", "##   #..#", "      #..#", "      ###"
    };
    uint32_t c = pointer.held ? 0x20C060 : 0xFFFFFF;
    uint16_t inner = (uint16_t)((c >> 8 & 0xF800) | (c >> 5 & 0x07E0) | (c >> 3 & 0x1F));
    for (int i = 0; i < POINT_H; ++i)
        for (int k = 0; k < POINT_W && shape[i][k]; ++k) {
            int x = pointer.x + k, y = pointer.y + i;
            if (shape[i][k] != ' ' && x < right && y < bottom) to[(y - top) * w + x - left] = shape[i][k] == '#' ? 0 : inner;
        }
}

// The address the owner last gave a web tool. An empty field for one starts with it there, and with the one of their
// first account in Mail before they gave any. Never in Browser: any page can move on to a field of its own when OK is
// pressed somewhere else, and would learn who they are.
struct email { char at[MAIL_ADDRESS]; };

static struct email email_last(void)
{
    struct email e = { "" };
    int n = store_load("email", e.at, sizeof e.at - 1);
    e.at[n > 0 ? n : 0] = 0;
    return e;
}

static void email_keep(void)
{
    const char *at = strchr(text, '@');
    if (!tool || field.kind != 'm' || !at || at == text || !strchr(at, '.') || strpbrk(text, " ,;") || strlen(text) >= MAIL_ADDRESS) return;
    if (strcmp(text, email_last().at)) store_save("email", text, (int)strlen(text));
}

// The menu belongs to the page, or to the start screen when that is showing.
static void menu_build(void)
{
    int n = 0;
    bool behind = direct() && painted;  // the map, behind its start screen
    if (on_page) {
        if (film && !full) commands[n++] = M_FILM;
        if (film > 1) commands[n++] = M_SUBTITLES;
        if (!tool) commands[n++] = M_SEARCH;
        commands[n++] = M_FRONT;
        if (!tool && painted) commands[n++] = M_BOOKMARK;
        commands[n++] = M_RELOAD;
        if (can_forward) commands[n++] = M_FORWARD;
    } else {
        items_build();
        struct item item = items[selected < item_count ? selected : 0];
        bool own = item.what == ITEM_SPOT && item.index < SPOT_LAST && spot_at(item.index);
        if (own) commands[n++] = M_CHANGE;
        if (own || item.what == ITEM_BOOKMARK || item.what == ITEM_WORDS || item.what == ITEM_TRAIN || (item.what == ITEM_SPOT && item.index >= SPOT_LAST))
            commands[n++] = M_FORGET;
        if (behind) commands[n++] = M_RELOAD;
        if (tool && !direct()) commands[n++] = M_SITE;
    }
    commands[n++] = M_ZOOM;
    if (on_page && painted && !full) commands[n++] = M_POINTER;
    if (on_page && blocking >= 0) commands[n++] = M_ADS;
    if (on_page ? !film && !full : behind) commands[n++] = M_FULL;
    commands[n++] = M_KEYS;
    if (!on_page) commands[n++] = M_CLEAR;
    if (on_page || behind) commands[n++] = M_CLOSE;
    menu.count = n;
}

static void menu_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static char percent[12];
    switch (commands[i]) {
    case M_CHANGE: out->text = T("Change"); break;
    case M_FORGET: out->text = T("Remove"); break;
    case M_SEARCH: out->text = T("Search or address"); break;
    case M_FRONT: out->text = tool ? T("Start screen") : T("Bookmarks"); break;
    case M_BOOKMARK: out->text = bookmark_find(url) >= 0 ? T("Remove bookmark") : T("Bookmark page"); break;
    case M_RELOAD: out->text = loading ? T("Stop loading") : T("Reload"); break;
    case M_FORWARD: out->text = T("Forward"); break;
    case M_SITE: out->text = T("Open the website"); break;
    case M_ZOOM:
        snprintf(percent, sizeof percent, "- %d%% +", zoom());
        out->text = T("Page size"); out->tag = percent;
        break;
    case M_POINTER: out->text = T("Pointer"); break;
    case M_FILM: case M_FULL: out->text = T("Full screen"); break;
    case M_SUBTITLES: out->text = T("Subtitles"); out->mark = film > 2 ? UI_ON : UI_OFF; break;
    case M_ADS: out->text = T("Block ads"); out->mark = blocking ? UI_ON : UI_OFF; break;
    case M_KEYS: out->text = T("Keys"); break;
    case M_CLEAR: out->text = tool ? T("Sign out and clear") : T("Clear browsing data"); break;
    default: out->text = T("Close");
    }
}

// "Sign out and clear" also takes what this tool has on its start screen, and the address that fields start with.
static void tool_forget(void)
{
    if (tool) store_save("email", "", 0);
    words_load();
    for (int i = COUNT(words) - 1; tool && i >= 0; --i) if (!strcmp(words[i].tool, tool->id)) words_drop(i);
    for (const struct web_action *a = tool ? tool->actions : NULL; a && a < tool->actions + tool->action_count; ++a)
        if (a->ask == WEB_PLACE) spots_forget();
        else if (a->ask == WEB_TRAIN) trains_forget(), track_forget();
    account_set(false);
    if (tool) live_end(tool->id);
}

static void forget(struct item item)
{
    if (item.what == ITEM_SPOT) spot_drop(item.index);
    else if (item.what == ITEM_WORDS) words_drop(item.index);
    else if (item.what == ITEM_TRAIN) trains_drop(item.index);
    else bookmark_drop(item.index);
}

static bool menu_key(enum handset_key key, bool *leave)
{
    menu_build();
    if (ui_list_key(&menu, key)) return true;
    enum command c = commands[menu.selected < menu.count ? menu.selected : 0];
    if (key == HS_BACK || key == HS_LEFT_SOFT) { over = NOTHING; return true; }
    if (c == M_ZOOM && (key == HS_LEFT || key == HS_RIGHT)) return zoom_step(key == HS_RIGHT ? 1 : -1);
    if (key != HS_OK) return false;
    over = NOTHING;
    switch (c) {
    case M_CHANGE: own_ask(items[selected].index, HS_NONE); break;
    case M_FORGET: forget(items[selected]); break;
    case M_SEARCH: entry_open(&search_action); break;
    case M_FRONT: trip.action = NULL; front_show(); break;
    case M_BOOKMARK: bookmark_toggle(); break;
    case M_RELOAD: on_page = true; send_text('d', loading ? "stop" : "reload"); break;
    case M_FORWARD: send_text('d', "forward"); break;
    case M_SITE: opened = -1; page_open(tool->url); break;
    case M_ZOOM: over = MENU; return zoom_step(1);
    case M_POINTER: pointer_show(UI_W / 2, (UI_BOTTOM - UI_TOP) / 2); break;
    case M_FULL: on_page = true; size_page(WHOLE); break;
    case M_FILM: send_text('d', "film"); break;          // and message f follows
    case M_SUBTITLES: send_text('d', "subtitles"); break;
    case M_ADS: send_number('j', blocking = !blocking); break;     // and the page loads again
    case M_KEYS: over = KEYS; break;
    case M_CLEAR: over = CLEAR; break;
    default: page_end(); *leave = true;
    }
    return true;
}

// Questions from the page. Scripts there wait for the answer.
static void answer(int n)
{
    send_number('a', n);
    over = fetch.at ? FETCH : NOTHING;
}

// An address that was a file all along leaves no page behind it.
static void page_or_front(bool *leave)
{
    if (painted) return;
    on_page = false;
    *leave = direct();
}

static bool row_enabled(int i) { return rows[i][0] == ' '; }

static void choice_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = rows[i] + 1;
    out->dim = !row_enabled(i);
    out->mark = i == atoi(question) ? UI_CHOSEN : UI_NO_MARK;
}

static bool question_key(enum handset_key key, bool *leave)
{
    static const char *const letters[] = { "abc", "def", "ghi", "jkl", "mno", "pqrs", "tuv", "wxyz" };
    if (key == HS_BACK || key == HS_LEFT_SOFT) {
        answer(-1);
        if (kind == 'd') page_or_front(leave);
        return true;
    }
    if (kind != 'o') {
        if (key != HS_OK) return false;
        if (kind == 'd') fetch.at = FETCH_COMES;
        if (kind == 'p') address_site(url, here.site, sizeof here.site);
        if (kind != 'l') { answer(0); return true; }
        // Another site gets Browser's own storage, never this tool's session.
        char address[WEB_URL_MAX];
        if (strlen(question) >= sizeof address) { answer(-1); return true; }
        strcpy(address, question);
        answer(-1);
        from.set = true;
        from.tool = tool;
        memcpy(from.url, url, sizeof url);
        switch_tool(NULL);
        page_open(address);
        return true;
    }
    if (ui_list_key(&choices, key)) return true;
    if (key == HS_OK) {
        if (!row_enabled(choices.selected)) return false;
        answer(choices.selected);
        return true;
    }
    if (key < HS_DIGIT_2 || key > HS_DIGIT_9) return false;
    // Jump through a long list, such as countries, by the first letter.
    for (int i = 1; i <= choices.count; ++i) {
        int next = (choices.selected + i) % choices.count;
        const char *c = rows[next] + 1;
        while (*c == ' ') ++c;
        if (!row_enabled(next) || !*c || !strchr(letters[key - HS_DIGIT_2], tolower((unsigned char)*c))) continue;
        choices.selected = next;
        return true;
    }
    return false;
}

static void question_draw(void)
{
    char site[40], line[120];
    if (kind == 'o') {
        ui_title(T("Choose"));
        ui_list_draw(&choices, 1, choice_row, NULL);
        ui_keys("Back", "Choose", NULL);
        return;
    }
    address_site(kind == 'l' ? question : url, site, sizeof site);
    if (kind == 'l') {
        snprintf(line, sizeof line, T("%s isn't part of %s."), site, name());
        ui_confirm(UI_ICON_BROWSER, "Open in Browser?", line);
        ui_keys("Back", "Open", NULL);
    } else if (kind == 'u') {
        ui_confirm(UI_ICON_WARNING, "Leave this page?", T("Changes that you made may be lost."));
        ui_keys("Back", "Leave", NULL);
    } else if (kind == 'p') {
        snprintf(line, sizeof line, T("%s wants to know where this phone is."), site);
        ui_confirm(UI_ICON_PIN, "Share your location?", line);
        ui_keys("No", "Share", NULL);
    } else if (kind == 'd') {
        ui_confirm(UI_ICON_FILES, "Download this file?", question);
        ui_keys("Back", "Download", NULL);
    } else {
        ui_title(site);
        int h = ui_para_height(UI_W - 2*UI_PAD, UI_BODY, question), room = UI_BOTTOM - UI_TOP - 16;
        ui_para(UI_PAD, UI_TOP + 8 + (h < room ? (room - h)/2 : 0), UI_W - 2*UI_PAD, UI_CENTRE, UI_BODY, UI_INK, question);
        ui_keys(kind == 'c' ? "Cancel" : "Back", "OK", NULL);
    }
}

static void fetch_draw(void)
{
    char got[24], all[24], line[64];
    media_size(got, sizeof got, (int64_t)fetch.got * 1000);
    media_size(all, sizeof all, (int64_t)fetch.all * 1000);
    snprintf(line, sizeof line, fetch.all ? "%s / %s" : "%s", got, all);
    ui_empty(UI_ICON_FILES, fetch.name, line);
    if (fetch.all) ui_bar(UI_PAD*3, UI_BOTTOM - 36, UI_W - 6*UI_PAD, 12, fetch.got, fetch.all);
    ui_keys("Cancel", NULL, NULL);
}

static bool fetch_key(enum handset_key key, bool *leave)
{
    if (key != HS_BACK && key != HS_LEFT_SOFT) return false;
    fetch_drop();
    over = NOTHING;
    page_or_front(leave);
    return true;
}

static bool fetch_failed(char why)
{
    fetch.at = FETCH_NONE;
    problem = why;
    over = PROBLEM;
    return true;
}

// Trying again wouldn't help, and the page is still there.
static bool final(void) { return problem == 'k' || problem == 'f' || problem == 'x'; }

static void problem_draw(void)
{
    static const struct { char code; enum ui_icon icon; const char *title, *detail; } all[] = {
        { 'n', UI_ICON_WIFI, N_("Can't reach the site"), N_("Check Wi-Fi or mobile data.") },
        { 'd', UI_ICON_WIFI, N_("Site not found"), N_("Check the address and the connection.") },
        { 't', UI_ICON_CLOCK, N_("Still waiting"), N_("The site is slow, or the connection dropped.") },
        { 's', UI_ICON_LOCK, N_("Not secure"), N_("The site couldn't prove who it is, so nothing was sent.") },
        { 'c', UI_ICON_CLOCK, N_("Check the clock"), N_("The site's certificate has other dates than this phone.") },
        { 'm', UI_ICON_STORAGE, N_("Out of memory"), N_("This page needs more than the phone has.") },
        { 'k', UI_ICON_INFO, N_("Can't show this"), N_("The phone has nothing that opens this kind of file.") },
        { 'f', UI_ICON_STORAGE, N_("No room on the phone"), N_("Delete something in Files first.") },
        { 'x', UI_ICON_WARNING, N_("Download failed"), N_("The connection dropped, or the site ended it.") },
        { 'r', UI_ICON_CLOCK, N_("Nothing came yet"), N_("The site takes long. Try again, or go back to change something.") },
        { 'e', UI_ICON_WARNING, N_("The page stopped"), N_("It may need more memory than is free.") },
        { 0, UI_ICON_WARNING, N_("Browser didn't start"), N_("Try again in a moment.") }
    };
    int i = 0;
    while (all[i].code && all[i].code != problem) ++i;
    char said[sizeof lacks], *more;
    COPY(said, lacks);
    if (problem == 'r' && *said) {
        if ((more = strchr(said, '\n'))) *more++ = 0;
        ui_empty(UI_ICON_INFO, said, more);
    } else ui_empty(all[i].icon, all[i].title, T(all[i].detail));
    ui_keys("Back", final() ? NULL : problem == 't' ? "Wait" : "Try again", problem == 't' ? "Retry" : NULL);
}

static bool problem_key(enum handset_key key, int64_t now, bool *leave)
{
    if (key == HS_BACK || key == HS_LEFT_SOFT) {
        over = fetch.at ? FETCH : NOTHING;
        if (problem == 'r' && trip.action) front_show();
        if ((final() || problem == 'r') && painted) return true;
        if (!can_back || !painted) {
            on_page = painted = false;
            *leave = direct() || visit;
        } else page_back(now);
        return true;
    }
    if (problem == 't' && key == HS_OK) { over = NOTHING; return true; }
    if (problem == 'r' && key == HS_OK) {
        over = NOTHING;
        loading = send_text('d', "reload");
        return true;
    }
    if (final() || (key != HS_OK && !(problem == 't' && key == HS_RIGHT_SOFT))) return false;
    char address[WEB_URL_MAX];
    int action = opened;
    snprintf(address, sizeof address, "%s", url);
    page_open(address);
    opened = action;
    return true;
}

// Typing into the page. The line lives here, so a letter shows at once even
// when the page is busy. The page gets the same edits as keystrokes.
static void mirror(const char *before, int caret)
{
    static char out[3*FIELD_MAX + 1];
    int n = 1, a = (int)strlen(before), b = (int)strlen(text), head = 0, tail = 0;
    while (before[head] && before[head] == text[head]) ++head;
    while (tail < a - head && tail < b - head && before[a-tail-1] == text[b-tail-1]) ++tail;
    // Never split a letter of several bytes.
    while (head && ((unsigned char)before[head] & 0xc0) == 0x80) --head;
    while (head && ((unsigned char)text[head] & 0xc0) == 0x80) --head;
    while (tail && (((unsigned char)before[a-tail] & 0xc0) == 0x80 || ((unsigned char)text[b-tail] & 0xc0) == 0x80)) --tail;
    int end = a - tail, target = head + (b - tail - head);
    if (a == b && head == a) end = target = head = caret;
#define STEPS(buffer, lo, hi, c) for (int i = (lo); i < (hi); ++i) \
        if (((unsigned char)(buffer)[i] & 0xc0) != 0x80) out[n++] = (c)
    STEPS(before, caret, end, '\x1d');
    STEPS(before, end, caret, '\x1c');
    STEPS(before, head, end, '\b');
    memcpy(out + n, text + head, (size_t)(target - head));
    n += target - head;
    STEPS(text, target, editor.cursor, '\x1d');
    STEPS(text, editor.cursor, target, '\x1c');
#undef STEPS
    out[0] = 't';
    if (n > 1) web_link_send(out, (size_t)n);
}

static void field_mode(void)
{
    if (field.kind != 'T') editor.mode = UI_LOWER;
    editor.digits = field.kind == 'n';
    editor.secret = field.secret;
    // Not where a name or an address goes.
    editor.predict = field.kind == 'T' && setting(SET_predict) && !strcmp(lang_code(), "en");
}

// A letter or a word that the page doesn't have yet.
static bool in_hand(void) { return editor.pending || *editor.keys; }

static void field_take(void)
{
    struct ui_editor hand = editor;
    bool kept = field.typing && *text;
    field.later = false;
    if (field.secret) return;
    if (!strcmp(text, reported) && editor.cursor == reported_at) return;
    strcpy(text, reported);
    ui_editor_open(&editor, text, sizeof text);
    editor.cursor = reported_at;
    field_mode();
    if (kept && *text) editor.mode = hand.mode;
    // What the page doesn't know of yet goes on, behind what it says now.
    editor.pending = hand.pending;
    editor.choice = hand.choice;
    editor.due = hand.due;
    editor.offer = hand.offer;
    editor.capitals = hand.capitals;
    memcpy(editor.keys, hand.keys, sizeof editor.keys);
}

// Without a time for it nothing is filled in, as the owner is writing already.
static void field_open(int64_t fill)
{
    *text = 0;
    ui_editor_open(&editor, text, sizeof text);
    field_mode();
    field.typing = true;
    field_take();
    if (!fill || !tool || field.kind != 'm' || *text || field.more) return;
    struct mail_account mine[MAIL_ACCOUNTS];
    strcpy(text, email_last().at);
    if (!*text && mail_accounts(mine) > 0) strcpy(text, mine[0].address);
    if (!*text) return;
    editor.cursor = (int)strlen(text);
    mirror("", 0);
    field.typed_at = fill;
}

static void field_settle(int64_t now)
{
    // A chat empties its line without a word. Forget it here too. If the line
    // is still there, the next letter brings it back.
    if (field.enter_at && now - field.enter_at >= ENTER_MS) {
        field.enter_at = 0;
        *reported = reported_at = 0;
        field_take();
    }
    if (field.later && !in_hand() && !editor.spell && now - field.typed_at >= SETTLE_MS) field_take();
}

// What the host does with a key may move the focus, so nothing is known about
// a field until it speaks of one again. It keeps the number keys until then.
static void page_send(enum handset_key key)
{
    uint8_t code = (uint8_t)key;
    if (key >= HS_UP && key <= HS_OK) field.focused = false;
    scroll.until = key == HS_OK ? 0 : os_now() + SCROLL_MS;
    scroll.sideways = key == HS_LEFT || key == HS_RIGHT || key == HS_DIGIT_4 || key == HS_DIGIT_6;
    web_link_send(&code, 1);
}

static bool field_key(enum handset_key key, int64_t now)
{
    static char before[FIELD_MAX];
    strcpy(before, text);
    int caret = editor.cursor;
    // With a word in hand these choose another one.
    if (editor.symbol < 0 && (key == HS_UP || key == HS_DOWN) && !*editor.keys) {
        if (ui_editor_tick(&editor, INT64_MAX)) mirror(before, caret);
        email_keep();
        field.typing = false;
        page_send(key);
        return true;
    }
    if (editor.symbol < 0 && key == HS_BACK && !in_hand() && !editor.cursor && (field.more || field.secret)) {
        web_link_send("t\b", 2);
        field.typed_at = now - SETTLE_MS;
        return false;
    }
    enum ui_edit edit = ui_editor_key(&editor, key, now);
    if (edit == UI_EDIT_IGNORED) return false;
    if (edit == UI_EDIT_CANCEL) ui_editor_tick(&editor, INT64_MAX);
    mirror(before, caret);
    field.typed_at = now;
    if (edit == UI_EDIT_CANCEL || edit == UI_EDIT_DONE) email_keep();
    if (edit == UI_EDIT_CANCEL) field.typing = false;
    if (edit == UI_EDIT_DONE) {
        web_link_send("t\n", 2);
        field.typed_at = now - SETTLE_MS;
        field.enter_at = now;
    }
    return true;
}

static int bar_top(void)
{
    if (editor.symbol >= 0) return UI_BOTTOM - GRID_H - BAR_H;
    return field.bottom > TYPING_H ? UI_TOP : UI_BOTTOM - BAR_H;
}

// The keys that are the pointer's while it's there.
static bool pointer_key(enum handset_key key, int64_t now)
{
    int dx = (key == HS_RIGHT) - (key == HS_LEFT), dy = (key == HS_DOWN) - (key == HS_UP);
    if (dx || dy) {
        bool going = key == pointer.last && now - pointer.at < POINT_HELD_MS;
        pointer.step = !going ? POINT_FIRST : pointer.step < POINT_MOST ? pointer.step + POINT_MORE : POINT_MOST;
        int x = pointer.x + dx * pointer.step, y = pointer.y + dy * pointer.step, low = UI_BOTTOM - UI_TOP - 1;
        // At the edge the page goes on.
        if ((y < 0 || y > low) && !pointer.held) page_send(y < 0 ? HS_DIGIT_2 : HS_DIGIT_8);
        pointer.x = x < 0 ? 0 : x >= UI_W ? UI_W - 1 : x;
        pointer.y = y < 0 ? 0 : y > low ? low : y;
        pointer_send('m');
    } else if (key == HS_OK) {
        if (!pointer.held) pointer_send('p');
        pointer_send('r');
        pointer.held = false;
        field.tapped_at = now;
    } else if (key == HS_LEFT_SOFT) {
        pointer.held = !pointer.held;
        pointer_send(pointer.held ? 'p' : 'r');
    } else if (key == HS_RIGHT_SOFT || key == HS_BACK) pointer_hide();
    else return false;
    pointer.last = key;
    pointer.at = now;
    return true;
}

static bool page_key(enum handset_key key, int64_t now, bool *leave)
{
    if (pointer.on && painted && !field.typing && !grip.stuck && pointer_key(key, now)) return true;
    if (key == HS_BACK || (key == HS_LEFT_SOFT && (full || !painted || field.typing || grip.stuck || (bar() && !map)))) {
        if (field.typing) return field_key(key, now);
        *leave = page_back(now);
        return true;
    }
    if (direct() && key == HS_OK && (!painted || (map && !full))) {
        // The start screen of a map is there before the map is.
        front_show();
        return true;
    }
    if (!painted) return false;
    here.touched = true;
    hint.until = 0;
    if (field.typing) return field_key(key, now);
    if (map && !full && (key == HS_LEFT_SOFT || key == HS_RIGHT_SOFT)) {
        page_send(key == HS_RIGHT_SOFT ? HS_HASH : HS_STAR);
        return false;
    }
    if (key == HS_RIGHT_SOFT) {
        over = MENU;
        menu.selected = menu.first = 0;
        return true;
    }
    if (key == HS_LEFT_SOFT && film) {
        send_text('d', "film");
        return true;
    }
    if (field.focused && key == HS_OK) {
        field_open(now);
        return true;
    }
    bool number = (key >= HS_DIGIT_0 && key <= HS_DIGIT_9) || (key >= HS_HOLD_0 && key <= HS_HOLD_9);
    if (field.focused && number) {
        // A letter key on a field starts writing at once.
        field_open(0);
        return field_key(key, now) || true;
    }
    // The left softkey goes to the button at the foot of the page, as Request ride. Without one it comes back as Back.
    if ((key >= HS_UP && key <= HS_OK) || key == HS_LEFT_SOFT || number || key == HS_STAR || key == HS_HASH) page_send(key);
    field.tapped_at = key == HS_OK ? now : 0;
    return false;
}

// uber.com for auth.uber.com. Only compared with names from the registry.
static const char *domain(const char *site)
{
    const char *last = strrchr(site, '.');
    while (last && last > site && last[-1] != '.') --last;
    return last ? last : site;
}

// The name of the tool on its own pages, and the title of any other. A page
// picks that itself, so a password field shows who really gets the password.
// That is `site`. It's also there without a title, as in a window over a page.
const char *web_app_heading(char site[static 40])
{
    bool own = !*address_site(url, site, 40);
    for (int i = 0; tool && i < tool->action_count && !own; ++i) {
        char other[40];
        own = tool->actions[i].url && !strcmp(domain(site), domain(address_site(tool->actions[i].url, other, sizeof other)));
    }
    return own ? name() : *title && !(field.focused && field.secret) ? title : site;
}

// A line of the phone's own over the foot of the page, and how much of it that takes.
static int note_h(void) { return !on_page || field.typing || full ? 0 : check.on ? CHECK_H : grip.stuck || hint.until ? LINE_H : 0; }

static void note_draw(int64_t now)
{
    int y = UI_H - note_h();
    ui_fill(0, y, UI_W, UI_H - y, UI_BG);
    ui_fill(0, y, UI_W, 1, UI_LINE);
    if (!check.on) {
        ui_text(UI_PAD, y + 7, UI_W - 2*UI_PAD, UI_CENTRE, UI_SMALL, UI_INK,
                grip.stuck ? T("Page busy. Back ends it.") : T("Top left: full screen"));
        return;
    }
    char clock[16];
    int s = (int)((now - check.since) / 1000);
    snprintf(clock, sizeof clock, "%d:%02d", s / 60, s % 60);
    ui_text(UI_PAD, y + 7, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_INK, T("The site checks the browser"));
    ui_text(UI_PAD, y + 26, UI_W - 2*UI_PAD - 44, UI_LEFT, UI_SMALL, UI_MUTED, T("Can take 3 minutes"));
    ui_text(UI_W - UI_PAD - 44, y + 26, 44, UI_RIGHT, UI_SMALL, UI_MUTED, clock);
}

static void page_draw(int64_t now)
{
    char site[40], line[80];
    const char *heading = web_app_heading(site);
    (heading == site ? ui_title_site : ui_title)(heading);
    if (!painted) {
        snprintf(line, sizeof line, T("Opening %s"), name());
        ui_empty(tool ? tool->icon : UI_ICON_BROWSER, line, site);
        ui_bar(UI_PAD*3, UI_BOTTOM - 36, UI_W - 6*UI_PAD, 12, progress, 100);
        ui_keys("Back", direct() ? "Places" : NULL, NULL);
        if (check.on) note_draw(now);
        return;
    }
    ui_image(0, full ? 0 : UI_TOP, UI_W, page_rows, page);
    if (full) return;
    if (loading) ui_fill(0, UI_TOP - 2, UI_W * progress / 100, 2, UI_ACCENT);
    drawn_progress = progress;
    if (pointer.on && !field.typing) {
        static uint16_t under[POINT_W * POINT_H];
        int w = UI_W - pointer.x, h = UI_BOTTOM - UI_TOP - pointer.y;
        if (w > POINT_W) w = POINT_W;
        if (h > POINT_H) h = POINT_H;
        for (int i = 0; i < h; ++i) memcpy(under + i * w, page + (pointer.y + i) * UI_W + pointer.x, (size_t)w * sizeof *page);
        pointer_paint(under, w, pointer.x, pointer.y, pointer.x + w, pointer.y + h);
        ui_image(pointer.x, UI_TOP + pointer.y, w, h, under);
        if (!note_h()) {
            ui_fill(0, UI_BOTTOM, UI_W, UI_H - UI_BOTTOM, UI_BG);
            ui_keys(pointer.held ? "Let go" : "Hold", "Press", "Done");
            return;
        }
    }
    if (note_h()) {
        note_draw(now);
        return;
    }
    // The page gets the row of the softkeys. Menu, Keys names them. A map uses them
    // for its zoom, and shows that.
    if (!field.typing) {
        if (bar() && map) ui_keys("-", "Places", "+");
        else if (bar()) ui_keys("Back", "Open", "Menu");
        return;
    }
    int y = bar_top();
    ui_fill(0, y, UI_W, BAR_H, UI_BG);
    ui_fill(0, UI_BOTTOM, UI_W, UI_H - UI_BOTTOM, UI_BG);
    ui_fill(0, y > UI_TOP ? y : y + BAR_H - 1, UI_W, 1, UI_LINE);
    ui_editor_draw(&editor, y + 4, 32);
    ui_editor_hint(&editor, y + 40);
    ui_keys("Done", "Enter", "Delete");
}

static void keys_draw(void)
{
    static const char *const help[][2] = {
        { N_("Arrows"), N_("Move to links") }, { N_("Centre"), N_("Open or write") }, { "2  8", N_("Scroll, move a map") },
        { "4  6", N_("The same sideways") }, { "5", N_("My location") }, { N_("Hold 2  8"), N_("Top, end") },
        { "*  #", N_("Smaller, larger") }, { N_("Top left"), N_("Main button") }, { N_("Back"), N_("Previous page") }
    };
    ui_title(T("Keys"));
    for (int i = 0, y = UI_TOP + 10; i < COUNT(help); ++i) {
        if (bar() && i == COUNT(help) - 2) continue;    // a bar names it
        ui_text(UI_PAD, y, 84, UI_LEFT, UI_BOLD, UI_ACCENT, T(help[i][0]));
        ui_text(UI_PAD + 88, y, UI_W - 2*UI_PAD - 88, UI_LEFT, UI_BODY, UI_INK,
                film && i == COUNT(help) - 2 ? T("Full screen") : T(help[i][1]));
        y += 27;
    }
    ui_keys("Back", NULL, NULL);
}

static void draw(int64_t now)
{
    char site[40];
    // The menu always has the real address.
    if (over == MENU && on_page && *address_site(url, site, sizeof site)) ui_title_site(site);
    else if (over != NOTHING || !on_page) ui_title(name());
    switch (over) {
    case ENTRY: entry_draw(); return;
    case MENU:
        menu_build();
        ui_list_draw(&menu, 1, menu_row, NULL);
        ui_keys("Back", "Select", NULL);
        return;
    case QUESTION: question_draw(); return;
    case PROBLEM: problem_draw(); return;
    case KEYS: keys_draw(); return;
    case FETCH: fetch_draw(); return;
    case CLEAR:
        ui_confirm(UI_ICON_DELETE, tool ? "Sign out and clear?" : "Clear browsing data?",
                   tool ? T("You'll have to sign in again. Nothing is deleted from your account.") :
                   T("Sites forget you on this phone. Your bookmarks stay."));
        ui_keys("Back", "Clear", NULL);
        return;
    default: break;
    }
    if (on_page) page_draw(now);
    else if (trip.action) trip_draw();
    else front_draw();
}

static enum app_action key(enum handset_key k, int64_t now)
{
    bool back = k == HS_BACK || k == HS_LEFT_SOFT, changed = false, leave = false;
    switch (over) {
    case ENTRY: {
        enum ui_edit edit = ui_editor_key(&editor, k, now);
        if (edit == UI_EDIT_CANCEL) over = NOTHING;
        else if (edit == UI_EDIT_DONE) entry_done();
        changed = edit != UI_EDIT_IGNORED;
        break;
    }
    case MENU: changed = menu_key(k, &leave); break;
    case QUESTION: changed = question_key(k, &leave); break;
    case PROBLEM: changed = problem_key(k, now, &leave); break;
    case FETCH: changed = fetch_key(k, &leave); break;
    case KEYS: case CLEAR:
        if (!back && (k != HS_OK || over == KEYS)) break;
        changed = true;
        if (back) over = NOTHING;
        else {
            send_text('d', "clear");
            page_drop();
            tool_forget();
            over = NOTHING;
            selected = front_start();
            if (direct()) action_open(tool->actions, HS_NONE);
        }
        break;
    default:
        if (on_page) changed = page_key(k, now, &leave);
        else if (trip.action && (back || k == HS_LEFT)) {
            trip.action = NULL;
            if (from.set) page_return();
            else front_show();
            glance = false;
            changed = true;
        } else if (trip.action) changed = trip_key(k);
        else if (back || k == HS_LEFT) {
            if (!glance || !*url) return APP_BACK;
            glance = false;
            changed = on_page = true;
        } else changed = front_key(k, now);
    }
    return leave ? APP_BACK : changed ? APP_DRAW : APP_IGNORED;
}

// Tells the page where the phone is, for as long as it may know.
static int64_t place_tick(int64_t now)
{
    char site[40];
    struct position p;
    if (!on_page || !ready || over == PROBLEM) return APP_IDLE;
    if (tool ? !tool->location : !*here.site || strcmp(here.site, address_site(url, site, sizeof site))) return APP_IDLE;
    if (now < here.next) return here.next;
    here.next = now + PLACE_MS;
    // An old place is only good for where a map starts.
    if (!place_get(&p) || p.age > PLACE_NEW) return here.next;
    here.next = now + 5 * PLACE_MS;
    if (here.told && apart(&p, here.last.latitude, here.last.longitude) < 10) return here.next;
    char line[80];
    snprintf(line, sizeof line, "%.6f %.6f %.0f", p.latitude, p.longitude, (double)p.metres);
    here.told = send_text('g', line);
    here.last = p;
    // The map opened before the phone knew, or far from here. Start again,
    // unless somebody is using it already.
    if (opened >= 0 && tool && opened < tool->action_count && tool->actions[opened].here && !here.touched && (!here.used || apart(&p, here.at.latitude, here.at.longitude) > NEAR_M)) {
        int action = opened;
        page_open(action_url(&tool->actions[opened], "", NULL, NULL));
        opened = action;
        return now;
    }
    return here.next;
}

// Files opens what came, over the page.
static bool fetch_next(void)
{
    const char *path;
    enum media_state how = fetch.at == FETCH_COPIES ? media_adopted(&path) : MEDIA_WAITING;
    if (how == MEDIA_WAITING) return false;
    if (how != MEDIA_SHOWN) return fetch_failed(how == MEDIA_LARGE ? 'f' : 'x');
    fetch.at = FETCH_NONE;
    if (over == FETCH) over = NOTHING;
    bool leave = false;
    page_or_front(&leave);
    if (leave) action_open(tool->actions, HS_NONE);
    app_show("files", path);
    return true;
}

static int64_t next(int64_t now)
{
    if (fetch_next()) return now;
    int64_t wake = place_tick(now), asks = street_tick(now), early = ahead_tick(now);
    if (asks < wake) wake = asks;
    if (early < wake) wake = early;
    if (check.on && note_h() && now + 1000 < wake) wake = now + 1000;
    // Draws what the phone finds out about where it is.
    if (trip.action && !on_page && !trip.chosen && (!*trip.from.address || !*street.text) && now + PLACE_MS < wake) wake = now + PLACE_MS;
    if (hint.until && now >= hint.until) {
        hint.until = 0;
        return now;
    }
    if (hint.until && hint.until < wake) wake = hint.until;
    if (!editing()) return wake;
    static char before[FIELD_MAX];
    strcpy(before, text);
    int caret = editor.cursor;
    // The shell draws at the time given here, and asks again afterwards.
    if (ui_editor_tick(&editor, now)) {
        if (over != ENTRY) mirror(before, caret);
        return now;
    }
    if (over != ENTRY) field_settle(now);
    int64_t due = ui_editor_due(&editor);
    if (!due && over != ENTRY && field.later) due = field.typed_at + SETTLE_MS;
    if (due && due < wake) wake = due;
    if (over != ENTRY && field.enter_at && field.enter_at + ENTER_MS < wake) wake = field.enter_at + ENTER_MS;
    return wake;
}

static bool typing(void)
{
    if (editing()) return ui_editor_holds(&editor);
    return on_page && painted && over == NOTHING;
}

static void closed(void)
{
    // The host may stay for a moment with its page. The view starts over.
    field_close();
    fetch_drop();
    if (over == QUESTION) answer(-1);
    if (street.asked) find_ask(0, false, 0, 0, "", "");
    street.asked = false;
    over = NOTHING;
    from.set = visit = false;
    *here.site = 0;
    if (!riding(ride.tool)) return;
    ride_return();
    on_page = false;
}

// From a notice: the journey that goes on
static void show(const char *arg)
{
    if (!strcmp(arg, TRACK_ARG)) app_go(&journey_app);
}

const struct app web_app = { .name = "Web", .key = key, .draw = draw, .next = next, .typing = typing, .close = closed, .show = show };

// The host's side.
struct web_want web_app_want(void)
{
    // A page that took the browser down may do so again, so the owner decides.
    bool open = over != PROBLEM || ready;
    return (struct web_want){ .open = open, .shown = on_page && over != PROBLEM, .stays = riding(tool) || fetch.at == FETCH_COMES, .tool = tool };
}

uint16_t *web_app_room(void) { return coming; }
const uint16_t *web_app_page(void) { return page; }
bool web_app_awake(void) { return on_page && (playing || (full && painted) || (loading && !painted)); }

bool web_app_opening(void) { return on_page && !painted && over != PROBLEM; }

bool web_app_ended(void)
{
    bool ended = grip.ended;
    grip.ended = false;
    return ended;
}

bool web_app_picture(int height, int64_t now)
{
    bool first = !painted;
    uint16_t *last = page;
    page = coming;
    coming = last;
    if (!on_page || !asked) return false;
    grip.back_at = 0;
    if (first || over != NOTHING || height != page_rows || now > scroll.until) glide.on = false;
    else {
        if (now - scroll.heard > HEARD_MS) scroll.way = (struct glide_way){0};
        glide_go(&glide, last, page, height, scroll.sideways, &scroll.way, now);
    }
    page_rows = height;
    painted = true;
    return first || (over != NOTHING && over != FETCH);
}

// Where a page that moves is now. True if that is to be drawn.
bool web_app_glide(bool shown, int64_t now)
{
    if (!shown || !on_page || over != NOTHING) glide.on = false;
    return glide_step(&glide, now);
}

int64_t web_app_glide_due(void) { return glide.on ? glide.due : INT64_MAX; }

// True if the page goes down to the end of the screen, where others have their keys.
bool web_app_tall(void) { return on_page && painted && over == NOTHING && !field.typing && !pointer.on && (full || !bar()); }

bool web_app_blit(uint16_t *frame)
{
    if (!on_page || !painted || over != NOTHING || page_rows != page_height()) return false;
    int top = 0, bottom = page_height();
    if (full) {
        for (int y = 0; y < bottom; ++y) glide_row(&glide, page, y, frame + y*UI_W);
        return true;
    }
    if (note_h() && bottom > UI_H - note_h() - UI_TOP) bottom = UI_H - note_h() - UI_TOP;
    if (field.typing) {
        int bar = bar_top() - UI_TOP;
        bottom = bar ? bar : UI_BOTTOM - UI_TOP;
        if (!bar) top = BAR_H;
    } else if (pointer.on) bottom = UI_BOTTOM - UI_TOP;
    for (int y = top; y < bottom; ++y) glide_row(&glide, page, y, frame + (UI_TOP + y)*UI_W);
    if (pointer.on && !field.typing) pointer_paint(frame + UI_TOP*UI_W, UI_W, 0, 0, UI_W, bottom);
    return true;
}

static bool message_field(char *body)
{
    char letter = 0;
    int top, bottom, caret, more, used = 0;
    if (!*body) {
        // A code field passes the focus on after each digit. Remember that.
        field.focused = field.typing = false;
        return true;
    }
    if (sscanf(body, "%c %d %d %d %d%n", &letter, &top, &bottom, &caret, &more, &used) != 5 || body[used] != '\n') return false;
    const char *line = body + used + 1;
    size_t size = strlen(line);
    if (size >= sizeof reported || caret < 0 || (size_t)caret > size || ((unsigned char)line[caret] & 0xc0) == 0x80) return false;
    bool moved = (bottom > TYPING_H) != (field.bottom > TYPING_H), first = !field.focused;
    field.bottom = bottom;
    field.kind = letter;
    field.secret = letter == 's';
    field.more = more;
    field.focused = field.later = true;
    strcpy(reported, line);
    field.enter_at = 0;
    reported_at = caret;
    return first || (moved && field.typing);
}

// The ride goes on, or it is over. True if the screen changed.
static bool ride_news(const char *said)
{
    // Once the notice is hidden the page goes. It may still have said something before.
    if (!tool || !web_intent(os_phone()).open) return false;
    struct live_notice n = {0};
    COPY(n.tool, tool->id);
    enum ride state = ride_read(said, &n);
    bool was = riding(tool);
    if (state == RIDE_ON) {
        ride.tool = tool;
        // A page that opened early has not said where it is.
        snprintf(ride.url, sizeof ride.url, "%s", *url ? url : *ahead.url ? ahead.url : tool->url);
        // The owner has just booked it, or looks at it again. After that each stage is news.
        bool changed = live_show(&n, was && strcmp(live_now(tool->id)->title, n.title));
        if (!was && !on_page) selected = front_start();
        return changed;
    }
    if (state == RIDE_UNCLEAR || !was) return false;
    live_end(tool->id);
    if (!on_page) selected = front_start();
    if (state != RIDE_CANCELLED) return true;
    struct notice off = { .key = "ride", .when = wall_clock(os_now()) };
    COPY(off.title, name());
    COPY(off.text, T("Ride cancelled"));
    COPY(off.tool, tool->id);
    notice_post(&off);
    notices_sound();
    return true;
}

// "BYTES TYPE\nNAME\nADDRESS" becomes what the owner reads. False if the phone can't
// open such a file, and then it says that.
static bool fetch_ask(void)
{
    char site[40], size[24], *type = strchr(question, ' '), *called = type ? strchr(type, '\n') : NULL, *from_url = called ? strchr(called + 1, '\n') : NULL;
    long long bytes = atoll(question);
    loading = false;
    if (!from_url || bytes < 0) return false;
    *type++ = *called++ = *from_url++ = 0;
    media_name(fetch.name, sizeof fetch.name, called, type);
    fetch.got = 0;
    fetch.all = bytes / 1000 < INT_MAX ? (int)(bytes / 1000) : INT_MAX;
    if (media_kind(fetch.name, NULL) == MEDIA_NONE && fetch.name[media_stem(fetch.name)]) {
        problem = 'k';
        over = PROBLEM;
        return false;
    }
    address_site(from_url, site, sizeof site);
    media_size(size, sizeof size, bytes);
    snprintf(question, sizeof question, "%s\n%s%s%s", fetch.name, bytes ? size : "", bytes ? ", " : "", site);
    return true;
}

bool web_app_message(const char *packet, size_t size, int64_t now)
{
    static char copy[WEB_TEXT_MAX + 1];
    if (!size || size > WEB_TEXT_MAX || memchr(packet, 0, size)) return false;
    memcpy(copy, packet, size);
    copy[size] = 0;
    char *body = copy + 1, *line = strchr(body, '\n');
    if (*copy == 'r') {
        ready = true;
        asked = here.told = false;
        here.next = 0;
        page_ask();
        return false;
    }
    grip.back_at = 0;
    if (!on_page && *copy == 'x') painted = loading = glance = false;   // nothing to go back to
    if (*copy == 'i') {
        // The start screen has a row less now, or one more.
        if (!account_set(*body == '1') || on_page) return false;
        selected = front_start();
        return over == NOTHING;
    }
    if (*copy == 'l') return ride_news(body);
    if (!on_page && !strchr("umqvcn", *copy)) return false;
    switch (*copy) {
    case 's': {
        struct glide_way way;
        if (sscanf(body, "%d %d %d %d", &way.x, &way.y, &way.top, &way.bottom) != 4 || abs(way.x) > WEB_WIDTH ||
            abs(way.y) > WEB_HEIGHT || way.top < 0 || way.top > WEB_HEIGHT || way.bottom < 0 || way.bottom > WEB_HEIGHT) return false;
        way.x += scroll.way.x;
        way.y += scroll.way.y;
        scroll.way = way;
        scroll.heard = now;
        return false;
    }
    case 'p':
        progress = atoi(body);
        if (progress < 0 || progress > 100) progress = 100;
        if (loading == (progress < 100) && progress - drawn_progress < 8 && progress >= drawn_progress) return false;
        if (!loading && progress < 100) pointer_hide();     // another page
        loading = progress < 100;
        return over == NOTHING;
    case 'u': {
        if (!asked || size < 4 || !line || strncmp(line + 1, "https://", 8)) return false;
        char *name_line = strchr(line + 1, '\n');
        if (!name_line || name_line - line - 1 >= (int)sizeof url) return false;
        *name_line = 0;
        can_back = body[0] == '1';
        can_forward = body[1] == '1';
        char site[40], before[TITLE_MAX];
        snprintf(before, sizeof before, "%s", web_app_heading(site));
        if (strcmp(url, line + 1)) field.tapped_at = 0;
        strcpy(url, line + 1);
        copy_line(title, sizeof title, name_line + 1);
        return on_page && over == NOTHING && strcmp(before, web_app_heading(site));
    }
    case 'e': {
        bool was = field.typing, before = field.focused;
        bool draw_again = message_field(body);
        if (was && !field.focused) field.left_at = now;
        // After OK the owner wants to write. A page that moves the focus on, or takes
        // it back for a moment, doesn't end that.
        if (!was && !before && field.focused && ((field.left_at && now - field.left_at < 400) ||
                                                 (field.tapped_at && now - field.tapped_at < TAPPED_MS))) field_open(now);
        if (field.typing) field_settle(now);
        return over == NOTHING && (draw_again || field.typing);
    }
    case 'k': {
        int key, age;
        if (sscanf(body, "%d %d", &key, &age) != 2 || age < 0 || over != NOTHING) return false;
        if (key == HS_STAR || key == HS_HASH) { zoom_step(key == HS_HASH ? 1 : -1); return false; }
        if (key == HS_LEFT_SOFT && !direct()) { page_back(now); return true; }
        if (!field.focused) return false;
        if (!(key >= HS_DIGIT_0 && key <= HS_DIGIT_9) && !(key >= HS_HOLD_0 && key <= HS_HOLD_9)) return false;
        // The time it was pressed tells a second letter from a second try.
        return page_key(key, now - age, &(bool){false});
    }
    case 'q':
        if (!*body) {
            if (over == QUESTION) over = fetch.at ? FETCH : NOTHING;
            return true;
        }
        if (!on_page || over == QUESTION) { send_number('a', -1); return false; }
        kind = *body;
        memmove(question, body + 1, size - 1);
        if (kind == 'o') {
            char *row = strchr(question, '\n');
            choices = (struct ui_list){ .selected = atoi(question) };
            while (row && choices.count < ROWS) {
                *row++ = 0;
                if (!*row) break;
                rows[choices.count++] = row;
                row = strchr(row, '\n');
            }
            if (!choices.count) { send_number('a', -1); return false; }
            if (choices.selected < 0 || choices.selected >= choices.count) choices.selected = 0;
        }
        if (kind == 'd' && !fetch_ask()) { send_number('a', -1); return true; }
        full = full && kind == 'o';
        over = QUESTION;
        return true;
    case 'g': {
        int got = 0, all = 0;
        if (*body == '-') return fetch_failed(body[1] == '1' ? 'f' : 'x');
        if (fetch.at != FETCH_COMES || sscanf(body, "%d %d", &got, &all) != 2 || got < 0 || all < 0) return false;
        fetch.got = got;
        fetch.all = all > got ? all : all ? got : 0;
        return over == FETCH;
    }
    case 'x':
        problem = *body;
        loading = false;
        if (line && !strncmp(line + 1, "https://", 8) && strlen(line + 1) < sizeof url) strcpy(url, line + 1);
        if (strchr("em", problem)) painted = false;
        over = PROBLEM;
        field_close();
        return true;
    case 'f':
        if (*body != '0') pointer_hide();       // the arrows belong to the film or the code now
        if (*body != '0' && !full) size_page(*body == '2' ? TURNED : WHOLE);
        else if (*body == '0' && full) size_page(PART);
        return true;
    case 'd': {
        int x, y;
        if (over != NOTHING || full || sscanf(body, "%d %d", &x, &y) != 2) return false;
        pointer_show(x, y);
        return pointer.on;
    }
    case 'm': playing = *body == '1'; return false;
    case 'v': {
        // Rows come and go in an open menu. The chosen one stays chosen.
        enum command chosen = commands[menu.selected];
        film = atoi(body);
        if (film && !hint.told && !full && !bar() && painted && over == NOTHING) {
            hint.told = true;
            hint.until = now + HINT_MS;
            return true;
        }
        if (!film) hint.until = 0;
        if (over != MENU) return false;
        menu_build();
        int i = menu.count;
        while (--i > 0 && commands[i] != chosen) {}
        menu.selected = i;
        return true;
    }
    case 'n':
        copy_line(lacks, sizeof lacks, "");
        if (*body == '1') {
            snprintf(lacks, sizeof lacks, "%.*s", (int)sizeof lacks - 1, body + 1);
            trip.there = false;
            if (!on_page || over != NOTHING) return false;
            problem = 'r';
            over = PROBLEM;
            field_close();
            return true;
        }
        if (over != PROBLEM || problem != 'r') return false;
        over = NOTHING;
        return true;
    case 'j': blocking = *body == '1'; return over == MENU;
    case 'b': map = *body == '1'; return over == NOTHING && bar() && !full;
    case 'h': grip.stuck = *body == '1'; return over == NOTHING;
    case 'w':
        if (visit && visitor) visitor(body);
        return false;
    case 'c':
        if (check.on == (*body == '1')) return false;
        check.on = !check.on;
        check.since = now;
        return over == NOTHING;
    default: return false;
    }
}

bool web_app_file(int file)
{
    if (fetch.at != FETCH_COMES) return false;
    fetch.at = FETCH_COPIES;
    if (fetch.all) fetch.got = fetch.all;
    media_adopt(file, fetch.name);
    return true;
}

bool web_app_lost(bool expected)
{
    if (fetch.at == FETCH_COMES) fetch.at = FETCH_NONE;
    bool was_ready = ready;
    pointer.on = pointer.held = false;
    ready = asked = playing = full = can_back = can_forward = painted = grip.stuck = check.on = false;
    blocking = -1;
    film = 0;
    grip.back_at = 0;
    memset(pictures, 0, sizeof pictures);
    glide.on = false;
    field_close();
    if (!on_page) return true;
    // Ask for the same page again when the host returns. One that ended while
    // its page was showing needs a reason first.
    loading = true;
    progress = 0;
    if (over == MENU || over == QUESTION || (over == FETCH && !fetch.at)) over = NOTHING;
    if (!expected) {
        problem = was_ready ? 'e' : 0;
        over = PROBLEM;
    }
    return true;
}
