// Gallery: the phone's pictures and those on the memory card, newest first. Other
// tools show one of theirs with it, or borrow it to choose one.
#include "app.h"
#include "lang.h"
#include "media.h"
#include "text.h"
#include "ui.h"
#include "viewer.h"
#include <stdio.h>

enum {
    COLUMNS = 3, TILE = 80, SPACE = (TILE - MEDIA_THUMB) / 2,
    ROWS = (UI_BOTTOM - UI_TOP) / TILE,   // Whole ones. Some of the next one shows
    BARS_MS = 2500, CLOSEST = 8
};

static int64_t since;                     // When this app began to look for pictures
static char chosen[MEDIA_PATH];           // Its path, since the list may change

// --- The pictures side by side ---

struct grid { int at, top; };
static struct grid own, borrowed;         // The tool's own, and the one that others borrow

static const char *path_of(const struct grid *g)
{
    const struct media_file *f = media_file(g->at);
    return f ? f->path : "";
}

// Another tool may have used the list, or a file is new or gone.
static void follow(struct grid *g)
{
    if (media_listed() != MEDIA_PICTURE) media_list(MEDIA_PICTURE);
    int count = media_count();
    if (!count) return;
    if (*chosen && strcmp(path_of(g), chosen))
        for (int i = 0; i < count; ++i) if (!strcmp(media_file(i)->path, chosen)) { g->at = i; break; }
    if (g->at >= count) g->at = count - 1;
    COPY(chosen, path_of(g));
}

static void begin(struct grid *g, int64_t now)
{
    *g = (struct grid){0};
    *chosen = 0;
    since = now;
}

static void go(struct grid *g, int to)
{
    g->at = to;
    COPY(chosen, path_of(g));
}

static bool grid_key(struct grid *g, enum handset_key key)
{
    int count = media_count(), last = count - 1, to = g->at, column = to % COLUMNS;
    if (!count) return false;
    switch (key) {
    case HS_LEFT: to = to ? to - 1 : last; break;
    case HS_RIGHT: to = to < last ? to + 1 : 0; break;
    case HS_UP: to = to >= COLUMNS ? to - COLUMNS : last - last % COLUMNS + column; break;
    case HS_DOWN: to = to / COLUMNS < last / COLUMNS ? to + COLUMNS : column; break;
    default: return false;
    }
    go(g, to > last ? last : to);
    return true;
}

static void grid_draw(struct grid *g, int64_t now)
{
    media_show(NULL);
    int count = media_count(), rows = (count + COLUMNS - 1) / COLUMNS, row = g->at / COLUMNS;
    if (!count) {
        if (!media_listing()) ui_empty(UI_ICON_GALLERY, "No pictures", NULL);
        else if (now >= since + VIEWER_PATIENCE) ui_empty(UI_ICON_GALLERY, "Searching", NULL);
        return;
    }
    if (g->top > row) g->top = row;
    if (g->top < row - ROWS + 1) g->top = row - ROWS + 1;
    if (g->top > rows - ROWS) g->top = rows - ROWS;
    if (g->top < 0) g->top = 0;
    for (int i = g->top * COLUMNS; i < count; ++i) {
        int x = i % COLUMNS * TILE + SPACE, y = UI_TOP + (i / COLUMNS - g->top) * TILE + SPACE;
        if (y >= UI_BOTTOM) break;
        bool bad;
        const uint16_t *pixels = media_thumb(media_file(i)->path, &bad);
        if (pixels) ui_image(x, y, MEDIA_THUMB, MEDIA_THUMB, pixels);
        else ui_fill(x, y, MEDIA_THUMB, MEDIA_THUMB, UI_FIELD);
        if (bad) ui_icon(x + (MEDIA_THUMB - 24) / 2, y + (MEDIA_THUMB - 24) / 2, UI_M, UI_ICON_WARNING, UI_MUTED);
        if (i == g->at) ui_ring(x, y, MEDIA_THUMB, MEDIA_THUMB);
    }
    ui_fill(0, UI_BOTTOM, UI_W, UI_H - UI_BOTTOM, UI_BG); // Over the row that goes on below
}

static int64_t grid_next(int64_t now)
{
    return !media_count() && media_listing() && now < since + VIEWER_PATIENCE ? since + VIEWER_PATIENCE : APP_IDLE;
}

// --- Choosing one for another tool ---

static void (*picked)(const char *path);

