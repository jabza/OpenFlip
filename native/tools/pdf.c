// PDF: the documents on the phone and the memory card, and the pages of one. A page
// is as wide as the screen. Its words alone can be read in the phone's own letters.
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

enum { HEIGHT = UI_BOTTOM - UI_TOP, CLOSEST = 4, STEP = HEIGHT * 3 / 4, END = 1 << 20, TYPED_MS = 1200, GAP = 4, EDGE = 8 };

// --- The documents ---

static struct ui_list list;
static char chosen[MEDIA_PATH];
static int64_t since, today;

static const char *path_of(int i)
{
    const struct media_file *f = media_file(i);
    return f ? f->path : "";
}

static void follow(void)
{
    if (media_listed() != MEDIA_PDF) media_list(MEDIA_PDF);
    list.count = media_count();
    if (!list.count) return;
    if (*chosen && strcmp(path_of(list.selected), chosen))
        for (int i = 0; i < list.count; ++i) if (!strcmp(path_of(i), chosen)) { list.selected = i; break; }
    if (list.selected >= list.count) list.selected = list.count - 1;
    COPY(chosen, path_of(list.selected));
}

static void size_text(char *out, size_t size, int64_t bytes)
{
    if (bytes < 1000000) snprintf(out, size, "%d KB", (int)((bytes + 999) / 1000));
    else snprintf(out, size, "%d MB", (int)((bytes + 500000) / 1000000));
}

static void row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static char detail[48];
    char when[24], size[16];
    const struct media_file *f = media_file(i);
    when_short(when, sizeof when, f->when, today);
    size_text(size, sizeof size, f->size);
    snprintf(detail, sizeof detail, "%s%s%s", when, *when ? ", " : "", size);
    out->text = f->name;
    out->detail = detail;
}

static void list_draw(int64_t now)
{
    today = wall_clock(now);
    media_show(NULL);
    if (list.count) ui_list_draw(&list, 2, row, NULL);
    else if (!media_listing()) ui_empty(UI_ICON_TEXT, "No PDF files", NULL);
    else if (now >= since + VIEWER_PATIENCE) ui_empty(UI_ICON_TEXT, "Searching", NULL);
    ui_keys("Back", list.count ? "Open" : NULL, list.count ? "Delete" : NULL);
}

// --- One of them ---

static enum { LIST, PAGES, PASSWORD, REMOVE } page;
static bool single;                       // Another tool's
static struct media_part part;
static int64_t asked, typed_until;
static int pages, typed;                  // Typed is the page to go to
static char password[sizeof part.password];
static struct ui_editor editor;

static void look_at(const char *path, int64_t now)
{
    part = (struct media_part){ .zoom = 1, .w = UI_W, .h = HEIGHT };
    COPY(part.path, path);
    page = PAGES;
    asked = now;
    pages = typed = 0;
    typed_until = 0;
}

static const struct media_view *seen(void)
{
    const struct media_view *v = media_view();
    return v->state == MEDIA_SHOWN && !strcmp(v->part.path, part.path) ? v : NULL;
}

// The page in view is the one that was asked for, so there is a place to move from.
static const struct media_view *settled(void)
{
    const struct media_view *v = seen();
    return v && !v->busy && v->part.words == part.words ? v : NULL;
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
        ui_empty(UI_ICON_TEXT, "No text on this page", NULL);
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
    part.y = low ? END : 0;
    rows.low = low;
    return true;
}

// Down at the end of a page goes on at the top of the next.
static bool scroll(int way)
{
    const struct media_view *v = settled();
    if (part.words) {
        int most = rows.count - rows_high(), step = rows_high() - 1;
        if (!v) return false;
        if (way > 0 ? rows.top >= most : rows.top <= 0) return go(part.page + way, way < 0);
        rows.top += way * step;
        return true;
    }
    // Keys may come faster than pages, so they add to what was asked for last.
    v = seen();
    if (!v || v->part.page != part.page || v->part.zoom != part.zoom) return false;
    int low = v->height - v->part.h;
    part.y = viewer_within(part.y, low);
    if (way > 0 ? part.y >= low : part.y <= 0) return go(part.page + way, way < 0);
    part.y = viewer_within(part.y + way * STEP, low);
    return true;
}

static bool aside(int way)
{
    const struct media_view *v = seen();
    if (part.zoom == 1 || part.words) return go(part.page + way, false);
    if (!v || v->part.zoom != part.zoom) return false;
    int right = v->width - v->part.w, before = viewer_within(part.x, right);
    part.x = viewer_within(before + way * UI_W / 2, right);
    return part.x != before;
}

