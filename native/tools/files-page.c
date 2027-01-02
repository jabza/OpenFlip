// Paper is as wide as the screen, books are laid out for it, tables are as wide as they
// are, and texts come in the phone's own letters. An archive is a list again.
#include "files-tool.h"
#include "lang.h"
#include "platform.h"
#include "text.h"
#include <stdio.h>
#include <stdlib.h>

enum {
    CLOSEST = 4, STEP = UI_H * 3 / 4, END = 1 << 20, TYPED_MS = 1200, GAP = 4, EDGE = 8,
    BARS_MS = 2500, TURNED_MS = 1500,
    TABLE_STEP = 200,                     // Whole rows at both sizes
    LEVELS = 4, PLACES = 40
};

static struct media_part part;
static int64_t asked, typed_until;
static int pages, typed;                  // Typed is the page to go to
static int64_t bars_until, turned_until;  // A page has the whole screen. Its number shows for a moment
static int turned;                        // The page that it was for
static bool unlocking;                    // The password is being typed
static struct { int *at, count, room, top, page, height; bool low; const char *text; } rows;
static struct { const char **at; int count, room; const char *text; } names; // What is in an archive
static char password[sizeof part.password];
static struct ui_editor editor;

// Where somebody was in the last long ones, so that a book opens there again
struct place { uint32_t name; int16_t page; uint8_t zoom, words; };
static struct place places[PLACES];

static uint32_t name_sum(const char *path)
{
    uint32_t sum = 2166136261u;
    for (path = files_name(path); *path; ++path) sum = (sum ^ (uint8_t)*path) * 16777619u;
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
    part = (struct media_part){ .zoom = 1, .w = UI_W, .h = UI_H };
    COPY(part.path, path);
    asked = now;
    pages = typed = turned = 0;
    typed_until = bars_until = turned_until = 0;
    unlocking = false;
    rows.text = names.text = NULL;
    rows.top = 0;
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
static bool barred(int64_t now) { return !seen() || now < bars_until || files_noting(now); }
static bool lettered(void) { return part.words || form() == MEDIA_AS_TEXT; }

// --- An archive ---

// What is open in what: an archive in a mail, and a letter in that.
static struct { char path[MEDIA_PATH]; struct ui_list list; } outside[LEVELS];
static int level;
static struct ui_list entries;
static bool taking;
static enum media_state untaken;          // Why the last one didn't come out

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
    char path[MEDIA_PATH];
    entry(i, path, sizeof path);
    char *slash = strrchr(path, '/');
    if (slash) *slash = 0;
    *out = files_row(slash ? slash + 1 : path, slash ? path : "");
}

static void take(void)
{
    char name[MEDIA_PATH];
    int number = entry(entries.selected, name, sizeof name);
    media_take(number, files_name(name));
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
    else if (files_opens(path, now)) return true;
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

static int row_step(void) { return ui_height(UI_BODY) + GAP; }
static int rows_high(void) { return (UI_H - EDGE) / row_step(); }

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

static void words_draw(const struct media_view *v, bool barred)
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
        int y = EDGE + i * row_step();
        if (barred && (y < UI_TOP || y + ui_height(UI_BODY) > UI_BOTTOM)) continue; // Behind the bars
        const char *from = v->text + rows.at[rows.top + i];
        int n = ui_row_bytes(UI_W - 2*UI_PAD, UI_BODY, from);
        if (n >= (int)sizeof line) n = sizeof line - 1;
        memcpy(line, from, (size_t)n);
        line[n] = 0;
        ui_text(UI_PAD, y, UI_W - UI_PAD - 2, UI_LEFT, UI_BODY, UI_INK, line);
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
    part.y = files_within(part.y, low);
    if (way > 0 ? part.y >= low : part.y <= 0) return go(part.page + way, way < 0);
    part.y = files_within(part.y + way * step, low);
    return true;
}