static void pick_open(int64_t now) { begin(&borrowed, now); }
static void pick_close(void) { media_close(); media_list(MEDIA_NONE); }

static enum app_action pick_key(enum handset_key key, int64_t now)
{
    (void)now;
    follow(&borrowed);
    if (key == HS_BACK || key == HS_LEFT_SOFT) return APP_BACK;
    if (key != HS_OK) return grid_key(&borrowed, key) ? APP_DRAW : APP_IGNORED;
    if (!media_count()) return APP_IGNORED;
    picked(path_of(&borrowed));
    return APP_BACK;
}

static void pick_draw(int64_t now)
{
    follow(&borrowed);
    grid_draw(&borrowed, now);
    ui_keys("Back", media_count() ? "Choose" : NULL, NULL);
}

// An app of its own, since Gallery itself may be open further down.
static const struct app pick_app = {
    .name = N_("Choose"), .open = pick_open, .close = pick_close, .key = pick_key, .draw = pick_draw, .next = grid_next
};

void media_pick(void (*then)(const char *path))
{
    picked = then;
    app_go(&pick_app);
}

// --- One picture ---

static enum { GRID, PICTURE, REMOVE } page, before; // Before is where the question came from
static bool single;                       // Another tool's. It has no neighbours
static struct media_part part;
static int64_t bars_until, asked;

static void bars(int64_t now) { bars_until = now + BARS_MS; }

static void look_at(const char *path, int64_t now)
{
    part = (struct media_part){ .zoom = 1, .w = UI_W, .h = UI_H };
    COPY(part.path, path);
    page = PICTURE;
    asked = now;
    bars(now);
}

// What is on the screen now, or NULL while the one before it still is.
static const struct media_view *seen(void)
{
    const struct media_view *v = media_view();
    return v->state == MEDIA_SHOWN && !strcmp(v->part.path, part.path) ? v : NULL;
}

static bool barred(int64_t now)
{
    return now < bars_until || media_view()->state != MEDIA_SHOWN || viewer_noting(now);
}

static void zoom_to(int zoom)
{
    const struct media_view *v = seen();
    if (!v) return;
    // The middle stays in the middle.
    part.x = (v->part.x + v->part.w / 2) * zoom / v->part.zoom - UI_W / 2;
    part.y = (v->part.y + v->part.h / 2) * zoom / v->part.zoom - UI_H / 2;
    if (part.x < 0) part.x = 0;
    if (part.y < 0) part.y = 0;
    part.zoom = zoom;
}

static bool closer(void) { const struct media_view *v = seen(); return v && v->closer && part.zoom < CLOSEST; }

static bool pan(int x, int y)
{
    const struct media_view *v = seen();
    if (!v || v->part.zoom != part.zoom || (v->part.turn & 3) != (part.turn & 3)) return false;
    // Keys may come faster than pictures, so they add to what was asked for last.
    part.x = viewer_within(viewer_within(part.x, v->width - v->part.w) + x, v->width - v->part.w);
    part.y = viewer_within(viewer_within(part.y, v->height - v->part.h) + y, v->height - v->part.h);
    bars_until = 0;
    return true;
}

static void removed(void)
{
    media_delete(chosen);
    *chosen = 0;                          // The next one takes its place
    follow(&own);
}

static enum app_action picture_key(enum handset_key key, int64_t now)
{
    static const int8_t way[][2] = { [HS_UP] = {0, -1}, [HS_DOWN] = {0, 1}, [HS_LEFT] = {-1, 0}, [HS_RIGHT] = {1, 0} };
    if (key == HS_BACK && part.zoom > 1) {
        part.zoom = 1;
        part.x = part.y = 0;
        bars(now);
        return APP_DRAW;
    }
    if (key == HS_BACK) {
        if (single) return APP_BACK;
        page = GRID;
        return APP_DRAW;
    }
    if (key >= HS_UP && key <= HS_RIGHT && part.zoom > 1)
        return pan(way[key][0] * UI_W / 3, way[key][1] * UI_H / 3) ? APP_DRAW : APP_IGNORED;
    bool hidden = !barred(now);
    bars(now);
    switch (key) {
    case HS_UP: case HS_DOWN: return APP_DRAW;
    case HS_LEFT: case HS_RIGHT:
        if (single || media_count() < 2) return APP_DRAW;
        grid_key(&own, key);
        look_at(chosen, now);
        if (hidden) bars_until = 0;
        return APP_DRAW;
    case HS_OK: case HS_HASH:
        if (closer()) zoom_to(part.zoom * 2);
        else if (key == HS_OK && part.zoom > 1) zoom_to(1);
        return APP_DRAW;
    case HS_STAR:
        if (part.zoom > 1) zoom_to(part.zoom / 2);
        return APP_DRAW;
    case HS_LEFT_SOFT:                    // A softkey that can't be read only shows itself
        if (hidden || !seen()) return APP_DRAW;
        part.turn = (part.turn + 1) & 3;
        part.zoom = 1;
        part.x = part.y = 0;
        return APP_DRAW;
    case HS_RIGHT_SOFT:
        if (hidden) return APP_DRAW;
        if (single) viewer_save(part.path);
        else before = PICTURE, page = REMOVE;
        return APP_DRAW;
    default: return APP_IGNORED;
    }
}

