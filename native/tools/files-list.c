#include "files-tool.h"
#include "lang.h"
#include "media/play.h"
#include "platform.h"
#include "text.h"
#include "when.h"
#include <stdio.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum { COLUMNS = 3, TILE = 80, SPACE = (TILE - MEDIA_THUMB) / 2, PEEK = (UI_BOTTOM - UI_TOP) % TILE };

static const struct { enum media_kind kind; const char *name; } kinds[] = {
    { MEDIA_ALL, N_("All files") }, { MEDIA_PICTURE, N_("Pictures") }, { MEDIA_FILM, N_("Videos") }, { MEDIA_SOUND, N_("Audio") },
    { MEDIA_DOCUMENT, N_("Documents") }, { MEDIA_ARCHIVE, N_("Archives") }
};

const char *files_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

struct ui_row files_row(const char *name, const char *more)
{
    static char text[200], detail[120];
    size_t n = (size_t)media_stem(name);
    text_copy(text, n + 1 < sizeof text ? n + 1 : sizeof text, name);
    char *to = detail;
    if (name[n]) for (const char *s = name + n + 1; *s; ++s) *to++ = *s >= 'a' && *s <= 'z' ? (char)(*s - 32) : *s;
    snprintf(to, sizeof detail - (size_t)(to - detail), "%s%s", to > detail && *more ? ", " : "", more);
    return (struct ui_row){ .icon = UI_ICON_NONE, .text = text, .detail = *detail ? detail : " " };
}

// --- Rows ---

static enum media_kind kind(int i) { const struct media_file *f = media_file(i); return f ? f->kind : MEDIA_NONE; }
static bool picture(int i) { return kind(i) == MEDIA_PICTURE; }
static bool tiled(int i) { return picture(i) || kind(i) == MEDIA_FILM; }

// The first and the last of the tiles that follow each other around this one.
static int run_start(int i) { while (tiled(i - 1)) --i; return i; }
static int run_end(int i) { while (tiled(i + 1)) ++i; return i; }

static int row_start(int i) { return tiled(i) ? i - (i - run_start(i)) % COLUMNS : i; }
static int row_after(int start)           // Where the row after this one begins
{
    int n = 1;
    while (tiled(start) && n < COLUMNS && tiled(start + n)) ++n;
    return start + n;
}
static int row_height(int start) { return tiled(start) ? TILE : ui_list_step(2); }

// Up and Down keep the column, also past a row that has none.
static int in_row(int start, int column)
{
    int last = row_after(start) - 1;
    return start + column < last ? start + column : last;
}

void files_list_start(struct files_list *l, enum media_kind kind, int64_t now)
{
    *l = (struct files_list){ .kind = kind, .since = now, .fixed = l->fixed };
}

static void choose(struct files_list *l, int to)
{
    const struct media_file *f = media_file(to);
    l->at = to;
    COPY(l->chosen, f ? f->path : "");
}

int files_list_follow(struct files_list *l)
{
    if (media_listed() != l->kind) media_list(l->kind);
    int count = media_count(), at = l->at < count ? l->at : count - 1;
    if (!count) return 0;
    if (*l->chosen && strcmp(media_file(at)->path, l->chosen))
        for (int i = 0; i < count; ++i) if (!strcmp(media_file(i)->path, l->chosen)) { at = i; break; }
    choose(l, at);
    return count;
}

// --- Keys ---

static const char *name_of(int i) { return media_file(i)->name; }

static enum files_done kinds_key(struct files_list *l, enum handset_key key, int64_t now)
{
    if (ui_list_key(&l->kinds, key)) return FILES_MOVED;
    if (key == HS_OK || key == HS_RIGHT) files_list_start(l, kinds[l->kinds.selected].kind, now);
    else if (key != HS_BACK && key != HS_LEFT && key != HS_LEFT_SOFT) return FILES_NOTHING;
    l->choosing = false;
    return FILES_MOVED;
}

enum files_done files_list_key(struct files_list *l, enum handset_key key, int64_t now)
{
    if (l->choosing) return kinds_key(l, key, now);
    int count = files_list_follow(l), last = count - 1, to = l->at;
    if (key == HS_BACK || (key == HS_LEFT_SOFT && l->fixed)) return FILES_LEFT;
    if (key == HS_LEFT_SOFT) {
        l->choosing = true;
        l->kinds = (struct ui_list){ .count = COUNT(kinds) };
        while (l->kinds.selected < COUNT(kinds) - 1 && kinds[l->kinds.selected].kind != l->kind) ++l->kinds.selected;
        return FILES_MOVED;
    }
    if (!count) return key == HS_LEFT ? FILES_LEFT : FILES_NOTHING;
    if (key == HS_OK) return FILES_TAKEN;
    if (key == HS_UP || key == HS_DOWN) {
        int start = row_start(to), next = key == HS_DOWN ? row_after(start) : start - 1;
        to = in_row(next > last ? 0 : row_start(next < 0 ? last : next), l->column);
    } else if (key == HS_LEFT || key == HS_RIGHT) {
        // In a row of tiles they move along it. In all others they mean what they do in every list.
        if (!tiled(to)) return key == HS_LEFT ? FILES_LEFT : FILES_TAKEN;
        int start = run_start(to), end = run_end(to);
        bool whole = !start && end == last;
        to += key == HS_RIGHT ? 1 : -1;
        if (to < start) to = whole ? end : start;
        if (to > end) to = whole ? start : end;
        if (to == l->at) return FILES_NOTHING;
        l->column = (to - start) % COLUMNS;
    } else {
        struct ui_list names = { .count = count, .selected = to };
        if (!ui_list_jump(&names, key, true, name_of)) return FILES_NOTHING;
        to = names.selected;
    }
    choose(l, to);
    return FILES_MOVED;
}

