// The shell's end of the line to openflip-media. It opens the file, hands over the
// open descriptor and gets pixels in shared memory. Nothing here waits: a file that
// takes too long or ends the process is one that can't be shown.
#define _GNU_SOURCE
#include "lang.h"
#include "link.h"
#include "media.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include "files.h"

enum {
    LOOK_MS = 30000, THUMB_MS = 10000, TAKE_MS = 120000,
    DARK_MS = 5000,                       // The process stays that long in the dark
    TRIES = 5, AGAIN_MS = 150,            // systemd needs a moment to release a place
    THUMBS = 24, THUMB_PIXELS = MEDIA_THUMB * MEDIA_THUMB, THUMB_SLOT = 2
};

static struct {
    int fd, tries;
    uint32_t number;                      // Of the last question
    enum { QUIET, LOOKING, READING, TAKING } busy;
    bool answered;                        // At all, since it was connected
    int64_t deadline, again, dark;
    char path[MEDIA_PATH];                // The file that it has
} line = { .fd = -1 };
static int memory = -1;
static uint8_t *shared;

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
    if (line.fd >= 0) close(line.fd);
    line.fd = -1;
    line.busy = QUIET;
    line.answered = asked = false;
    *line.path = 0;
    fetching = -1;
}

static bool give(struct media_ask *ask, int beside)
{
    union { struct cmsghdr head; char room[CMSG_SPACE(sizeof(int))]; } extra = {0};
    struct iovec from = { ask, sizeof *ask };
    struct msghdr packet = { .msg_iov = &from, .msg_iovlen = 1 };
    if (beside >= 0) {
        packet.msg_control = &extra;
        packet.msg_controllen = sizeof extra;
        struct cmsghdr *c = CMSG_FIRSTHDR(&packet);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &beside, sizeof(int));
    }
    ask->number = ++line.number;
    return sendmsg(line.fd, &packet, MSG_NOSIGNAL | MSG_DONTWAIT) == (ssize_t)sizeof *ask;
}

// The other side can't make this smaller, which would end the shell at the next look.
static bool share(void)
{
    if (shared) return true;
    memory = memfd_create("openflip-media", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    void *at = MAP_FAILED;
    if (memory >= 0 && !ftruncate(memory, MEDIA_MEMORY) && !fcntl(memory, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL))
        at = mmap(NULL, MEDIA_MEMORY, PROT_READ, MAP_SHARED, memory, 0);
    if (at != MAP_FAILED) shared = at;
    else if (memory >= 0) close(memory), memory = -1;
    return shared;
}

static int call(void)
{
#ifdef OPENFLIP_PC
    // Without systemd the program is started here.
    const char *program = getenv("OPENFLIP_MEDIA");
    int ends[2];
    if (program && !socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, ends)) {
        pid_t child = fork();
        if (!child) {
            dup2(ends[1], STDIN_FILENO);
            execl(program, program, "--unconfined", NULL);
            _exit(127);
        }
        close(ends[1]);
        return ends[0];
    }
#endif
    struct sockaddr_un peer = { .sun_family = AF_UNIX, .sun_path = MEDIA_SOCKET };
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd >= 0 && !connect(fd, (struct sockaddr *)&peer, sizeof peer)) return fd;
    if (fd >= 0) close(fd);
    return -1;
}

static bool connected(int64_t now)
{
    if (line.fd >= 0) return true;
    if (now < line.again) return false;
    struct media_ask hello = { .what = MEDIA_HELLO };
    line.fd = share() ? call() : -1;
    if (line.fd >= 0 && give(&hello, memory)) return true;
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

static int open_file(const char *path)
{
    struct stat info;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY);
    if (fd < 0 || (!fstat(fd, &info) && S_ISREG(info.st_mode))) return fd;
    close(fd);
    return -1;
}

