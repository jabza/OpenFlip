#define _POSIX_C_SOURCE 200809L
#include "app.h"
#include "address.h"
#include "../hardware.h"
#include "../lang.h"
#include "../platform.h"
#include "../ui.h"
#include <math.h>
#include <stdlib.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum {
    BOOKMARKS = 24, ZOOMS = 16, ROWS = 400, TITLE_MAX = 96, FIELD_MAX = 1000,
    BAR_H = 60, GRID_H = 110,     // typing below a page, and the symbols under it
    TYPING_H = UI_BOTTOM - UI_TOP - BAR_H, // what is left of the page then
    ENTER_MS = 400,
    SETTLE_MS = 900,              // the page's own changes wait this long while typing
    PLACE_MS = 1000, PLACE_NEW = 60000, NEAR_M = 300
};
enum over { NOTHING, ENTRY, MENU, QUESTION, PROBLEM, NOTE, KEYS, CLEAR };
enum { ACTIONS = 8 };
enum command { M_FILM, M_SUBTITLES, M_SEARCH, M_ACTION, M_FRONT = M_ACTION + ACTIONS, M_BOOKMARK, M_RELOAD, M_FORWARD, M_ZOOM, M_ADS, M_FULL,
               M_KEYS, M_CLEAR, M_FORGET, M_CLOSE, M_COUNT };
struct bookmark { char url[512], title[64]; };
struct zoom { char id[24]; int percent; };

static uint16_t page[WEB_PIXELS];
static int page_rows;
static const struct web_tool *tool;     // NULL is Browser
static bool on_page, painted, loading, ready, asked, full, playing, can_back, can_forward;
static bool map;                        // the page is one, so the bar belongs to it
static int blocking = -1;               // ads on this page's site, -1 if the host can't
static int film;                        // on the page: see message v in link.h
static enum over over;
static int progress, drawn_progress, selected, opened;
static char url[WEB_URL_MAX], title[TITLE_MAX];
static struct { bool sent, moved; char open; uint16_t seen[30*32]; } escape;
// A page that hangs, by the host's word or because Back got no answer. Giving up
// ends the host with it.
enum { BACK_MS = 700, STUCK_H = 32 };
enum { TAPPED_MS = 4000 };              // from OK until the page shows a field for it
static struct { bool stuck, ended; int64_t back_at; } grip;
static struct { bool set; const struct web_tool *tool; char url[WEB_URL_MAX]; } from;

// Lists: the front screen, the menu and the rows of a question.
static struct ui_list front, menu, choices;
static enum command commands[M_COUNT];
static char question[WEB_TEXT_MAX + 1], kind;
static const char *rows[ROWS];
static char problem;

static struct bookmark bookmarks[BOOKMARKS];
static int bookmark_count = -1;

// Text entry on the front screen, or for a field in the page.
static struct ui_editor editor;
static char text[FIELD_MAX];
static const struct web_action *entry;
static char entry_to[FIELD_MAX];    // where to go, while the editor asks where from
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

static const struct web_action search_action = {
    .shape = WEB_FIELD, .icon = UI_ICON_SEARCH, .label = N_("Search or address")
};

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
    if (!ready || !on_page || asked) return;
    size_page(PART);
    send_number('z', zoom());
    asked = send_text('o', url);
}

