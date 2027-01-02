// The shell's end of the line to openflip-media. It opens the file, hands over the
// open descriptor and gets pixels in shared memory. Nothing here waits: a file that
// takes too long or ends the process is one that can't be shown.
#define _GNU_SOURCE
#include "lang.h"
#include "line.h"
#include "media.h"
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "files.h"

enum {
    LOOK_MS = 30000, THUMB_MS = 10000, TAKE_MS = 120000,
    DARK_MS = 5000,                       // The process stays that long in the dark
    TRIES = 5, AGAIN_MS = 150,            // systemd needs a moment to release a place
    THUMBS = 24, THUMB_PIXELS = MEDIA_THUMB * MEDIA_THUMB, THUMB_SLOT = 2
};

static struct {
    struct media_line to;
    int tries;
    enum { QUIET, LOOKING, READING, TAKING } busy;
    bool answered;                        // At all, since it was connected
    int64_t deadline, again, dark;
    char path[MEDIA_PATH];                // The file that it has
} line = { .to = { .fd = -1, .memory = -1 } };

static struct media_part want;            // Asked for last
static bool wanted, asked;                // Asked says that the line has the newest
static struct media_view view;
static char *text, title[48];
static struct { bool wanted; int number, fd; enum media_state state; char name[256], path[MEDIA_PATH]; } take = { .fd = -1 };

static struct thumb { char path[MEDIA_PATH]; uint16_t *pixels; enum { ASKED, THERE, BAD } state; unsigned used; } *thumbs;
static unsigned uses, uses_seen, uses_before; // Only those asked for since then are still on the screen
static int fetching = -1;

static void hang_up(void)
{
    media_line_close(&line.to);
    line.busy = QUIET;
    line.answered = asked = false;
    *line.path = 0;
    fetching = -1;
}

static bool connected(int64_t now)
{
    if (line.to.fd >= 0) return true;
    if (now < line.again) return false;
    if (media_line_open(&line.to, false)) return true;
    hang_up();
    line.again = now + AGAIN_MS;
    ++line.tries;
    return false;
}

// --- what was asked for ---

static bool same_file(const struct media_part *a, const struct media_part *b) { return !strcmp(a->path, b->path); }
static bool same(const struct media_part *a, const struct media_part *b)
{
    return same_file(a, b) && a->page == b->page && a->zoom == b->zoom && a->turn == b->turn && a->x == b->x && a->y == b->y &&
        a->w == b->w && a->h == b->h && a->words == b->words && a->lines == b->lines && a->code == b->code && !strcmp(a->password, b->password);
}

static struct media_part shown_for;       // As it was asked, before x and y were moved

void media_show(const struct media_part *part)
{
    uses_before = uses_seen = uses;       // The small ones aren't in view any more
    if (!part) {
        if (wanted) view = (struct media_view){0};
        wanted = asked = false;
        return;
    }
    if (wanted && same(part, &want)) return;
    if (view.state > MEDIA_SHOWN && !same_file(part, &want)) view.state = MEDIA_WAITING;
    want = *part;
    wanted = true;
    asked = false;
    line.tries = 0;
    view.busy = !(view.state == MEDIA_SHOWN && same(part, &shown_for));
}

const struct media_view *media_view(void) { return &view; }

static void fail(enum media_state state)
{
    view = (struct media_view){ .state = state, .part = want, .asked = want.page, .title = "" };
    asked = true;
}

