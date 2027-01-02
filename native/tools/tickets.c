// Tickets: the PDF files on the phone with a code in them, and that code alone, as large as the screen is wide.
// A page drawn that wide leaves a ticket's code too small for a gate.
#include "files-tool.h"
#include "lang.h"
#include "os.h"
#include "platform.h"
#include "text.h"
#include "when.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

enum { FILES = 64, PAGES_TRIED = 4, LIT_MS = 5*60000, NO_CODE = -1, FAILED = -2 };

// The first page with a code of each file that was looked through, as that takes the phone a while.
static struct { uint32_t next; struct known { uint32_t file; int32_t page; } file[FILES]; } known;

static enum { LIST, CODE, REMOVE } page;
static struct ui_list list;
static int rows[FILES], unknown;          // places in the list of files. unknown is the next to look through, or -1
static char chosen[MEDIA_PATH];
static struct media_part part;
static int64_t since, lit_until;
static int first, good, way;              // pages. good is the last one that showed a code

// --- which files have one ---

static uint32_t mark(const struct media_file *f)
{
    uint32_t n = 2166136261u;
    for (const char *c = f->path; *c; ++c) n = (n ^ (uint8_t)*c) * 16777619u;
    n = (n ^ (uint32_t)f->size) * 16777619u;
    n = (n ^ (uint32_t)(f->when / 1000)) * 16777619u;
    return n ? n : 1;
}

static const struct known *known_of(uint32_t file)
{
    for (int i = 0; i < FILES; ++i) if (known.file[i].file == file) return &known.file[i];
    return NULL;
}

static void learn(uint32_t file, int has)
{
    known.file[known.next++ % FILES] = (struct known){ file, has };
    if (has != FAILED) store_save("tickets", &known, sizeof known);
}

static void follow(void)
{
    if (media_listed() != MEDIA_DOCUMENT) media_list(MEDIA_DOCUMENT);
    list.count = 0;
    unknown = -1;
    for (int i = 0; i < media_count() && list.count < FILES; ++i) {
        const struct media_file *f = media_file(i);
        const char *dot = strrchr(f->name, '.');
        if (!dot || strcasecmp(dot, ".pdf")) continue;
        const struct known *k = known_of(mark(f));
        if (!k && unknown < 0) unknown = i;
        if (!k || k->page < 0) continue;
        if (!strcmp(f->path, chosen)) list.selected = list.count;
        rows[list.count++] = i;
    }
    if (list.selected >= list.count) list.selected = list.count ? list.count - 1 : 0;
    COPY(chosen, list.count ? media_file(rows[list.selected])->path : "");
}

static void want(const char *path, int number)
{
    part = (struct media_part){ .page = number, .zoom = 1, .w = UI_W, .h = UI_BOTTOM - UI_TOP, .code = true };
    COPY(part.path, path);
}

// What was asked for, once it's there.
static const struct media_view *settled(void)
{
    const struct media_view *v = media_view();
    return v->busy || v->state == MEDIA_WAITING || !v->part.code || v->part.page != part.page || strcmp(v->part.path, part.path) ? NULL : v;
}

// One page further with the next file. True if it's known now.
static bool look(void)
{
    if (unknown < 0) {
        media_show(NULL);
        return false;
    }
    const struct media_file *f = media_file(unknown);
    if (strcmp(part.path, f->path)) want(f->path, 0);
    media_show(&part);
    const struct media_view *v = settled();
    if (!v || v->state == MEDIA_UNAVAILABLE) return false;
    if (v->state == MEDIA_SHOWN && !v->coded && part.page + 1 < v->pages && part.page + 1 < PAGES_TRIED) {
        ++part.page;
        media_show(&part);
        return false;
    }
    learn(mark(f), v->state != MEDIA_SHOWN ? FAILED : v->coded ? part.page : NO_CODE);
    return true;
}

static void row(int i, struct ui_row *out, void *ctx)
{
    static char when[24];
    const struct media_file *f = media_file(rows[i]);
    when_short(when, sizeof when, f->when, *(const int64_t *)ctx);
    out->text = f->name;
    out->detail = when;
}

static void list_draw(int64_t now)
{
    int64_t today = wall_clock(now);
    do follow(); while (look());
    if (list.count) ui_list_draw(&list, 2, row, &today);
    else if (media_view()->state == MEDIA_UNAVAILABLE) files_problem(MEDIA_UNAVAILABLE, false);
    else if (!media_listing() && unknown < 0) ui_empty(UI_ICON_TICKET, "No tickets", T("PDF tickets that are saved on the phone appear here."));
    else if (now >= since + FILES_PATIENCE) ui_empty(UI_ICON_TICKET, "Searching", NULL);
    ui_keys("Back", list.count ? "Open" : NULL, list.count ? "Delete" : NULL);
}