static bool aside(int way)
{
    const struct media_view *v = seen();
    if (!v || v->part.zoom != part.zoom) return false;
    if (lettered() || v->width <= v->part.w) return go(part.page + way, false);
    int right = v->width - v->part.w, before = files_within(part.x, right);
    part.x = files_within(before + way * UI_W / 2, right);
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
    unlocking = true;
    *password = 0;
    ui_editor_open(&editor, password, sizeof password);
    editor.secret = true;
    editor.mode = UI_LOWER;
    if (*part.password) editor.error = N_("Wrong password");
}

// Back to the archive that this came from, if there is one.
static bool outwards(int64_t now)
{
    remember();
    memset(part.password, 0, sizeof part.password);
    memset(password, 0, sizeof password);
    if (!level) return false;
    entries = outside[--level].list;
    look_at(outside[level].path, now);
    return true;
}

static enum app_action leave(int64_t now) { return outwards(now) ? APP_DRAW : APP_BACK; }

static enum app_action entries_key(enum handset_key key, int64_t now)
{
    if (key == HS_BACK || key == HS_LEFT || key == HS_LEFT_SOFT) {
        bool stops = taking || untaken != MEDIA_WAITING;
        taking = false;
        untaken = MEDIA_WAITING;
        return stops ? APP_DRAW : leave(now);
    }
    if (key == HS_RIGHT_SOFT) return files_right_key(part.path) ? APP_DRAW : APP_IGNORED;
    if (taking || !entries.count || untaken != MEDIA_WAITING) return APP_IGNORED;
    if (ui_list_key(&entries, key)) return APP_DRAW;
    if (key != HS_OK && key != HS_RIGHT) return APP_IGNORED;
    take();
    return APP_DRAW;
}

