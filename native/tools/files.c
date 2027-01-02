// Files: everything on the phone and the memory card, newest first, and what is in
// one. Paper is as wide as the screen, books are laid out for it, tables are as wide
// as they are, and texts come in the phone's own letters. An archive is a list again.
#include "app.h"
#include "lang.h"
#include "media.h"
#include "platform.h"
#include "text.h"
#include "ui.h"
#include "viewer.h"
#include "when.h"
#include <stdio.h>
#include <stdlib.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum {
    HEIGHT = UI_BOTTOM - UI_TOP, CLOSEST = 4, STEP = HEIGHT * 3 / 4, END = 1 << 20, TYPED_MS = 1200, GAP = 4, EDGE = 8,
    TABLE_STEP = 200,                     // Whole rows at both sizes
    LEVELS = 4, PLACES = 40
};

// --- The files ---

static struct viewer_list list;
static struct ui_list kinds, options;
static const struct { enum media_kind kind; const char *name; } shown_kinds[] = {
    { MEDIA_ALL, N_("All files") }, { MEDIA_DOCUMENT, N_("Documents") }, { MEDIA_PICTURE, N_("Pictures") }, { MEDIA_ARCHIVE, N_("Archives") }
};

static void list_draw(int64_t now)
{
    media_show(NULL);
    for (int i = 1; i < COUNT(shown_kinds); ++i) if (shown_kinds[i].kind == list.kind) ui_title(T(shown_kinds[i].name));
    viewer_list_draw(&list, now);
    ui_keys("Show", list.list.count ? "Open" : NULL, list.list.count ? "Options" : NULL);
}

static void kind_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = T(shown_kinds[i].name);
    out->mark = shown_kinds[i].kind == list.kind ? UI_CHOSEN : UI_NOT_CHOSEN;
}

static const char *const offers[] = { N_("Send by mail"), N_("Delete") };
static void option_row(int i, struct ui_row *out, void *ctx) { (void)ctx; out->text = T(offers[i]); }

// --- One of them ---

static enum { LIST, KINDS, OPTIONS, VIEW, PASSWORD, REMOVE } page;
static bool single;                       // Another tool's
static struct media_part part;
static int64_t asked, typed_until;
static int pages, typed;                  // Typed is the page to go to
static char password[sizeof part.password];
static struct ui_editor editor;

// Where somebody was in the last long ones, so that a book opens there again
struct place { uint32_t name; int16_t page; uint8_t zoom, words; };
static struct place places[PLACES];

static uint32_t name_sum(const char *path)
{
    uint32_t sum = 2166136261u;
    for (path = viewer_name(path); *path; ++path) sum = (sum ^ (uint8_t)*path) * 16777619u;
    return sum ? sum : 1;
}

static const struct media_view *seen(void)
{
    const struct media_view *v = media_view();
    return v->state == MEDIA_SHOWN && !strcmp(v->part.path, part.path) ? v : NULL;
}

static void remember(void)
{
    bool book = seen() && seen()->form == MEDIA_AS_BOOK;
    struct place now = { name_sum(part.path), (int16_t)part.page, book ? (uint8_t)part.zoom : 1, part.words };
    int i = 0;
    if (!seen() || pages < 4 || part.page > INT16_MAX) return;
    while (i < PLACES - 1 && places[i].name != now.name) ++i;
    if (!memcmp(&places[i], &now, sizeof now) || (places[i].name != now.name && !part.page)) return;
    memmove(places + 1, places, sizeof *places * (size_t)i);
    places[0] = now;
    store_save("files-places", places, sizeof places);
}

static void look_at(const char *path, int64_t now)
{
    part = (struct media_part){ .zoom = 1, .w = UI_W, .h = HEIGHT };
    COPY(part.path, path);
    page = VIEW;
    asked = now;
    pages = typed = 0;
    typed_until = 0;
    uint32_t name = name_sum(path);
    for (int i = 0; i < PLACES; ++i) if (places[i].name == name) {
        part.page = places[i].page;
        part.zoom = places[i].zoom;
        part.words = places[i].words;
    }
}

// The page in view is the one that was asked for, so there is a place to move from.
static const struct media_view *settled(void)
{
    const struct media_view *v = seen();
    return v && !v->busy && v->part.words == part.words ? v : NULL;
}

static enum media_form form(void)
{
    const struct media_view *v = seen();
    return v ? v->form : MEDIA_AS_PAGES;
}
static bool lettered(void) { return part.words || form() == MEDIA_AS_TEXT; }

// --- An archive ---