// --- one of them ---

static void go(int step)
{
    way = step;
    part.page += step;
}

static void code_draw(int64_t now)
{
    char title[32];
    media_show(&part);
    const struct media_view *v = settled();
    // A page without a code, such as the terms, is passed over. Behind the last one it's the last one again.
    while (v && v->state == MEDIA_SHOWN && !v->coded && part.page != good) {
        if (part.page + way < 0 || part.page + way >= v->pages) part.page = good;
        else go(way);
        media_show(&part);
        v = settled();
    }
    if (v && v->coded) good = part.page;
    v = media_view();
    bool there = v->state == MEDIA_SHOWN && v->coded && !strcmp(v->part.path, part.path);
    if (there && v->pages > 1) {
        snprintf(title, sizeof title, T("%d of %d"), v->part.page + 1, v->pages);
        ui_title(title);
    } else ui_title(files_name(part.path));
    if (there) ui_image(0, UI_TOP, v->part.w, v->part.h, v->pixels);
    else if (v->state > MEDIA_SHOWN) files_problem(v->state, false);
    else if (now >= since + FILES_PATIENCE) ui_empty(UI_ICON_TICKET, "Opening", NULL);
    ui_keys("Page", NULL, NULL);
}

static enum app_action code_key(enum handset_key k)
{
    const struct media_view *v = settled();
    bool fine = v && v->coded;
    switch (k) {
    case HS_BACK: page = LIST; return APP_DRAW;
    case HS_LEFT_SOFT: app_show("files", part.path); return APP_DRAW;
    case HS_LEFT: case HS_UP:
        if (!fine || part.page <= first) return APP_IGNORED;
        go(-1);
        return APP_DRAW;
    case HS_RIGHT: case HS_DOWN:
        if (!fine || part.page + 1 >= v->pages) return APP_IGNORED;
        go(1);
        return APP_DRAW;
    default: return APP_IGNORED;
    }
}

// --- the app ---

static void open(int64_t now)
{
    if (!known.next && store_load("tickets", &known, sizeof known) != sizeof known) memset(&known, 0, sizeof known);
    for (int i = 0; i < FILES; ++i) if (known.file[i].page == FAILED) known.file[i].file = 0;
    list = (struct ui_list){0};
    *chosen = *part.path = 0;
    page = LIST;
    since = now;
    media_list(MEDIA_DOCUMENT);
}

static void close(void)
{
    page = LIST;
    media_close();
}

static enum app_action key(enum handset_key k, int64_t now)
{
    lit_until = now + LIT_MS;
    if (page == CODE) return code_key(k);
    follow();
    if (page == REMOVE) {
        if (k == HS_OK) media_delete(chosen);
        else if (k != HS_BACK && k != HS_LEFT_SOFT) return APP_IGNORED;
        page = LIST;
        return APP_DRAW;
    }
    if (k == HS_BACK || k == HS_LEFT_SOFT || k == HS_LEFT) return APP_BACK;
    if (ui_list_key(&list, k)) {
        COPY(chosen, media_file(rows[list.selected])->path);
        return APP_DRAW;
    }
    if (!list.count) return APP_IGNORED;
    if (k == HS_OK || k == HS_RIGHT) {
        want(chosen, known_of(mark(media_file(rows[list.selected])))->page);
        first = good = part.page;
        since = now;
        page = CODE;
    } else if (k == HS_RIGHT_SOFT) page = REMOVE;
    else return APP_IGNORED;
    return APP_DRAW;
}

static void draw(int64_t now)
{
    if (page == CODE) code_draw(now);
    else if (page == REMOVE) {
        ui_confirm(UI_ICON_DELETE, "Delete this file?", files_name(chosen));
        ui_keys("Back", "Delete", NULL);
    } else list_draw(now);
}

static int64_t next(int64_t now)
{
    return media_view()->state != MEDIA_SHOWN && now < since + FILES_PATIENCE ? since + FILES_PATIENCE : APP_IDLE;
}

// A gate reads it best at full light, and the owner may stand in a queue.
static bool bright(int64_t now) { return page == CODE && media_view()->coded && now < lit_until; }

const struct app tickets_app = { .name = N_("Tickets"), .open = open, .close = close, .key = key, .draw = draw, .next = next, .bright = bright };