static void ask_view(int64_t now)
{
    int file = -1;
    if (strcmp(line.path, want.path) && (file = media_line_file(want.path)) < 0) {
        fail(MEDIA_MISSING);
        return;
    }
    // Never into the picture that is on the screen
    const uint8_t *seen = (const uint8_t *)view.pixels;
    struct media_ask ask = {
        .what = want.words ? MEDIA_TEXT : want.lines ? MEDIA_LINES_OF : want.code ? MEDIA_CODE : MEDIA_LOOK, .slot = want.words || want.lines ? THUMB_SLOT : seen == line.to.shared, .turn = (uint8_t)(want.turn & 3),
        .zoom = (uint8_t)want.zoom, .hint = (uint8_t)media_hint(want.path), .comma = *T(".|decimal point") == ',',
        .page = want.page, .x = want.x, .y = want.y, .w = want.w, .h = want.h
    };
    snprintf(ask.language, sizeof ask.language, "%s", lang_code());
    memcpy(ask.password, want.password, sizeof ask.password);
    bool sent = media_line_ask(&line.to, &ask, file);
    explicit_bzero(&ask, sizeof ask);
    if (file >= 0) close(file);
    if (!sent) {
        hang_up();
        line.again = now + AGAIN_MS;
        ++line.tries;
        return;
    }
    strcpy(line.path, want.path);
    line.busy = LOOKING;
    line.deadline = now + LOOK_MS;
    asked = true;
}

static void take_end(enum media_state state)
{
    if (take.fd >= 0) close(take.fd);
    take.fd = -1;
    take.state = state;
    take.wanted = false;
}

static void ask_take(int64_t now)
{
    int64_t room;
    take.fd = media_place(take.name, take.path, sizeof take.path, &room);
    if (room > 1LL << 40) room = 1LL << 40;
    struct media_ask ask = { .what = MEDIA_TAKE, .zoom = 1, .page = take.number, .w = 1, .h = 1, .room = (int32_t)(room / 1024) };
    if (take.fd < 0 || !media_line_ask(&line.to, &ask, take.fd)) {
        take_end(room <= 0 ? MEDIA_LARGE : MEDIA_UNREADABLE);
        return;
    }
    line.busy = TAKING;
    line.deadline = now + TAKE_MS;
}

void media_take(int number, const char *name)
{
    take_end(MEDIA_WAITING);
    take.wanted = true;
    take.number = number;
    snprintf(take.name, sizeof take.name, "%s", name);
}

enum media_state media_taken(const char **path)
{
    *path = take.path;
    return take.state;
}

static int next_thumb(void)
{
    int next = -1;
    for (int i = 0; thumbs && i < THUMBS; ++i)
        if (*thumbs[i].path && thumbs[i].state == ASKED && thumbs[i].used > uses_before &&
            (next < 0 || thumbs[i].used < thumbs[next].used)) next = i;
    return next;
}

static void ask_thumb(int next, int64_t now)
{
    int file = media_line_file(thumbs[next].path);
    struct media_ask ask = { .what = MEDIA_THUMB_OF, .slot = THUMB_SLOT, .zoom = 1, .w = MEDIA_THUMB, .h = MEDIA_THUMB };
    if (file < 0) {
        thumbs[next].state = BAD;
        return;
    }
    bool sent = media_line_ask(&line.to, &ask, file);
    close(file);
    if (!sent) {
        hang_up();
        line.again = now + AGAIN_MS;
        ++line.tries;
        return;
    }
    *line.path = 0;
    fetching = next;
    line.busy = READING;
    line.deadline = now + THUMB_MS;
}

// --- what came back ---

static void keep_title(const struct media_answer *a)
{
    char *clean = media_line_text(a->title, (int)strlen(a->title));
    snprintf(title, sizeof title, "%s", clean ? clean : "");
    free(clean);
}