// What is open in what: an archive in a mail, and a letter in that.
static struct { char path[MEDIA_PATH]; struct ui_list list; } outside[LEVELS];
static int level;
static struct ui_list entries;
static bool taking;
static enum media_state untaken;          // Why the last one didn't come out
static struct { const char **at; int count, room; const char *text; } names;

static void read_names(const struct media_view *v)
{
    if (names.text == v->text) return;
    names.text = v->text;
    names.count = 0;
    for (const char *s = v->text; *s;) {
        if (names.count == names.room) {
            const char **more = realloc(names.at, (size_t)(names.room + 128) * sizeof *more);
            if (!more) break;
            names.at = more;
            names.room += 128;
        }
        names.at[names.count++] = s;
        s += strcspn(s, "\n");
        s += *s == '\n';
    }
    entries.count = names.count;
    if (entries.selected >= names.count) entries.selected = entries.first = 0;
}

static int entry(int i, char *out, size_t size)
{
    char *name;
    int number = (int)strtol(names.at[i], &name, 10);
    name += *name == '\t';
    size_t n = strcspn(name, "\n");
    text_copy(out, n + 1 < size ? n + 1 : size, name);
    return number;
}

static void entry_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static char path[MEDIA_PATH];
    entry(i, path, sizeof path);
    char *slash = strrchr(path, '/');
    if (slash) *slash = 0;
    out->text = slash ? slash + 1 : path;
    out->detail = slash ? path : " ";
}

static void take(void)
{
    char name[MEDIA_PATH];
    int number = entry(entries.selected, name, sizeof name);
    media_take(number, viewer_name(name));
    taking = true;
    untaken = MEDIA_WAITING;
}

// It's there, so it opens like any other.
static bool took(int64_t now)
{
    const char *path;
    enum media_state state = media_taken(&path);
    if (!taking || state == MEDIA_WAITING) return false;
    taking = false;
    if (state != MEDIA_SHOWN) untaken = state;
    else if (!strcmp(media_tool(path, NULL), "gallery")) app_show("gallery", path);
    else if (level == LEVELS) untaken = MEDIA_LARGE;
    else {
        COPY(outside[level].path, part.path);
        outside[level++].list = entries;
        look_at(path, now);
        entries = (struct ui_list){0};
    }
    return true;
}

// --- Its words, in rows ---

static struct { int *at, count, room, top, page, height; bool low; const char *text; } rows;

static int row_step(void) { return ui_height(UI_BODY) + GAP; }
static int rows_high(void) { return (HEIGHT - EDGE) / row_step(); }

static void break_rows(const struct media_view *v)
{
    if (rows.text == v->text && rows.page == v->part.page && rows.height == ui_height(UI_BODY)) return;
    bool other = rows.text != v->text || rows.page != v->part.page;
    rows.text = v->text;
    rows.page = v->part.page;
    rows.height = ui_height(UI_BODY);
    rows.count = 0;
    for (const char *s = v->text; *s;) {
        if (rows.count == rows.room) {
            int *more = realloc(rows.at, (size_t)(rows.room + 256) * sizeof *more);
            if (!more) break;
            rows.at = more;
            rows.room += 256;
        }
        rows.at[rows.count++] = (int)(s - v->text);
        s += ui_row_bytes(UI_W - 2*UI_PAD, UI_BODY, s);
        while (*s == ' ') ++s;
        if (*s == '\n') ++s;
    }
    if (other) rows.top = rows.low ? rows.count : 0;
    rows.low = false;
}

static void words_draw(const struct media_view *v)
{
    break_rows(v);
    if (!rows.count) {
        ui_empty(UI_ICON_FILES, v->form == MEDIA_AS_TEXT ? "Empty" : "No text on this page", NULL);
        return;
    }
    int high = rows_high();
    if (rows.top > rows.count - high) rows.top = rows.count - high;
    if (rows.top < 0) rows.top = 0;
    for (int i = 0; i < high && rows.top + i < rows.count; ++i) {
        char line[200];
        const char *from = v->text + rows.at[rows.top + i];
        int n = ui_row_bytes(UI_W - 2*UI_PAD, UI_BODY, from);
        if (n >= (int)sizeof line) n = sizeof line - 1;
        memcpy(line, from, (size_t)n);
        line[n] = 0;
        ui_text(UI_PAD, UI_TOP + EDGE + i * row_step(), UI_W - UI_PAD - 2, UI_LEFT, UI_BODY, UI_INK, line);
    }
}

// --- Moving about ---

static bool go(int to, bool low)
{
    if (to < 0 || (pages && to >= pages) || to == part.page) return false;
    part.page = to;
    part.x = 0;
    part.y = low ? END : 0;
    rows.low = low;
    return true;
}