static void ask_view(int64_t now)
{
    int file = -1;
    if (strcmp(line.path, want.path) && (file = open_file(want.path)) < 0) {
        fail(MEDIA_MISSING);
        return;
    }
    // Never into the picture that is on the screen
    const uint8_t *seen = (const uint8_t *)view.pixels;
    struct media_ask ask = {
        .what = want.words ? MEDIA_TEXT : want.lines ? MEDIA_LINES_OF : want.code ? MEDIA_CODE : MEDIA_LOOK, .slot = want.words || want.lines ? THUMB_SLOT : seen == shared, .turn = (uint8_t)(want.turn & 3),
        .zoom = (uint8_t)want.zoom, .hint = (uint8_t)media_hint(want.path), .comma = *T(".|decimal point") == ',',
        .page = want.page, .x = want.x, .y = want.y, .w = want.w, .h = want.h
    };
    snprintf(ask.language, sizeof ask.language, "%s", lang_code());
    memcpy(ask.password, want.password, sizeof ask.password);
    bool sent = give(&ask, file);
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
    if (take.fd < 0 || !give(&ask, take.fd)) {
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
    int file = open_file(thumbs[next].path);
    struct media_ask ask = { .what = MEDIA_THUMB_OF, .slot = THUMB_SLOT, .zoom = 1, .w = MEDIA_THUMB, .h = MEDIA_THUMB };
    if (file < 0) {
        thumbs[next].state = BAD;
        return;
    }
    bool sent = give(&ask, file);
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

// The other side may have been taken over by a file, so its text is only letters
// once they have been looked at.
static void keep_text(const uint8_t *from, int size)
{
    char *to = malloc((size_t)size + 1);
    int n = 0;
    if (to) memcpy(to, from, (size_t)size); // First a copy, which can't change any more
    for (int i = 0; to && i < size;) {
        const uint8_t *c = (const uint8_t *)to + i;
        int bytes = *c < 0x80 ? 1 : *c >= 0xC2 && *c < 0xE0 ? 2 : *c >= 0xE0 && *c < 0xF0 ? 3 : *c >= 0xF0 && *c < 0xF5 ? 4 : 0;
        bool fine = bytes && i + bytes <= size && (bytes > 1 || *c == '\n' || *c == '\t' || (*c >= ' ' && *c != 0x7F));
        for (int k = 1; fine && k < bytes; ++k) fine = (c[k] & 0xC0) == 0x80;
        if (fine) memmove(to + n, c, (size_t)bytes), n += bytes;
        i += fine ? bytes : 1;
    }
    if (to) to[n] = 0;
    free(text);
    text = to;
}

static enum media_state state_of(int result)
{
    return result == MEDIA_OK ? MEDIA_SHOWN : result == MEDIA_LOCKED ? MEDIA_PASSWORD_NEEDED :
        result == MEDIA_TOO_LARGE ? MEDIA_LARGE : result == MEDIA_STRANGE ? MEDIA_UNKNOWN : MEDIA_UNREADABLE;
}

static void keep_title(const struct media_answer *a)
{
    char *kept = text;
    text = NULL;
    keep_text((const uint8_t *)a->title, (int)strnlen(a->title, sizeof a->title));
    snprintf(title, sizeof title, "%s", text ? text : "");
    free(text);
    text = kept;
}

static void got_view(const struct media_answer *a)
{
    enum media_state state = state_of(a->result);
    bool words = want.words || want.lines || a->form == MEDIA_AS_TEXT || a->form == MEDIA_AS_LIST;
    bool fits = a->pages > 0 && a->page >= 0 && a->page < a->pages && a->form <= MEDIA_AS_LIST && (words ? a->text >= 0 && a->text <= MEDIA_SLOT : want.code && !a->text ? true :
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
    int slot = want.words || want.lines ? THUMB_SLOT : (const uint8_t *)last == shared;
    if (words) {
        keep_text(shared + slot * MEDIA_SLOT, a->text);
        view.text = text ? text : "";
        return;
    }
    view.coded = want.code && a->text > 0;
    if (want.code && !view.coded) return;
    view.part.x = a->x;
    view.part.y = a->y;
    view.part.w = a->w;
    view.part.h = a->h;
    view.pixels = (const uint16_t *)(const void *)(shared + slot * MEDIA_SLOT);
}

static void got_thumb(const struct media_answer *a)
{
    struct thumb *t = &thumbs[fetching];
    bool fine = a->result == MEDIA_OK && a->w == MEDIA_THUMB && a->h == MEDIA_THUMB;
    if (fine && !t->pixels) t->pixels = malloc(THUMB_PIXELS * sizeof *t->pixels);
    if (fine && t->pixels) memcpy(t->pixels, shared + THUMB_SLOT * MEDIA_SLOT, THUMB_PIXELS * sizeof *t->pixels);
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
    while (line.fd >= 0) {
        ssize_t n = recv(line.fd, &a, sizeof a, MSG_DONTWAIT | MSG_TRUNC);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) break;
        if (n != (ssize_t)sizeof a) return lost(now, false) || changed;
        line.answered = true;
        line.tries = 0;
        if (a.number != line.number || line.busy == QUIET) continue; // For something that isn't wanted any more
        if (line.busy == LOOKING) {
            got_view(&a);
            changed = true;
        } else if (line.busy == TAKING) {
            if (take.fd >= 0) take_end(state_of(a.result));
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
    if (line.fd >= 0 && line.busy != QUIET && now >= line.deadline) changed |= lost(now, true);
    if (!dark) line.dark = 0;
    else if (!line.dark) line.dark = now + DARK_MS;
    if (dark) {
        // The picture stays in the shared memory, so it's there when the light comes back.
        if (now >= line.dark && line.fd >= 0) hang_up(), asked = view.state == MEDIA_SHOWN && !view.busy;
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
    peers[0] = (struct pollfd){ .fd = line.fd, .events = POLLIN };
    peers[1] = (struct pollfd){ .fd = media_files_fd(), .events = POLLIN };
    int64_t due = INT64_MAX;
    if (line.fd >= 0 && line.busy != QUIET) due = line.deadline;
    if (line.fd >= 0 && line.dark && line.dark < due) due = line.dark;
    if (!line.dark && behind()) due = line.fd < 0 && line.again > now ? line.again : now;
    if (due == INT64_MAX) return timeout;
    int wait = due > now ? (int)(due - now) : 0;
    return timeout < 0 || wait < timeout ? wait : timeout;
}

void media_close(void)
{
    hang_up();
    take_end(MEDIA_WAITING);
    if (shared) munmap(shared, MEDIA_MEMORY);
    if (memory >= 0) close(memory);
    shared = NULL;
    memory = -1;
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