static void got_view(const struct media_answer *a)
{
    enum media_state state = media_line_state(a->result);
    bool words = want.words || want.lines || a->form == MEDIA_AS_TEXT || a->form == MEDIA_AS_LIST;
    bool fits = a->pages > 0 && a->page >= 0 && a->page < a->pages && a->form <= MEDIA_AS_FILM && (a->form >= MEDIA_AS_SOUND || words ? a->text >= 0 && a->text <= MEDIA_SLOT : want.code && !a->text ? true :
        a->w > 0 && a->h > 0 && a->w <= want.w && a->h <= want.h && a->width >= a->w && a->height >= a->h &&
        a->x >= 0 && a->y >= 0 && a->x <= a->width - a->w && a->y <= a->height - a->h);
    if (state == MEDIA_SHOWN && !fits) state = MEDIA_UNREADABLE;
    if (state != MEDIA_SHOWN) {
        // A page that is damaged isn't the end of the others.
        int pages = view.state == MEDIA_SHOWN && same_file(&view.part, &want) ? view.pages : 0;
        fail(state);
        view.pages = pages;
        return;
    }
    const uint16_t *last = view.pixels;
    int page = want.page;
    want.page = a->page;                  // So that asking for what is shown isn't a new question
    shown_for = want;
    keep_title(a);
    view = (struct media_view){ .state = MEDIA_SHOWN, .form = (enum media_form)a->form, .part = want, .asked = page, .pages = a->pages,
                                .width = a->width, .height = a->height, .title = title, .closer = a->closer != 0, .pixels = last };
    if (a->form >= MEDIA_AS_SOUND) return;   // Somebody else plays it
    int slot = want.words || want.lines ? THUMB_SLOT : (const uint8_t *)last == line.to.shared;
    if (words) {
        free(text);
        text = media_line_text(line.to.shared + slot * MEDIA_SLOT, a->text);
        view.text = text ? text : "";
        return;
    }
    view.coded = want.code && a->text > 0;
    if (want.code && !view.coded) return;
    view.part.x = a->x;
    view.part.y = a->y;
    view.part.w = a->w;
    view.part.h = a->h;
    view.pixels = (const uint16_t *)(const void *)(line.to.shared + slot * MEDIA_SLOT);
}

static void got_thumb(const struct media_answer *a)
{
    struct thumb *t = &thumbs[fetching];
    bool fine = a->result == MEDIA_OK && a->w == MEDIA_THUMB && a->h == MEDIA_THUMB;
    if (fine && !t->pixels) t->pixels = malloc(THUMB_PIXELS * sizeof *t->pixels);
    if (fine && t->pixels) memcpy(t->pixels, line.to.shared + THUMB_SLOT * MEDIA_SLOT, THUMB_PIXELS * sizeof *t->pixels);
    t->state = fine && t->pixels ? THERE : BAD;
    fetching = -1;
}

// The process ended or takes too long. Right after the call it was only the place
// that wasn't free yet. Later it was the file, and the next one gets a new process.
static bool lost(int64_t now, bool late)
{
    bool again = !late && !line.answered && ++line.tries < TRIES, looking = line.busy == LOOKING;
    if (line.busy == TAKING) take_end(MEDIA_UNREADABLE);
    if (!again && fetching >= 0) thumbs[fetching].state = BAD;
    hang_up();
    line.again = now + AGAIN_MS;
    if (again) return false;
    line.tries = 0;
    if (looking) fail(MEDIA_UNREADABLE);
    return true;
}

static bool hear(int64_t now)
{
    struct media_answer a;
    bool changed = false;
    while (line.to.fd >= 0) {
        int n = media_line_hear(&line.to, &a);
        if (!n) break;
        if (n < 0) return lost(now, false) || changed;
        line.answered = true;
        line.tries = 0;
        if (a.number != line.to.number || line.busy == QUIET) continue; // For something that isn't wanted any more
        if (line.busy == LOOKING) {
            got_view(&a);
            changed = true;
        } else if (line.busy == TAKING) {
            if (take.fd >= 0) take_end(media_line_state(a.result));
            changed = true;
        } else {
            got_thumb(&a);
            changed = true;
        }
        line.busy = QUIET;
    }
    return changed;
}

// --- small pictures ---