static void picture_draw(int64_t now)
{
    char title[24];
    media_show(&part);
    const struct media_view *v = media_view();
    if (single) ui_title(viewer_name(part.path));
    else {
        snprintf(title, sizeof title, T("%d of %d"), own.at + 1, media_count());
        ui_title(title);
    }
    bool bars = barred(now);
    if (v->state == MEDIA_SHOWN) ui_full(v->part.w, v->part.h, v->pixels, bars);
    else if (v->state != MEDIA_WAITING) viewer_problem(v->state, MEDIA_PICTURE);
    else if (now >= asked + VIEWER_PATIENCE) ui_empty(UI_ICON_GALLERY, "Opening", NULL);
    if (!bars) return;
    ui_keys(seen() ? "Turn" : NULL, closer() ? "Zoom in" : part.zoom > 1 ? "Zoom out" : NULL,
            !single ? "Delete" : viewer_save_label(part.path));
    viewer_note(now);
}

// --- The tool ---

static void open(int64_t now)
{
    begin(&own, now);
    page = GRID;
    single = false;
}

static void show(const char *path)
{
    page = PICTURE;
    single = true;
    look_at(path, since);
}

static void close(void)
{
    viewer_forget();
    media_close();
    if (!single) media_list(MEDIA_NONE);      // Otherwise it's that of Files
}

static enum app_action key(enum handset_key k, int64_t now)
{
    if (!single) follow(&own);
    if (!single && !media_count() && page != GRID) page = GRID;
    if (page == PICTURE) return picture_key(k, now);
    if (page == REMOVE) {
        if (k == HS_OK) removed();
        else if (k != HS_BACK && k != HS_LEFT_SOFT) return APP_IGNORED;
        page = media_count() ? before : GRID;
        if (page == PICTURE && k == HS_OK) look_at(chosen, now);
        bars(now);
        return APP_DRAW;
    }
    if (k == HS_BACK || k == HS_LEFT_SOFT) return APP_BACK;
    if (grid_key(&own, k)) return APP_DRAW;
    if (!media_count()) return APP_IGNORED;
    if (k == HS_OK) look_at(chosen, now);
    else if (k == HS_RIGHT_SOFT) before = GRID, page = REMOVE;
    else return APP_IGNORED;
    return APP_DRAW;
}

static void draw(int64_t now)
{
    if (!single) follow(&own);
    if (!single && !media_count() && page != GRID) page = GRID;
    if (page == PICTURE) {
        picture_draw(now);
        return;
    }
    if (page == REMOVE) {
        ui_confirm(UI_ICON_DELETE, "Delete this picture?", T("This can't be undone."));
        ui_keys("Back", "Delete", NULL);
        return;
    }
    grid_draw(&own, now);
    ui_keys("Back", media_count() ? "Open" : NULL, media_count() ? "Delete" : NULL);
}

static int64_t next(int64_t now)
{
    if (page == GRID) return grid_next(now);
    if (page != PICTURE) return APP_IDLE;
    int64_t due = viewer_next(now);
    if (now < bars_until && bars_until < due) due = bars_until;
    if (media_view()->state == MEDIA_WAITING && now < asked + VIEWER_PATIENCE && asked + VIEWER_PATIENCE < due)
        due = asked + VIEWER_PATIENCE;
    return due;
}

const struct app gallery_app = {
    .name = N_("Gallery"), .open = open, .close = close, .key = key, .draw = draw, .next = next, .show = show
};