// Down at the end of a page goes on at the top of the next.
static bool scroll(int way)
{
    const struct media_view *v = settled();
    if (lettered()) {
        int most = rows.count - rows_high(), step = rows_high() - 1;
        if (!v) return false;
        if (way > 0 ? rows.top >= most : rows.top <= 0) return go(part.page + way, way < 0);
        rows.top += way * step;
        return true;
    }
    // Keys may come faster than pages, so they add to what was asked for last.
    v = seen();
    if (!v || v->part.zoom != part.zoom) return false;
    if (v->form == MEDIA_AS_BOOK) return go(part.page + way, false);
    if (v->part.page != part.page) return false;
    int low = v->height - v->part.h, step = v->form == MEDIA_AS_TABLE ? TABLE_STEP : STEP;
    part.y = viewer_within(part.y, low);
    if (way > 0 ? part.y >= low : part.y <= 0) return go(part.page + way, way < 0);
    part.y = viewer_within(part.y + way * step, low);
    return true;
}

static bool aside(int way)
{
    const struct media_view *v = seen();
    if (!v || v->part.zoom != part.zoom) return false;
    if (lettered() || v->width <= v->part.w) return go(part.page + way, false);
    int right = v->width - v->part.w, before = viewer_within(part.x, right);
    part.x = viewer_within(before + way * UI_W / 2, right);
    return part.x != before;
}

static bool zoom_to(int zoom)
{
    const struct media_view *v = seen();
    if (!v || lettered() || zoom == part.zoom) return false;
    // From the left and the top, where a line and a column begin.
    part.x = v->part.x * zoom / v->part.zoom;
    part.y = v->part.y * zoom / v->part.zoom;
    part.zoom = zoom;
    return true;
}

static void turn_to(bool words)
{
    part.words = words;
    part.x = part.y = 0;
    part.zoom = 1;
    rows.top = 0;
    rows.text = NULL;
}

static void ask_password(void)
{
    page = PASSWORD;
    *password = 0;
    ui_editor_open(&editor, password, sizeof password);
    editor.secret = true;
    editor.mode = UI_LOWER;
    if (*part.password) editor.error = N_("Wrong password");
}

static enum app_action leave(void)
{
    remember();
    memset(part.password, 0, sizeof part.password);
    memset(password, 0, sizeof password);
    if (level) {
        int64_t now = asked;
        entries = outside[--level].list;
        look_at(outside[level].path, now);
        names.text = NULL;
        return APP_DRAW;
    }
    if (single) return APP_BACK;
    page = LIST;
    return APP_DRAW;
}

static enum app_action entries_key(enum handset_key key)
{
    if (key == HS_BACK || key == HS_LEFT || key == HS_LEFT_SOFT) {
        bool stops = taking || untaken != MEDIA_WAITING;
        taking = false;
        untaken = MEDIA_WAITING;
        return stops ? APP_DRAW : leave();
    }
    if (key == HS_RIGHT_SOFT) return viewer_save(part.path) ? APP_DRAW : APP_IGNORED;
    if (taking || !entries.count || untaken != MEDIA_WAITING) return APP_IGNORED;
    if (ui_list_key(&entries, key)) return APP_DRAW;
    if (key != HS_OK && key != HS_RIGHT) return APP_IGNORED;
    take();
    return APP_DRAW;
}

static void entries_draw(const struct media_view *v, int64_t now)
{
    ui_title(viewer_name(part.path));
    read_names(v);
    bool failed = untaken != MEDIA_WAITING;
    if (failed) viewer_problem(untaken, MEDIA_ARCHIVE);
    else if (taking) ui_empty(UI_ICON_FILES, "Opening", NULL);
    else if (!names.count) ui_empty(UI_ICON_FILES, "Empty", NULL);
    else ui_list_draw(&entries, 2, entry_row, NULL);
    ui_keys("Back", taking || failed || !names.count ? NULL : "Open", viewer_save_label(part.path));
    viewer_note(now);
}

static bool type(enum handset_key key, int64_t now)
{
    if (key < HS_DIGIT_0 || key > HS_DIGIT_9 || pages < 2) return false;
    int next = typed * 10 + (int)(key - HS_DIGIT_0);
    if (!next) return false;
    typed = next > pages ? pages : next;
    typed_until = now + TYPED_MS;
    return true;
}

static bool arrive(void)
{
    if (!typed) return false;
    go(typed - 1, false);
    typed = 0;
    typed_until = 0;
    return true;
}

static bool closer(void) { const struct media_view *v = seen(); return v && v->closer && part.zoom < CLOSEST; }