static void entries_draw(const struct media_view *v, int64_t now)
{
    ui_title(files_name(part.path));
    read_names(v);
    bool failed = untaken != MEDIA_WAITING;
    if (failed) files_problem(untaken, false);
    else if (taking) ui_empty(UI_ICON_FILES, "Opening", NULL);
    else if (!names.count) ui_empty(UI_ICON_FILES, "Empty", NULL);
    else ui_list_draw(&entries, 2, entry_row, NULL);
    ui_keys("Back", taking || failed || !names.count ? NULL : "Open", files_right(part.path));
    files_note(now);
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

static enum app_action password_key(enum handset_key key, int64_t now)
{
    enum ui_edit done = ui_editor_key(&editor, key, now);
    if (done == UI_EDIT_CANCEL) return leave(now);
    if (done == UI_EDIT_IGNORED) return APP_IGNORED;
    if (done != UI_EDIT_DONE || !*password) return APP_DRAW;
    memcpy(part.password, password, sizeof part.password);
    memset(password, 0, sizeof password);
    unlocking = false;
    asked = now;
    return APP_DRAW;
}

enum app_action files_page_key(enum handset_key key, int64_t now)
{
    if (unlocking) return password_key(key, now);
    if (form() == MEDIA_AS_LIST) return entries_key(key, now);
    if (type(key, now)) return APP_DRAW;
    if (typed && key == HS_OK) return arrive() ? APP_DRAW : APP_IGNORED;
    typed = 0;
    // What can't be seen only shows itself first.
    bool soft = key == HS_LEFT_SOFT || key == HS_RIGHT_SOFT, hidden = !barred(now);
    bars_until = soft && hidden ? now + BARS_MS : 0;
    if (soft && hidden) return APP_DRAW;
    bool moved = true;
    switch (key) {
    case HS_BACK:
        if (part.words) turn_to(false);
        else if (part.zoom > 1 && form() != MEDIA_AS_BOOK) zoom_to(1);
        else return leave(now);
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
        if (form() != MEDIA_AS_PAGES) return leave(now);
        turn_to(!part.words);
        break;
    case HS_RIGHT_SOFT: moved = files_right_key(part.path); break;
    default: return APP_IGNORED;
    }
    return moved || (!soft && !hidden) ? APP_DRAW : APP_IGNORED;
}

static void password_draw(void)
{
    ui_title(files_name(part.path));
    ui_text(UI_PAD, UI_TOP + 12, UI_W - 2*UI_PAD, UI_LEFT, UI_BODY, UI_INK, T("Password"));
    int y = UI_TOP + 18 + ui_height(UI_BODY);
    ui_editor_draw(&editor, y, 36);
    ui_editor_hint(&editor, y + 44);
    ui_keys("Cancel", "Open", "Delete");
}

// Which page it is, in the corner
static void number_draw(const char *text)
{
    int w = ui_width(UI_SMALL, text) + 16, h = ui_height(UI_SMALL) + 8;
    ui_fill(UI_W - w, UI_H - h, w, h, UI_BG);
    ui_text(UI_W - w, UI_H - h + 4, w, UI_CENTRE, UI_SMALL, UI_INK, text);
}

void files_page_draw(int64_t now)
{
    char title[32];
    if (unlocking) {
        ui_editor_tick(&editor, now);
        password_draw();
        return;
    }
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
    snprintf(title, sizeof title, T("%d of %d"), typed ? typed : part.page + 1, pages);
    if (seen() && *v->title && !typed) ui_title(v->title);
    else ui_title(pages > 1 || typed ? title : files_name(part.path));
    bool bars = barred(now), shown = v->state == MEDIA_SHOWN;
    if (shown && !v->busy && turned != v->part.page) {
        turned = v->part.page;
        turned_until = now + TURNED_MS;
    }
    if (shown && v->text) {
        if (!bars) ui_bare();
        words_draw(v, bars);
    } else if (shown) ui_full(v->part.w, v->part.h, v->pixels, bars);
    else if (v->state != MEDIA_WAITING && !trying) files_problem(v->state, false);
    else if (now >= asked + FILES_PATIENCE) ui_empty(UI_ICON_FILES, "Opening", NULL);
    if (!bars) {
        if (pages > 1 && (typed || now < turned_until)) number_draw(title);
        return;
    }
    const char *zoom = !seen() || lettered() ? NULL : closer() ? "Zoom in" : "Zoom out";
    ui_keys(!seen() || v->form != MEDIA_AS_PAGES ? "Back" : part.words ? "Page" : "Text", zoom, files_right(part.path));
    files_note(now);
}

// --- For files.c ---

void files_page_start(void)
{
    taking = false;
    untaken = MEDIA_WAITING;
    level = 0;
    if (store_load("files-places", places, sizeof places) != (int)sizeof places) memset(places, 0, sizeof places);
}

void files_page_open(const char *path, int64_t now) { look_at(path, now); }
void files_page_turn(int page) { part.page = page; part.words = false; }

int64_t files_page_next(int64_t now)
{
    if (unlocking) return ui_editor_due(&editor) ? ui_editor_due(&editor) : APP_IDLE;
    if (took(now)) return now;
    const struct media_view *v = seen();
    if (v && !v->busy && (v->form == MEDIA_AS_PICTURE || v->form >= MEDIA_AS_SOUND)) {
        bool picture = v->form == MEDIA_AS_PICTURE;
        char path[MEDIA_PATH];
        COPY(path, part.path);
        (picture ? files_to_picture : files_to_player)(path, outwards(now), now);
        return now;
    }
    int64_t due = files_note_next(now);
    if (typed && typed_until < due) due = typed_until;
    if (now < bars_until && bars_until < due) due = bars_until;
    if (now < turned_until && turned_until < due) due = turned_until;
    if (media_view()->state != MEDIA_SHOWN && now < asked + FILES_PATIENCE && asked + FILES_PATIENCE < due) due = asked + FILES_PATIENCE;
    return due;
}

bool files_page_typing(void) { return unlocking; }

void files_page_end(void)
{
    remember();
    memset(&part, 0, sizeof part);
    memset(password, 0, sizeof password);
    free(rows.at);
    memset(&rows, 0, sizeof rows);
    free(names.at);
    memset(&names, 0, sizeof names);
    unlocking = taking = false;
    level = 0;
}