static void page_open(const char *address)
{
    snprintf(url, sizeof url, "%s", address);
    *title = 0;
    on_page = loading = true;
    painted = asked = full = can_back = can_forward = false;
    film = 0;
    escape.sent = grip.stuck = false;
    escape.open = 0;
    grip.back_at = 0;
    map = bar();
    here.touched = false;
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

static void page_drop(void)
{
    grip.stuck = false;
    grip.back_at = 0;
    on_page = painted = loading = asked = full = playing = can_back = can_forward = false;
    film = 0;
    *url = 0;
    opened = -1;
    field_close();
}

enum item_kind { ITEM_ACTION, ITEM_RESUME, ITEM_BOOKMARK };
struct item { enum item_kind what; const struct web_action *action; int index; };
static struct item item_at(int i);
static void choose(struct item item);

static void switch_tool(const struct web_tool *next)
{
    if (next != tool) ready = false;
    tool = next;
    page_drop();
    over = NOTHING;
    selected = front.first = 0;
}

void web_app_choose(const struct web_tool *next)
{
    // The same tool may still have its page, if it was left a moment ago.
    if (next != tool) switch_tool(next);
    from.set = false;
    on_page = false;
    over = NOTHING;
    bookmarks_load();
    if (direct()) choose(item_at(0));
}

static void look_at_page(uint16_t out[static 30*32])
{
    for (int i = 0; i < 30*32; ++i) out[i] = page[(i / 30 * 8 + 4)*WEB_WIDTH + i % 30 * 8 + 4];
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
    if (grip.stuck || (grip.back_at && now - grip.back_at >= BACK_MS)) {
        page_end();
        return direct();
    }
    if (full) {
        send_text('d', "window");
        size_page(PART);
    } else if (can_back) {
        field_close();
        if (!grip.back_at) grip.back_at = now;
        send_text('d', "back");
    } else if (tool && tool->escape && painted && escape.open != '0' && (!escape.sent || escape.moved)) {
        // Close the chat that is open. If there is none or nothing closes, Back leaves.
        escape.sent = true;
        escape.moved = false;
        look_at_page(escape.seen);
        grip.back_at = now;
        send_text('d', "escape");
    } else if (from.set) {
        // A link opened Browser. Return to the tool that it came from.
        char address[WEB_URL_MAX];
        snprintf(address, sizeof address, "%s", from.url);
        from.set = false;
        switch_tool(from.tool);
        page_open(address);
    } else {
        on_page = false;
        return direct();
    }
    return false;
}

// The front screen: an optional field, tiles in pairs, then rows. Browser
// lists its bookmarks there, and both offer the page that is still open.
static int top_items(void)      // everything above the rows
{
    if (!tool) return 1;
    int n = 0;
    while (n < tool->action_count && tool->actions[n].shape != WEB_ROW) ++n;
    return n;
}

static bool resumes(void) { return painted && *url && !tool; }
static int item_count(void)
{
    return tool ? tool->action_count : 1 + resumes() + bookmark_count;
}

static struct item item_at(int i)
{
    if (tool) return (struct item){ ITEM_ACTION, &tool->actions[i], i };
    if (!i) return (struct item){ ITEM_ACTION, &search_action, 0 };
    if (resumes() && i == 1) return (struct item){ ITEM_RESUME, NULL, 0 };
    return (struct item){ ITEM_BOOKMARK, NULL, i - 1 - resumes() };
}

static void front_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static char site[40];
    struct item item = item_at(top_items() + i);
    if (item.what == ITEM_ACTION) {
        out->icon = item.action->icon;
        out->text = T(item.action->label);
    } else if (item.what == ITEM_RESUME) {
        out->icon = UI_ICON_WEB;
        out->text = *title ? title : address_site(url, site, sizeof site);
        out->tag = T("Open");
    } else {
        out->icon = UI_ICON_BOOKMARK;
        out->text = bookmarks[item.index].title;
    }
}

static void front_field(int y, const char *label, bool on)
{
    enum ui_tone ink = on ? UI_ON_SELECT : UI_MUTED;
    if (on) ui_select(UI_PAD - 4, y, UI_W - 2*UI_PAD + 8, 36);
    else ui_box(UI_PAD - 4, y, UI_W - 2*UI_PAD + 8, 36, UI_LINE);
    ui_icon(UI_PAD + 4, y + 6, UI_M, UI_ICON_SEARCH, ink);
    ui_text(UI_PAD + 36, y + (36 - ui_height(UI_BODY))/2, UI_W - 2*UI_PAD - 40, UI_LEFT, UI_BODY, ink, label);
}

static void front_tile(int x, int y, const struct web_action *a, bool on)
{
    enum { TILE_W = 108, TILE_H = 84 };
    if (on) ui_select(x, y, TILE_W, TILE_H);
    else ui_box(x, y, TILE_W, TILE_H, UI_LINE);
    ui_icon(x + (TILE_W - 36)/2, y + 12, UI_L, a->icon, on ? UI_ON_SELECT : UI_ACCENT);
    const char *label = T(a->label);
    ui_text(x + 4, y + 54, TILE_W - 8, UI_CENTRE, ui_width(UI_BOLD, label) > TILE_W - 8 ? UI_SMALL : UI_BOLD,
            on ? UI_ON_SELECT : UI_INK, label);
}