static void zoom_to(int zoom)
{
    const struct media_view *v = seen();
    if (!v || part.words) return;
    // From the left and the top, where a line and a column begin.
    part.x = v->part.x * zoom / v->part.zoom;
    part.y = v->part.y * zoom / v->part.zoom;
    part.zoom = zoom;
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
    memset(part.password, 0, sizeof part.password);
    memset(password, 0, sizeof password);
    if (single) return APP_BACK;
    page = LIST;
    return APP_DRAW;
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

static enum app_action pages_key(enum handset_key key, int64_t now)
{
    if (type(key, now)) return APP_DRAW;
    if (typed && key == HS_OK) return arrive() ? APP_DRAW : APP_IGNORED;
    typed = 0;
    bool moved = true;
    switch (key) {
    case HS_BACK:
        if (part.words) turn_to(false);
        else if (part.zoom > 1) zoom_to(1);
        else return leave();
        break;
    case HS_UP: moved = scroll(-1); break;
    case HS_DOWN: moved = scroll(1); break;
    case HS_LEFT: moved = aside(-1); break;
    case HS_RIGHT: moved = aside(1); break;
    case HS_OK: zoom_to(part.zoom < CLOSEST ? part.zoom * 2 : 1); break;
    case HS_HASH: if (part.zoom < CLOSEST) zoom_to(part.zoom * 2); break;
    case HS_STAR: if (part.zoom > 1) zoom_to(part.zoom / 2); break;
    case HS_LEFT_SOFT:
        if (!seen()) return APP_IGNORED;
        turn_to(!part.words);
        break;
    case HS_RIGHT_SOFT: moved = single && viewer_save(part.path); break;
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
    page = PAGES;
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
    media_show(&part);
    const struct media_view *v = media_view();
    bool trying = v->state == MEDIA_PASSWORD_NEEDED; // With the password that was just typed
    if (trying && !v->busy) {
        ask_password();
        password_draw();
        return;
    }
    if (v->pages) pages = v->pages;
    if (pages > 1 || typed) {
        snprintf(title, sizeof title, T("%d of %d"), typed ? typed : part.page + 1, pages);
        ui_title(title);
    } else ui_title(viewer_name(part.path));
    if (v->state == MEDIA_SHOWN && v->part.words) words_draw(v);
    else if (v->state == MEDIA_SHOWN) ui_image((UI_W - v->part.w) / 2, UI_TOP, v->part.w, v->part.h, v->pixels);
    else if (v->state != MEDIA_WAITING && !trying) viewer_problem(v->state, MEDIA_PDF);
    else if (now >= asked + VIEWER_PATIENCE) ui_empty(UI_ICON_TEXT, "Opening", NULL);
    const char *zoom = !seen() || part.words ? NULL : part.zoom < CLOSEST ? "Zoom in" : "Zoom out";
    ui_keys(!seen() ? NULL : part.words ? "Page" : "Text", zoom, single ? viewer_save_label(part.path) : NULL);
    viewer_note(now);
}

// --- The tool ---

static void open(int64_t now)
{
    list = (struct ui_list){0};
    *chosen = 0;
    page = LIST;
    single = false;
    since = now;
    media_list(MEDIA_PDF);
}

static void show(const char *path)
{
    single = true;
    look_at(path, since);
}

static void close(void)
{
    memset(&part, 0, sizeof part);
    memset(password, 0, sizeof password);
    free(rows.at);
    memset(&rows, 0, sizeof rows);
    viewer_forget();
    media_close();
}

static enum app_action key(enum handset_key k, int64_t now)
{
    if (page == PAGES) return pages_key(k, now);
    if (page == PASSWORD) return password_key(k, now);
    follow();
    if (page == REMOVE) {
        if (k == HS_OK) {
            media_delete(chosen);
            *chosen = 0;
        } else if (k != HS_BACK && k != HS_LEFT_SOFT) return APP_IGNORED;
        page = LIST;
        return APP_DRAW;
    }
    if (k == HS_BACK || k == HS_LEFT_SOFT || k == HS_LEFT) return APP_BACK;
    if (ui_list_key(&list, k)) {
        COPY(chosen, path_of(list.selected));
        return APP_DRAW;
    }
    if (!list.count) return APP_IGNORED;
    if (k == HS_OK || k == HS_RIGHT) look_at(chosen, now);
    else if (k == HS_RIGHT_SOFT) page = REMOVE;
    else return APP_IGNORED;
    return APP_DRAW;
}

static void draw(int64_t now)
{
    if (page == PAGES) pages_draw(now);
    else if (page == PASSWORD) {
        ui_editor_tick(&editor, now);
        password_draw();
    } else {
        follow();
        if (page == REMOVE && list.count) {
            ui_confirm(UI_ICON_DELETE, "Delete this file?", viewer_name(chosen));
            ui_keys("Back", "Delete", NULL);
        } else list_draw(now);
    }
}

static int64_t next(int64_t now)
{
    if (page == PASSWORD) return ui_editor_due(&editor) ? ui_editor_due(&editor) : APP_IDLE;
    if (page == LIST) return !list.count && media_listing() && now < since + VIEWER_PATIENCE ? since + VIEWER_PATIENCE : APP_IDLE;
    int64_t due = viewer_next(now);
    if (typed && typed_until < due) due = typed_until;
    if (page == PAGES && media_view()->state != MEDIA_SHOWN && now < asked + VIEWER_PATIENCE && asked + VIEWER_PATIENCE < due)
        due = asked + VIEWER_PATIENCE;
    return due;
}

static bool typing(void) { return page == PASSWORD; }

const struct app pdf_app = {
    .name = N_("PDF"), .open = open, .close = close, .key = key, .draw = draw, .next = next, .typing = typing, .show = show
};