const uint16_t *media_thumb(const char *path, bool *bad)
{
    *bad = false;
    if (strlen(path) >= MEDIA_PATH || (!thumbs && !(thumbs = calloc(THUMBS, sizeof *thumbs)))) return NULL;
    struct thumb *oldest = NULL;
    for (int i = 0; i < THUMBS; ++i) {
        struct thumb *t = &thumbs[i];
        if (!strcmp(t->path, path)) {
            t->used = ++uses;
            *bad = t->state == BAD;
            return t->state == THERE ? t->pixels : NULL;
        }
        if (i != fetching && (!oldest || t->used < oldest->used)) oldest = t;
    }
    strcpy(oldest->path, path);
    oldest->state = ASKED;
    oldest->used = ++uses;
    return NULL;
}

// --- the shell's loop ---

bool media_update(int64_t now, bool dark)
{
    bool changed = media_files_update();
    changed |= hear(now);
    if (line.to.fd >= 0 && line.busy != QUIET && now >= line.deadline) changed |= lost(now, true);
    if (!dark) line.dark = 0;
    else if (!line.dark) line.dark = now + DARK_MS;
    if (dark) {
        // The picture stays in the shared memory, so it's there when the light comes back.
        if (now >= line.dark && line.to.fd >= 0) hang_up(), asked = view.state == MEDIA_SHOWN && !view.busy;
        return changed;
    }
    if (uses != uses_seen) uses_before = uses_seen, uses_seen = uses;
    if (!wanted && line.busy == LOOKING) line.busy = QUIET; // It answers, but to nobody
    if (take.wanted && take.fd < 0 && wanted && asked && strcmp(line.path, want.path)) asked = false; // It has to have the archive
    bool look = wanted && !asked, out = take.wanted && take.fd < 0 && !look && line.busy == QUIET;
    if (take.wanted && !wanted) take_end(MEDIA_UNREADABLE);
    int small = look || out || line.busy != QUIET ? -1 : next_thumb();
    if (!look && !out && small < 0) return changed;
    if (!connected(now)) {
        if (line.tries < TRIES) return changed;
        line.tries = 0;
        if (look) fail(MEDIA_UNAVAILABLE);
        else if (out) take_end(MEDIA_UNAVAILABLE);
        else thumbs[small].state = BAD;
        return true;
    }
    // A look doesn't wait for the last one. Its answer comes with an old number.
    if (look) {
        fetching = -1;
        if (line.busy == TAKING) take_end(MEDIA_UNREADABLE);
        ask_view(now);
        changed |= view.state > MEDIA_SHOWN;
    } else if (out) ask_take(now), changed |= !take.wanted;
    else ask_thumb(small, now);
    view.busy = wanted && (!asked || line.busy == LOOKING);
    return changed;
}

// Something was asked for that the line doesn't have yet.
static bool behind(void)
{
    return (wanted && !asked) || (take.wanted && take.fd < 0) || uses != uses_seen || (line.busy == QUIET && next_thumb() >= 0);
}

int media_wait(struct pollfd *peers, int timeout, int64_t now)
{
    peers[0] = (struct pollfd){ .fd = line.to.fd, .events = POLLIN };
    peers[1] = (struct pollfd){ .fd = media_files_fd(), .events = POLLIN };
    int64_t due = INT64_MAX;
    if (line.to.fd >= 0 && line.busy != QUIET) due = line.deadline;
    if (line.to.fd >= 0 && line.dark && line.dark < due) due = line.dark;
    if (!line.dark && behind()) due = line.to.fd < 0 && line.again > now ? line.again : now;
    if (due == INT64_MAX) return timeout;
    int wait = due > now ? (int)(due - now) : 0;
    return timeout < 0 || wait < timeout ? wait : timeout;
}

void media_close(void)
{
    hang_up();
    take_end(MEDIA_WAITING);
    media_line_forget(&line.to);
    free(text);
    text = NULL;
    for (int i = 0; thumbs && i < THUMBS; ++i) free(thumbs[i].pixels);
    free(thumbs);
    thumbs = NULL;
    explicit_bzero(&want, sizeof want);
    explicit_bzero(&shown_for, sizeof shown_for);
    explicit_bzero(&view, sizeof view);
    wanted = asked = false;
    line.again = line.tries = 0;
}