static void front_draw(void)
{
    int y = UI_TOP + 8, above = top_items(), tiles = 0;
    for (int i = 0; i < above; ++i) {
        const struct web_action *a = item_at(i).action;
        if (a->shape == WEB_FIELD) {
            front_field(y, T(a->label), i == selected);
            y += 44;
        } else {
            front_tile(tiles % 2 ? 124 : 8, y, a, i == selected);
            if (tiles++ % 2) y += 92;
        }
    }
    if (tiles % 2) y += 92;
    front.count = item_count() - above;
    front.selected = selected - above;
    if (selected < above) front.selected = -1;
    if (front.count > 0) ui_list_draw_in(&front, 1, y, UI_BOTTOM, front_row, NULL);
    else if (!tool) ui_para(UI_PAD, y + 20, UI_W - 2*UI_PAD, UI_CENTRE, UI_BODY, UI_MUTED,
                            T("Pages you bookmark appear here."));
    ui_keys("Back", "Open", "Options");
}

// The address of an action, around the place where the phone was last.
static const char *action_url(const struct web_action *a, const char *words)
{
    static char address[WEB_URL_MAX];
    here.used = a->here && place_get(&here.at) &&
                address_here(address, sizeof address, a->here, here.at.latitude, here.at.longitude, words);
    return here.used ? address : a->url;
}

static void entry_open(const struct web_action *a)
{
    entry = a;
    over = ENTRY;
    *text = *entry_to = 0;
    ui_editor_open(&editor, text, sizeof text);
    editor.mode = UI_LOWER;
    editor.digits = a->phone;
}

static void choose(struct item item)
{
    if (item.what == ITEM_RESUME) { on_page = true; over = NOTHING; return; }
    if (item.what == ITEM_BOOKMARK) { opened = -1; page_open(bookmarks[item.index].url); return; }
    const struct web_action *a = item.action;
    if (a->shape == WEB_FIELD || a->parameter) entry_open(a);
    else if (a->prompt && over != NOTE) { entry = a; over = NOTE; }
    else if (painted && opened >= 0 && !strcmp(tool->actions[opened].url, a->url)) {
        on_page = true;         // still there, as it was left
        over = NOTHING;
    }
    else {
        page_open(action_url(a, ""));
        opened = item.index;
    }
}

static bool front_key(enum handset_key key)
{
    int count = item_count(), above = top_items(), first_tile = 0;
    if (selected >= count) selected = count ? count - 1 : 0;
    while (first_tile < above && item_at(first_tile).action->shape == WEB_FIELD) ++first_tile;
    bool tile = selected >= first_tile && selected < above;
    int column = tile ? (selected - first_tile) % 2 : 0;
    switch (key) {
    case HS_LEFT: if (!tile || !column) return false; --selected; return true;
    case HS_RIGHT: if (!tile || column || selected + 1 >= above) return false; ++selected; return true;
    case HS_DOWN:
        if (tile) selected = selected + 2 - column < above ? selected + 2 : above;
        else ++selected;
        if (selected >= count) selected = 0;
        return true;
    case HS_UP:
        if (tile) selected = selected - 2 >= first_tile ? selected - 2 : first_tile - 1;
        else --selected;
        if (selected < 0) selected = count - 1;
        return true;
    case HS_OK: choose(item_at(selected)); return true;
    case HS_RIGHT_SOFT:
        over = MENU;
        menu.selected = menu.first = 0;
        return true;
    default: return false;
    }
}

static bool entry_done(void)
{
    char address[WEB_URL_MAX], number[20];
    bool valid;
    if (entry->from && !*entry_to && *text) {
        strcpy(entry_to, text);
        *text = 0;
        ui_editor_open(&editor, text, sizeof text);
        return true;
    }
    if (*entry_to) {
        char to[WEB_URL_MAX];
        valid = address_query(to, sizeof to, entry->url, entry->parameter, entry_to);
        if (valid && *text) valid = address_query(address, sizeof address, to, entry->from, text);
        else if (entry->here) {         // from where the phone is
            const char *way = action_url(entry, entry_to);
            strcpy(address, here.used ? way : to);
        } else strcpy(address, to);
    }
    else if (!entry->url) valid = address_typed(address, sizeof address, text);
    else if (entry->phone)
        valid = address_phone(number, text) && address_query(address, sizeof address, entry->url, entry->parameter, number);
    else {
        const char *to = *text ? action_url(entry, text) : entry->url;
        if (here.used) valid = snprintf(address, sizeof address, "%s", to) > 0;
        else valid = *text && address_query(address, sizeof address, entry->url, entry->parameter, text);
    }
    if (valid) {
        opened = -1;
        page_open(address);
    } else editor.error = entry->phone ? N_("Start with the country code") : N_("Use words or a web address");
    return true;
}