bool files_list_picture(struct files_list *l, int way)
{
    int count = files_list_follow(l);
    for (int i = way ? 1 : 0; i < count; ++i) {
        int to = (l->at + (way ? way : 1) * i + count) % count;
        if (!picture(to)) continue;
        choose(l, to);
        l->column = (to - run_start(to)) % COLUMNS;
        return true;
    }
    return false;
}

void files_list_place(const struct files_list *l, int *number, int *of)
{
    *number = *of = 0;
    for (int i = 0, count = media_count(); i < count; ++i) {
        *of += picture(i);
        if (i == l->at) *number = *of;
    }
}

// --- Drawing ---

// The chosen row is in view, with a bit of those around it to show where the list goes.
static void scroll(struct files_list *l, int count)
{
    enum { HIGH = UI_BOTTOM - UI_TOP };
    int row = row_start(l->at), after = row_after(row);
    l->first = l->first >= count ? row : row_start(l->first);
    if (l->first >= row) l->first = row ? row_start(row - 1) : 0;
    for (;;) {
        int high = after < count ? PEEK : 0;
        for (int i = l->first; i <= row; i = row_after(i)) high += row_height(i);
        if (high <= HIGH || l->first == row) break;
        l->first = row_after(l->first);
    }
    while (l->first) {                    // No empty space at the end
        int before = row_start(l->first - 1), high = 0;
        for (int i = before; i < count && high <= HIGH; i = row_after(i)) high += row_height(i);
        if (high > HIGH) break;
        l->first = before;
    }
}

static void tile(int i, int x, int y, bool on)
{
    bool bad;
    const uint16_t *pixels = media_thumb(media_file(i)->path, &bad);
    if (pixels) ui_image(x, y, MEDIA_THUMB, MEDIA_THUMB, pixels);
    else ui_fill(x, y, MEDIA_THUMB, MEDIA_THUMB, UI_FIELD);
    if (bad) ui_icon(x + (MEDIA_THUMB - 24) / 2, y + (MEDIA_THUMB - 24) / 2, UI_M, UI_ICON_WARNING, UI_MUTED);
    else if (kind(i) == MEDIA_FILM) {     // In a corner, so that it leaves the picture alone
        ui_fill(x + 5, y + MEDIA_THUMB - 25, 20, 20, UI_BG);
        ui_icon(x + 7, y + MEDIA_THUMB - 23, UI_S, UI_ICON_PLAY, UI_INK);
    }
    if (on) ui_ring(x, y, MEDIA_THUMB, MEDIA_THUMB);
}

static struct ui_row name_row(const struct media_file *f, int64_t today)
{
    char more[48], when[24];
    bool large = f->size >= 1000000;
    const char *playing = files_playing();
    if (playing && !strcmp(playing, f->path)) return files_row(f->name, play_now()->state == PLAY_ON ? T("Playing") : T("Paused"));
    when_short(when, sizeof when, f->when, today);
    snprintf(more, sizeof more, "%s%s%d %s", when, *when ? ", " : "",
             (int)((f->size + (large ? 500000 : 999)) / (large ? 1000000 : 1000)), large ? "MB" : "KB");
    return files_row(f->name, more);
}

static void kind_row(int i, struct ui_row *out, void *ctx)
{
    const struct files_list *l = ctx;
    out->text = T(kinds[i].name);
    out->mark = kinds[i].kind == l->kind ? UI_CHOSEN : UI_NOT_CHOSEN;
}

void files_list_draw(struct files_list *l, int64_t now, const char *centre, const char *right)
{
    media_show(NULL);
    if (l->choosing) {
        ui_title(T("Show"));
        ui_list_draw(&l->kinds, 1, kind_row, l);
        ui_keys("Back", "Choose", NULL);
        return;
    }
    int count = files_list_follow(l), tiles = 0;
    bool only = l->kind == MEDIA_PICTURE;
    if (!l->fixed && l->kind != MEDIA_ALL) for (int i = 0; i < COUNT(kinds); ++i) if (kinds[i].kind == l->kind) ui_title(T(kinds[i].name));
    if (!count && !media_listing()) ui_empty(only ? UI_ICON_GALLERY : UI_ICON_FILES, only ? "No pictures" : "No files", NULL);
    else if (!count && now >= l->since + FILES_PATIENCE) ui_empty(only ? UI_ICON_GALLERY : UI_ICON_FILES, "Searching", NULL);
    if (count) {
        int step = ui_list_step(2), visible = (UI_BOTTOM - UI_TOP) / step, y = UI_TOP;
        scroll(l, count);
        for (int i = 0; i < count; ++i) tiles += tiled(i);
        bool bar = !tiles && count > visible; // Tiles take the whole width
        for (int i = l->first, next; i < count && y < UI_BOTTOM; i = next) {
            next = row_after(i);
            if (tiled(i)) for (int k = i; k < next; ++k) tile(k, (k - i) * TILE + SPACE, y + SPACE, k == l->at);
            else ui_list_row(y, 2, name_row(media_file(i), wall_clock(now)), i == l->at,
                             next < count && next != l->at && !tiled(next), bar);
            y += row_height(i);
        }
        if (bar) ui_scroll(UI_TOP, UI_BOTTOM, l->first, visible, count);
        ui_fill(0, UI_BOTTOM, UI_W, UI_H - UI_BOTTOM, UI_BG); // Over the row that goes on below
    }
    ui_keys(l->fixed ? "Back" : "Show", count ? centre : NULL, count ? right : NULL);
}

int64_t files_list_next(const struct files_list *l, int64_t now)
{
    return !media_count() && media_listing() && now < l->since + FILES_PATIENCE ? l->since + FILES_PATIENCE : APP_IDLE;
}