static enum app_action pages_key(enum handset_key key, int64_t now)
{
    if (form() == MEDIA_AS_LIST) return entries_key(key);
    if (type(key, now)) return APP_DRAW;
    if (typed && key == HS_OK) return arrive() ? APP_DRAW : APP_IGNORED;
    typed = 0;
    bool moved = true;
    switch (key) {
    case HS_BACK:
        if (part.words) turn_to(false);
        else if (part.zoom > 1 && form() != MEDIA_AS_BOOK) zoom_to(1);
        else return leave();
        break;
    case HS_UP: moved = scroll(-1); break;
    case HS_DOWN: moved = scroll(1); break;
    case HS_LEFT: moved = aside(-1); break;
    case HS_RIGHT: moved = aside(1); break;
    case HS_OK: moved = zoom_to(closer() ? part.zoom * 2 : 1); break;
    case HS_HASH: moved = closer() && zoom_to(part.zoom * 2); break;
    case HS_STAR: moved = part.zoom > 1 && zoom_to(part.zoom / 2); break;
    case HS_LEFT_SOFT:
        if (!seen()) return APP_IGNORED;
        if (form() != MEDIA_AS_PAGES) return leave();
        turn_to(!part.words);
        break;
    case HS_RIGHT_SOFT: moved = viewer_save(part.path); break;
    default: return APP_IGNORED;
    }
    return moved ? APP_DRAW : APP_IGNORED;
}

static enum app_action password_key(enum handset_key key, int64_t now)
{
    enum ui_edit done = ui_editor_key(&editor, key, now);
    if (done == UI_EDIT_CANCEL) return leave();
    if (done == UI_EDIT_IGNORED) return APP_IGNORED;
    if (done != UI_EDIT_DONE || !*password) return APP_DRAW;
    memcpy(part.password, password, sizeof part.password);
    memset(password, 0, sizeof password);
    page = VIEW;
    asked = now;
    return APP_DRAW;
}

static void password_draw(void)
{
    ui_title(viewer_name(part.path));
    ui_text(UI_PAD, UI_TOP + 12, UI_W - 2*UI_PAD, UI_LEFT, UI_BODY, UI_INK, T("Password"));
    int y = UI_TOP + 18 + ui_height(UI_BODY);
    ui_editor_draw(&editor, y, 36);
    ui_editor_hint(&editor, y + 44);
    ui_keys("Cancel", "Open", UI_ERASE);
}

static void pages_draw(int64_t now)
{
    char title[32];
    if (typed && now >= typed_until) arrive();
    const struct media_view *v = seen();
    // Larger letters put the same words on another page.
    if (v && !v->busy && v->part.zoom == part.zoom && v->asked == part.page) part.page = v->part.page;
    media_show(&part);
    v = media_view();
    bool trying = v->state == MEDIA_PASSWORD_NEEDED; // With the password that was just typed
    if (trying && !v->busy) {
        ask_password();
        password_draw();
        return;
    }
    if (v->pages) pages = v->pages;
    if (v->state == MEDIA_SHOWN && v->form == MEDIA_AS_LIST) {
        entries_draw(v, now);
        return;
    }
    if (seen() && *v->title && !typed) ui_title(v->title);
    else if (pages > 1 || typed) {
        snprintf(title, sizeof title, T("%d of %d"), typed ? typed : part.page + 1, pages);
        ui_title(title);
    } else ui_title(viewer_name(part.path));
    if (v->state == MEDIA_SHOWN && v->text) words_draw(v);
    else if (v->state == MEDIA_SHOWN) ui_image(v->form == MEDIA_AS_TABLE ? 0 : (UI_W - v->part.w) / 2, UI_TOP, v->part.w, v->part.h, v->pixels);
    else if (v->state != MEDIA_WAITING && !trying) viewer_problem(v->state, MEDIA_DOCUMENT);
    else if (now >= asked + VIEWER_PATIENCE) ui_empty(UI_ICON_FILES, "Opening", NULL);
    const char *zoom = !seen() || lettered() ? NULL : closer() ? "Zoom in" : "Zoom out";
    ui_keys(!seen() || v->form != MEDIA_AS_PAGES ? "Back" : part.words ? "Page" : "Text", zoom, viewer_save_label(part.path));
    viewer_note(now);
}

// --- The tool ---

static void open(int64_t now)
{
    page = LIST;
    single = taking = false;
    untaken = MEDIA_WAITING;
    level = 0;
    viewer_list_start(&list, MEDIA_ALL, now);
    if (store_load("files-places", places, sizeof places) != (int)sizeof places) memset(places, 0, sizeof places);
}