static void entry_draw(void)
{
    struct position p;
    bool found = place_get(&p) && p.age <= PLACE_NEW;
    const char *prompt = !*entry_to ? entry->prompt : found ? N_("Where from? Leave this empty to start where you are.")
                                                            : N_("Where from? Leave this empty to choose on the page.");
    ui_title(*entry_to ? T("From|place") : T(entry->label));
    ui_editor_draw(&editor, UI_TOP + 12, 40);
    ui_editor_hint(&editor, UI_TOP + 60);
    if (editor.symbol < 0 && prompt)
        ui_para(UI_PAD, UI_TOP + 116, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_MUTED, T(prompt));
    ui_keys("Back", entry->phone ? "Open" : entry->from && !*entry_to ? "Next" : "Go", "Delete");
}

// The menu belongs to the page, or to the front screen when that is showing.
static void menu_build(void)
{
    int n = 0;
    if (on_page) {
        if (film && !full) commands[n++] = M_FILM;
        if (film > 1) commands[n++] = M_SUBTITLES;
        if (!tool) commands[n++] = M_SEARCH;
        if (!direct()) commands[n++] = M_FRONT;
        else for (int i = 1; i < tool->action_count; ++i) commands[n++] = M_ACTION + i;
        if (!tool && painted) commands[n++] = M_BOOKMARK;
        commands[n++] = M_RELOAD;
        if (can_forward) commands[n++] = M_FORWARD;
        commands[n++] = M_ZOOM;
        if (blocking >= 0) commands[n++] = M_ADS;
        if (!film && !full) commands[n++] = M_FULL;
    } else {
        commands[n++] = M_ZOOM;
        if (item_count() > selected && item_at(selected).what == ITEM_BOOKMARK) commands[n++] = M_FORGET;
    }
    commands[n++] = M_KEYS;
    if (!on_page || direct()) commands[n++] = M_CLEAR;
    if (on_page) commands[n++] = M_CLOSE;
    menu.count = n;
}

static void menu_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static char percent[12];
    switch (commands[i]) {
    case M_SEARCH: out->icon = UI_ICON_SEARCH; out->text = T("Search or address"); break;
    case M_FRONT:
        out->icon = tool ? UI_ICON_GRID : UI_ICON_BOOKMARK;
        out->text = tool ? T("Front screen") : T("Bookmarks");
        break;
    case M_BOOKMARK:
        out->icon = UI_ICON_BOOKMARK;
        out->text = bookmark_find(url) >= 0 ? T("Remove bookmark") : T("Bookmark page");
        break;
    case M_RELOAD: out->icon = UI_ICON_RESTART; out->text = loading ? T("Stop loading") : T("Reload"); break;
    case M_FORWARD: out->icon = UI_ICON_SHORTCUT; out->text = T("Forward"); break;
    case M_ZOOM:
        snprintf(percent, sizeof percent, "- %d%% +", zoom());
        out->icon = UI_ICON_ZOOM; out->text = T("Page size"); out->tag = percent;
        break;
    case M_FILM: case M_FULL: out->icon = UI_ICON_BRIGHTNESS; out->text = T("Full screen"); break;
    case M_SUBTITLES: out->icon = UI_ICON_TEXT; out->text = T("Subtitles"); out->mark = film > 2 ? UI_ON : UI_OFF; break;
    case M_ADS: out->icon = UI_ICON_SHIELD; out->text = T("Block ads"); out->mark = blocking ? UI_ON : UI_OFF; break;
    case M_KEYS: out->icon = UI_ICON_KEYBOARD; out->text = T("Keys"); break;
    case M_CLEAR: out->icon = UI_ICON_DELETE; out->text = tool ? T("Sign out and clear") : T("Clear browsing data"); break;
    case M_FORGET: out->icon = UI_ICON_CLOSE; out->text = T("Remove bookmark"); break;
    case M_CLOSE: out->icon = UI_ICON_CLOSE; out->text = T("Close"); break;
    default:
        out->icon = tool->actions[commands[i] - M_ACTION].icon;
        out->text = T(tool->actions[commands[i] - M_ACTION].label);
    }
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
    case M_SEARCH: entry_open(&search_action); break;
    case M_FRONT: on_page = false; break;
    case M_BOOKMARK: bookmark_toggle(); break;
    case M_RELOAD: send_text('d', loading ? "stop" : "reload"); break;
    case M_FORWARD: send_text('d', "forward"); break;
    case M_ZOOM: over = MENU; return zoom_step(1);
    case M_FULL: size_page(WHOLE); break;
    case M_FILM: send_text('d', "film"); break;          // and message f follows
    case M_SUBTITLES: send_text('d', "subtitles"); break;
    case M_ADS: send_number('j', blocking = !blocking); break;     // and the page loads again
    case M_KEYS: over = KEYS; break;
    case M_CLEAR: over = CLEAR; break;
    case M_FORGET: bookmark_drop(item_at(selected).index); --selected; break;
    case M_CLOSE: page_end(); *leave = true; break;
    default: choose(item_at(c - M_ACTION));
    }
    return true;
}

