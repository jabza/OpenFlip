#include "files-tool.h"
#include "lang.h"
#include "text.h"
#include <stdio.h>

enum { BARS_MS = 2500, CLOSEST = 8 };

static struct files_list *among;          // NULL if it has no neighbours
static struct media_part part;
static int64_t bars_until, asked;

static void bars(int64_t now) { bars_until = now + BARS_MS; }

void files_picture_open(const char *path, struct files_list *list, int64_t now)
{
    among = list;
    part = (struct media_part){ .zoom = 1, .w = UI_W, .h = UI_H };
    COPY(part.path, path);
    asked = now;
    bars(now);
}

// What is on the screen now, or NULL while the one before it still is.
static const struct media_view *seen(void)
{
    const struct media_view *v = media_view();
    return v->state == MEDIA_SHOWN && !strcmp(v->part.path, part.path) ? v : NULL;
}

// A moment only. It mustn't turn the softkey into Back between two presses.
static bool opening(int64_t now) { return media_view()->state == MEDIA_WAITING && now < asked + FILES_PATIENCE; }

static bool barred(int64_t now)
{
    return now < bars_until || media_view()->state != MEDIA_SHOWN || files_noting(now);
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
    part.x = files_within(files_within(part.x, v->width - v->part.w) + x, v->width - v->part.w);
    part.y = files_within(files_within(part.y, v->height - v->part.h) + y, v->height - v->part.h);
    bars_until = 0;
    return true;
}

enum app_action files_picture_key(enum handset_key key, int64_t now)
{
    static const int8_t way[][2] = { [HS_UP] = {0, -1}, [HS_DOWN] = {0, 1}, [HS_LEFT] = {-1, 0}, [HS_RIGHT] = {1, 0} };
    if (key == HS_BACK && part.zoom > 1) {
        part.zoom = 1;
        part.x = part.y = 0;
        bars(now);
        return APP_DRAW;
    }
    if (key == HS_BACK) return APP_BACK;
    if (key >= HS_UP && key <= HS_RIGHT && part.zoom > 1)
        return pan(way[key][0] * UI_W / 3, way[key][1] * UI_H / 3) ? APP_DRAW : APP_IGNORED;
    bool hidden = !barred(now);
    bars(now);
    switch (key) {
    case HS_UP: case HS_DOWN: return APP_DRAW;
    case HS_LEFT: case HS_RIGHT:
        if (!among || !files_list_picture(among, key == HS_RIGHT ? 1 : -1)) return APP_DRAW;
        files_picture_open(among->chosen, among, now);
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
        if (hidden || opening(now)) return APP_DRAW;
        if (!seen()) return APP_BACK;
        part.turn = (part.turn + 1) & 3;
        part.zoom = 1;
        part.x = part.y = 0;
        return APP_DRAW;
    case HS_RIGHT_SOFT:
        if (!hidden) files_right_key(part.path);
        return APP_DRAW;
    default: return APP_IGNORED;
    }
}

void files_picture_draw(int64_t now)
{
    char title[24];
    media_show(&part);
    const struct media_view *v = media_view();
    int number = 0, of = 0;
    if (among) files_list_place(among, &number, &of);
    snprintf(title, sizeof title, T("%d of %d"), number, of);
    ui_title(of ? title : files_name(part.path));
    bool bars = barred(now);
    if (v->state == MEDIA_SHOWN) ui_full(v->part.w, v->part.h, v->pixels, bars);
    else if (v->state != MEDIA_WAITING) files_problem(v->state, true);
    else if (now >= asked + FILES_PATIENCE) ui_empty(UI_ICON_GALLERY, "Opening", NULL);
    if (!bars) return;
    ui_keys(seen() || opening(now) ? "Turn" : "Back", closer() ? "Zoom in" : part.zoom > 1 ? "Zoom out" : NULL,
            files_right(part.path));
    files_note(now);
}

int64_t files_picture_next(int64_t now)
{
    // A name can say what it likes.
    const struct media_view *v = seen();
    if (v && !v->busy && v->form != MEDIA_AS_PICTURE) {
        if (v->form >= MEDIA_AS_SOUND) files_to_player(part.path, false, now);
        else files_to_page(part.path, now);
        return now;
    }
    int64_t due = files_note_next(now);
    if (now < bars_until && bars_until < due) due = bars_until;
    if (media_view()->state == MEDIA_WAITING && now < asked + FILES_PATIENCE && asked + FILES_PATIENCE < due) due = asked + FILES_PATIENCE;
    return due;
}