static void show(const char *path)
{
    single = true;
    look_at(path, list.since);
}

static void close(void)
{
    if (page == VIEW) remember();
    memset(&part, 0, sizeof part);
    memset(password, 0, sizeof password);
    free(rows.at);
    memset(&rows, 0, sizeof rows);
    free(names.at);
    memset(&names, 0, sizeof names);
    viewer_forget();
    media_untake();
    media_close();
    media_list(MEDIA_NONE);
}

static enum app_action kinds_key(enum handset_key k, int64_t now)
{
    if (ui_list_key(&kinds, k)) return APP_DRAW;
    if (k == HS_OK || k == HS_RIGHT) {
        viewer_list_start(&list, shown_kinds[kinds.selected].kind, now);
    } else if (k != HS_BACK && k != HS_LEFT && k != HS_LEFT_SOFT) return APP_IGNORED;
    page = LIST;
    return APP_DRAW;
}

static enum app_action options_key(enum handset_key k)
{
    char arg[MEDIA_PATH + 8];
    if (ui_list_key(&options, k)) return APP_DRAW;
    if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) page = LIST;
    else if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    else if (options.selected) page = REMOVE;
    else {
        snprintf(arg, sizeof arg, "attach:%s", list.chosen);
        app_show("mail", arg);
        page = LIST;
    }
    return APP_DRAW;
}

static enum app_action key(enum handset_key k, int64_t now)
{
    if (page == VIEW) return pages_key(k, now);
    if (page == PASSWORD) return password_key(k, now);
    viewer_list_follow(&list);
    if (page == KINDS) return kinds_key(k, now);
    if (page == OPTIONS) return options_key(k);
    if (page == REMOVE) {
        if (k == HS_OK) {
            media_delete(list.chosen);
            *list.chosen = 0;
        } else if (k != HS_BACK && k != HS_LEFT_SOFT) return APP_IGNORED;
        page = LIST;
        return APP_DRAW;
    }
    if (k == HS_BACK || k == HS_LEFT) return APP_BACK;
    if (k == HS_LEFT_SOFT) {
        kinds = (struct ui_list){ .count = COUNT(shown_kinds) };
        while (kinds.selected < kinds.count - 1 && shown_kinds[kinds.selected].kind != list.kind) ++kinds.selected;
        page = KINDS;
        return APP_DRAW;
    }
    if (viewer_list_key(&list, k)) return APP_DRAW;
    if (!list.list.count) return APP_IGNORED;
    if (k == HS_RIGHT_SOFT) {
        options = (struct ui_list){ .count = COUNT(offers) };
        page = OPTIONS;
    } else if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    else if (!strcmp(media_tool(list.chosen, NULL), "gallery")) app_show("gallery", list.chosen);
    else look_at(list.chosen, now);
    return APP_DRAW;
}

static void draw(int64_t now)
{
    if (page == VIEW) pages_draw(now);
    else if (page == PASSWORD) {
        ui_editor_tick(&editor, now);
        password_draw();
    } else {
        viewer_list_follow(&list);
        if (!list.list.count && (page == OPTIONS || page == REMOVE)) page = LIST;
        if (page == REMOVE) {
            ui_confirm(UI_ICON_DELETE, "Delete this file?", viewer_name(list.chosen));
            ui_keys("Back", "Delete", NULL);
        } else if (page == KINDS) {
            ui_title(T("Show"));
            ui_list_draw(&kinds, 1, kind_row, NULL);
            ui_keys("Back", "Choose", NULL);
        } else if (page == OPTIONS) {
            ui_title(viewer_name(list.chosen));
            ui_list_draw(&options, 1, option_row, NULL);
            ui_keys("Back", "Choose", NULL);
        } else list_draw(now);
    }
}

static int64_t next(int64_t now)
{
    if (page == PASSWORD) return ui_editor_due(&editor) ? ui_editor_due(&editor) : APP_IDLE;
    if (page == LIST) return viewer_list_next(&list, now);
    if (page != VIEW) return APP_IDLE;
    if (took(now)) return now;
    int64_t due = viewer_next(now);
    if (typed && typed_until < due) due = typed_until;
    if (media_view()->state != MEDIA_SHOWN && now < asked + VIEWER_PATIENCE && asked + VIEWER_PATIENCE < due) due = asked + VIEWER_PATIENCE;
    return due;
}

static bool typing(void) { return page == PASSWORD; }

const struct app files_app = {
    .name = N_("Files"), .open = open, .close = close, .key = key, .draw = draw, .next = next, .typing = typing, .show = show
};