// Questions from the page. Scripts there wait for the answer.
static void answer(int n)
{
    send_number('a', n);
    over = NOTHING;
}

static bool row_enabled(int i) { return rows[i][0] == ' '; }

static void choice_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = rows[i] + 1;
    out->dim = !row_enabled(i);
    out->mark = i == atoi(question) ? UI_CHOSEN : UI_NO_MARK;
}

static bool question_key(enum handset_key key)
{
    static const char *const letters[] = { "abc", "def", "ghi", "jkl", "mno", "pqrs", "tuv", "wxyz" };
    if (key == HS_BACK || key == HS_LEFT_SOFT) {
        answer(-1);
        return true;
    }
    if (kind != 'o') {
        if (key != HS_OK) return false;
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
        ui_confirm(UI_ICON_MAP, "Share your location?", line);
        ui_keys("No", "Share", NULL);
    } else {
        ui_title(site);
        int h = ui_para_height(UI_W - 2*UI_PAD, UI_BODY, question), room = UI_BOTTOM - UI_TOP - 16;
        ui_para(UI_PAD, UI_TOP + 8 + (h < room ? (room - h)/2 : 0), UI_W - 2*UI_PAD, UI_CENTRE, UI_BODY, UI_INK, question);
        ui_keys(kind == 'c' ? "Cancel" : NULL, "OK", NULL);
    }
}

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
        { 'e', UI_ICON_WARNING, N_("The page stopped"), N_("It may need more memory than is free.") },
        { 0, UI_ICON_WARNING, N_("Browser didn't start"), N_("Try again in a moment.") }
    };
    int i = 0;
    while (all[i].code && all[i].code != problem) ++i;
    ui_empty(all[i].icon, all[i].title, T(all[i].detail));
    ui_keys("Back", problem == 'k' ? NULL : problem == 't' ? "Wait" : "Try again", problem == 't' ? "Retry" : NULL);
}

static bool problem_key(enum handset_key key, int64_t now, bool *leave)
{
    if (key == HS_BACK || key == HS_LEFT_SOFT) {
        over = NOTHING;
        if (problem == 'k' && painted) return true;
        if (!can_back || !painted) {
            on_page = painted = false;
            *leave = direct();
        } else page_back(now);
        return true;
    }
    if (problem == 't' && key == HS_OK) { over = NOTHING; return true; }
    if (problem == 'k' || (key != HS_OK && !(problem == 't' && key == HS_RIGHT_SOFT))) return false;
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
    // Not where a name or an address goes, and a bank's pages teach it nothing.
    editor.predict = field.kind == 'T' && !(tool && tool->private) && setting(SET_predict) && !strcmp(lang_code(), "en");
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

static void field_open(void)
{
    *text = 0;
    ui_editor_open(&editor, text, sizeof text);
    field_mode();
    field.typing = true;
    field_take();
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

static bool page_key(enum handset_key key, int64_t now, bool *leave)
{
    if (key == HS_BACK || (key == HS_LEFT_SOFT && (!map || full || !painted || field.typing || grip.stuck))) {
        if (field.typing) return field_key(key, now);
        *leave = page_back(now);
        return true;
    }
    if (!painted) return false;
    escape.sent = false;
    here.touched = true;
    if (field.typing) return field_key(key, now);
    if (map && !full && (key == HS_LEFT_SOFT || key == HS_RIGHT_SOFT)) {
        page_send(key == HS_RIGHT_SOFT ? HS_HASH : HS_STAR);
        return false;
    }
    if (key == HS_RIGHT_SOFT || (map && !full && key == HS_OK)) {
        over = MENU;
        menu.selected = menu.first = 0;
        return true;
    }
    if (field.focused && key == HS_OK) {
        field_open();
        return true;
    }
    bool number = (key >= HS_DIGIT_0 && key <= HS_DIGIT_9) || (key >= HS_HOLD_0 && key <= HS_HOLD_9);
    if (field.focused && number) {
        // A letter key on a field starts writing at once.
        field_open();
        return field_key(key, now) || true;
    }
    if ((key >= HS_UP && key <= HS_OK) || number || key == HS_STAR || key == HS_HASH) page_send(key);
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
const char *web_app_heading(char site[static 40])
{
    bool own = !*address_site(url, site, 40);
    for (int i = 0; tool && i < tool->action_count && !own; ++i) {
        char other[40];
        own = !strcmp(domain(site), domain(address_site(tool->actions[i].url, other, sizeof other)));
    }
    return own ? name() : *title && !(field.focused && field.secret) ? title : site;
}

static void page_draw(void)
{
    char site[40], line[80];
    ui_title(web_app_heading(site));
    if (!painted) {
        snprintf(line, sizeof line, T("Opening %s"), name());
        ui_empty(tool ? tool->icon : UI_ICON_BROWSER, line, site);
        ui_bar(UI_PAD*3, UI_BOTTOM - 36, UI_W - 6*UI_PAD, 12, progress, 100);
        ui_keys("Back", NULL, NULL);
        return;
    }
    ui_image(0, full ? 0 : UI_TOP, UI_W, page_rows, page);
    if (full) return;
    if (loading) ui_fill(0, UI_TOP - 2, UI_W * progress / 100, 2, UI_ACCENT);
    drawn_progress = progress;
    if (grip.stuck && !field.typing) {
        ui_fill(0, UI_H - STUCK_H, UI_W, STUCK_H, UI_BG);
        ui_fill(0, UI_H - STUCK_H, UI_W, 1, UI_LINE);
        ui_text(UI_PAD, UI_H - STUCK_H + 7, UI_W - 2*UI_PAD, UI_CENTRE, UI_SMALL, UI_INK, T("Page busy. Back ends it."));
        return;
    }
    // Back, Select and Menu do what they do everywhere, so the page gets their
    // row. A map needs more keys than that, and shows which.
    if (!field.typing) {
        if (bar() && map) ui_keys4("-", "Menu", "5", "Here", "+");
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
        { "4  6", N_("The same sideways") }, { "5", N_("Where you are, on a map") }, { N_("Hold 2  8"), N_("Top, end") },
        { "*  #", N_("Smaller, larger") }, { N_("Back"), N_("Previous page") }
    };
    ui_title(T("Keys"));
    for (int i = 0, y = UI_TOP + 10; i < COUNT(help); ++i, y += 29) {
        ui_text(UI_PAD, y, 84, UI_LEFT, UI_BOLD, UI_ACCENT, T(help[i][0]));
        ui_text(UI_PAD + 88, y, UI_W - 2*UI_PAD - 88, UI_LEFT, UI_BODY, UI_INK, T(help[i][1]));
    }
    ui_keys("Back", NULL, NULL);
}

static void draw(int64_t now)
{
    (void)now;
    char site[40];
    // The menu always has the real address.
    if (over != NOTHING || !on_page) ui_title(over == MENU && on_page && *address_site(url, site, sizeof site) ? site : name());
    switch (over) {
    case ENTRY: entry_draw(); return;
    case MENU:
        menu_build();
        ui_list_draw(&menu, 1, menu_row, NULL);
        ui_keys("Back", "Select", NULL);
        return;
    case QUESTION: question_draw(); return;
    case PROBLEM: problem_draw(); return;
    case NOTE:
        ui_empty(entry->icon, entry->label, T(entry->prompt));
        ui_keys("Back", "Continue", NULL);
        return;
    case KEYS: keys_draw(); return;
    case CLEAR:
        ui_confirm(UI_ICON_DELETE, tool ? "Sign out and clear?" : "Clear browsing data?",
                   tool ? T("You'll have to sign in again. Nothing is deleted from your account.") :
                   T("Sites forget you on this phone. Your bookmarks stay."));
        ui_keys("Back", "Clear", NULL);
        return;
    default: break;
    }
    if (on_page) page_draw();
    else front_draw();
}

static enum app_action key(enum handset_key k, int64_t now)
{
    bool back = k == HS_BACK || k == HS_LEFT_SOFT, changed = false, leave = false;
    switch (over) {
    case ENTRY: {
        enum ui_edit edit = ui_editor_key(&editor, k, now);
        if (edit == UI_EDIT_CANCEL && *entry_to) {
            strcpy(text, entry_to);
            *entry_to = 0;
            ui_editor_open(&editor, text, sizeof text);
        }
        else if (edit == UI_EDIT_CANCEL) over = NOTHING;
        else if (edit == UI_EDIT_DONE) changed = entry_done();
        changed |= edit != UI_EDIT_IGNORED;
        break;
    }
    case MENU: changed = menu_key(k, &leave); break;
    case QUESTION: changed = question_key(k); break;
    case PROBLEM: changed = problem_key(k, now, &leave); break;
    case NOTE: case KEYS: case CLEAR:
        if (!back && (k != HS_OK || over == KEYS)) break;
        changed = true;
        if (back) over = NOTHING;
        else if (over == NOTE) choose(item_at((int)(entry - tool->actions)));
        else {
            send_text('d', "clear");
            page_drop();
            over = NOTHING;
            if (direct()) choose(item_at(0));
        }
        break;
    default:
        if (on_page) changed = page_key(k, now, &leave);
        else if (back) return APP_BACK;
        else if (k >= HS_DIGIT_0 && k <= HS_DIGIT_9 && top_items() && item_at(0).action->shape == WEB_FIELD) {
            // Start typing without going to the field first.
            selected = 0;
            entry_open(item_at(0).action);
            changed = ui_editor_key(&editor, k, now) != UI_EDIT_IGNORED;
        } else changed = front_key(k);
    }
    return leave ? APP_BACK : changed ? APP_DRAW : APP_IGNORED;
}

static double apart(const struct position *a, const struct position *b)
{
    double north = (a->latitude - b->latitude) * 111320;
    double east = (a->longitude - b->longitude) * 111320 * cos(a->latitude * 0.0174533);
    return sqrt(north * north + east * east);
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
    if (here.told && apart(&p, &here.last) < 10) return here.next;
    char line[80];
    snprintf(line, sizeof line, "%.6f %.6f %.0f", p.latitude, p.longitude, (double)p.metres);
    here.told = send_text('g', line);
    here.last = p;
    // The map opened before the phone knew, or far from here. Start again,
    // unless somebody is using it already.
    if (opened >= 0 && tool && tool->actions[opened].here && !here.touched && (!here.used || apart(&p, &here.at) > NEAR_M)) {
        int action = opened;
        page_open(action_url(&tool->actions[opened], ""));
        opened = action;
        return now;
    }
    return here.next;
}

static int64_t next(int64_t now)
{
    int64_t wake = place_tick(now);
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
    if (over == QUESTION) answer(-1);
    over = NOTHING;
    from.set = false;
    *here.site = 0;
}

const struct app web_app = { .name = "Web", .key = key, .draw = draw, .next = next, .typing = typing, .close = closed };

// The host's side.
struct web_want web_app_want(void)
{
    // A page that took the browser down may do so again, so the owner decides.
    bool open = over != PROBLEM || ready;
    return (struct web_want){ .open = open, .shown = on_page && over != PROBLEM, .tool = tool };
}

uint16_t *web_app_page(void) { return page; }
bool web_app_awake(void) { return on_page && (playing || (full && painted) || (loading && !painted)); }
bool web_app_slow(void) { return on_page && tool && tool->slow; }

bool web_app_opening(void) { return on_page && !painted && over != PROBLEM; }

bool web_app_ended(void)
{
    bool ended = grip.ended;
    grip.ended = false;
    return ended;
}

bool web_app_picture(int height)
{
    bool first = !painted;
    if (!on_page || !asked) return false;
    grip.back_at = 0;
    page_rows = height;
    painted = true;
    if (escape.sent && !escape.moved) {
        uint16_t now[30*32];
        int other = 0;
        look_at_page(now);
        for (int i = 0; i < COUNT(now); ++i) other += now[i] != escape.seen[i];
        escape.moved = other > COUNT(now) / 6;
    }
    return first || over != NOTHING;
}

// True if the page goes down to the end of the screen, where others have their keys.
bool web_app_tall(void) { return on_page && painted && over == NOTHING && !field.typing && (full || !bar()); }

bool web_app_blit(uint16_t *frame)
{
    if (!on_page || !painted || over != NOTHING || page_rows != page_height()) return false;
    if (full) {
        memcpy(frame, page, sizeof page);
        return true;
    }
    int top = 0, bottom = page_height();
    if (grip.stuck && !field.typing && bottom > UI_H - STUCK_H - UI_TOP) bottom = UI_H - STUCK_H - UI_TOP;
    if (field.typing) {
        int bar = bar_top() - UI_TOP;
        bottom = bar ? bar : UI_BOTTOM - UI_TOP;
        if (!bar) top = BAR_H;
    }
    memcpy(frame + (UI_TOP + top)*UI_W, page + top*UI_W, (size_t)(bottom - top) * UI_W * sizeof *page);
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
    if (!on_page && !strchr("umqv", *copy)) return false;
    switch (*copy) {
    case 'p':
        progress = atoi(body);
        if (progress < 0 || progress > 100) progress = 100;
        if (loading == (progress < 100) && progress - drawn_progress < 8 && progress >= drawn_progress) return false;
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
                                                 (field.tapped_at && now - field.tapped_at < TAPPED_MS))) field_open();
        if (field.typing) field_settle(now);
        return over == NOTHING && (draw_again || field.typing);
    }
    case 'k': {
        int key, age;
        if (sscanf(body, "%d %d", &key, &age) != 2 || age < 0 || over != NOTHING) return false;
        if (key == HS_STAR || key == HS_HASH) { zoom_step(key == HS_HASH ? 1 : -1); return false; }
        if (!field.focused) return false;
        if (!(key >= HS_DIGIT_0 && key <= HS_DIGIT_9) && !(key >= HS_HOLD_0 && key <= HS_HOLD_9)) return false;
        // The time it was pressed tells a second letter from a second try.
        return page_key(key, now - age, &(bool){false});
    }
    case 'q':
        if (!*body) {
            if (over == QUESTION) over = NOTHING;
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
        full = full && kind == 'o';
        over = QUESTION;
        return true;
    case 'x':
        problem = *body;
        loading = false;
        if (line && !strncmp(line + 1, "https://", 8) && strlen(line + 1) < sizeof url) strcpy(url, line + 1);
        if (strchr("em", problem)) painted = false;
        over = PROBLEM;
        field_close();
        return true;
    case 'f':
        if (*body != '0' && !full) size_page(*body == '2' ? TURNED : WHOLE);
        else if (*body == '0' && full) size_page(PART);
        return true;
    case 'm': playing = *body == '1'; return false;
    case 'v': {
        // Rows come and go in an open menu. The chosen one stays chosen.
        enum command chosen = commands[menu.selected];
        film = atoi(body);
        if (over != MENU) return false;
        menu_build();
        int i = menu.count;
        while (--i > 0 && commands[i] != chosen) {}
        menu.selected = i;
        return true;
    }
    case 'j': blocking = *body == '1'; return over == MENU;
    case 'b': map = *body == '1'; return over == NOTHING && bar() && !full;
    case 'c': escape.open = *body; return false;
    case 'h': grip.stuck = *body == '1'; return over == NOTHING;
    default: return false;
    }
}

bool web_app_lost(bool expected)
{
    bool was_ready = ready;
    ready = asked = playing = full = can_back = can_forward = painted = grip.stuck = false;
    blocking = -1;
    film = 0;
    grip.back_at = 0;
    memset(page, 0, sizeof page);
    field_close();
    if (!on_page) return true;
    // Ask for the same page again when the host returns. One that ended while
    // its page was showing needs a reason first.
    loading = true;
    progress = 0;
    if (over == MENU || over == QUESTION) over = NOTHING;
    if (!expected) {
        problem = was_ready ? 'e' : 0;
        over = PROBLEM;
    }
    return true;
}
