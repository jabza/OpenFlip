// The shell's side of playing. A process of its own reads the file, so that other files
// can be looked at meanwhile. It answers one question at a time: for more sound when less
// than a second and a half is waiting, and else for the next picture, which then waits
// until the sound has come that far.
#define _GNU_SOURCE
#include "play.h"
#include "line.h"
#include "sound.h"
#include <dirent.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

enum {
    ANSWER_MS = 15000, TRIES = 5, AGAIN_MS = 150,
    FIRST = SOUND_RATE / 5, CHUNK = SOUND_RATE / 2, AHEAD = SOUND_RATE * 3 / 2,
    HEAR_SLOT = 2,                        // The pictures have the other two
    SONG_MS = 10 * 60 * 1000, SONGS = 500, GAP_MS = 10000,
    REST_MS = 10 * 60 * 1000,             // A longer pause needs no process that waits
    SILENT_MS = 30000, LISTEN_MS = 1000   // A song that nobody hears pauses, and looks that often until then
};

static struct media_line line = { .fd = -1, .memory = -1 };
static enum { QUIET, LOOKING, GOING, HEARING, SEEING } busy;
static int tries;
static int64_t deadline, again;

static struct play_now now_plays = { .path = "", .title = "", .by = "" };
static char path[MEDIA_PATH], *title, *by;
static bool opened, halt, hush, others, dark, by_itself;
static bool across;
static int height = 320, cover;
static char **songs;
static int song_count, song_at;

static int64_t paused_at = -1, resume;    // Since when, and where it goes on after a long pause
static int64_t silent_at = -1;            // Since when a song isn't heard
static int64_t go_to = -1;                // Asked for, and not sent yet
static bool onward;
static int64_t base;                      // ms at the sound's count 0
static int64_t given;                     // Samples since then
static bool sound_over, sight_over, card; // Card says that the sound is the clock
static int64_t clock_at, clock_since;     // Else it's this one: ms, and when it was that. -1 while it stands
static int shown;                         // The slot on the screen
static bool next_here;                    // The other slot has a picture for later
static int64_t next_when, seen_when;
static int next_w, next_h;
static bool stale;                        // Paused, but the picture on the screen isn't of this place

static int64_t ticks(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

const struct play_now *play_now(void) { return &now_plays; }

static bool going(void) { return now_plays.state == PLAY_ON; }

int64_t play_position(void)
{
    if (go_to >= 0) return go_to;
    if (resume) return resume;
    if (card) return base + sound_heard() * 1000 / SOUND_RATE;
    return clock_at + (clock_since >= 0 ? ticks() - clock_since : 0);
}

static void clock_set_to(int64_t ms)
{
    clock_at = ms;
    clock_since = going() ? ticks() : -1;
}

// --- The songs of a folder ---

static void forget_songs(void)
{
    for (int i = 0; i < song_count; ++i) free(songs[i]);
    free(songs);
    songs = NULL;
    song_count = song_at = 0;
}

static int by_name(const void *a, const void *b) { return strverscmp(*(char *const *)a, *(char *const *)b); }

static void find_songs(void)
{
    char folder[MEDIA_PATH];
    snprintf(folder, sizeof folder, "%s", path);
    char *slash = strrchr(folder, '/');
    if (!slash) return;
    *slash = 0;
    DIR *dir = opendir(*folder ? folder : "/");
    songs = dir ? calloc(SONGS, sizeof *songs) : NULL;
    for (struct dirent *e; songs && song_count < SONGS && (e = readdir(dir));) {
        char *whole;
        if (*e->d_name == '.' || media_kind(e->d_name, NULL) != MEDIA_SOUND || asprintf(&whole, "%s/%s", folder, e->d_name) < 0) continue;
        if (strlen(whole) < sizeof path) songs[song_count++] = whole;
        else free(whole);
    }
    if (dir) closedir(dir);
    if (songs) qsort(songs, (size_t)song_count, sizeof *songs, by_name);
    for (int i = 0; i < song_count; ++i) if (!strcmp(songs[i], path)) song_at = i;
}

// --- What is wanted ---

static void hang_up(void)
{
    media_line_close(&line);
    busy = QUIET;
}

static void start(const char *file)
{
    hang_up();
    sound_drop();
    free(title);
    free(by);
    title = by = NULL;
    if (file != path) snprintf(path, sizeof path, "%s", file);
    now_plays = (struct play_now){ .state = PLAY_OPENING, .path = path, .title = "", .by = "", .place = song_at, .count = song_count };
    opened = sound_over = sight_over = card = next_here = stale = false;
    go_to = -1;
    base = given = tries = again = resume = 0;
    by_itself = false;
    seen_when = -1;
    shown = 0;
    clock_set_to(0);
}

void play_open(const char *file, bool with_others, int cover_most)
{
    if (strlen(file) >= sizeof path) return;
    cover = cover_most;
    forget_songs();
    if (file != path) snprintf(path, sizeof path, "%s", file);
    others = with_others;
    if (others) find_songs();
    halt = false;
    start(path);
}

void play_close(void)
{
    sound_close();
    media_line_forget(&line);
    busy = QUIET;
    forget_songs();
    start("");
    now_plays.state = PLAY_NOTHING;
}

static void hold(void)
{
    if (!opened || now_plays.state >= PLAY_OVER) return;
    int64_t here = play_position();
    bool stand = halt || hush;
    if (stand != (now_plays.state == PLAY_PAUSED)) {
        now_plays.state = stand ? PLAY_PAUSED : PLAY_ON;
        sound_hold(stand);
        clock_set_to(here);
    }
}

void play_pause(bool on)
{
    halt = on;
    if (!on && now_plays.state == PLAY_OVER) play_go(0);
    if (!on && !opened && now_plays.state == PLAY_PAUSED) {
        int64_t at = resume;
        start(path);
        resume = at;
    }
    hold();
}

void play_hush(bool on)
{
    if (hush == on) return;
    hush = on;
    hold();
}

void play_go(int64_t ms)
{
    if (!opened && now_plays.state == PLAY_PAUSED) resume = ms > 0 ? ms : 0;
    if (!opened || now_plays.state == PLAY_FAILED) return;
    if (now_plays.length && ms > now_plays.length) ms = now_plays.length;
    onward = ms > play_position();
    go_to = ms > 0 ? ms : 0;
    if (now_plays.state == PLAY_OVER) now_plays.state = PLAY_ON;
    hold();
}

bool play_next(int way)
{
    if (song_at + way < 0 || song_at + way >= song_count) return false;
    song_at += way;
    start(songs[song_at]);
    return true;
}

void play_fit(int most, bool lying)
{
    if (height == most && across == lying) return;
    height = most;
    across = lying;
    // The one that waits lies the old way. While it stands still, this one is drawn again.
    if (now_plays.film) play_go(play_position()), onward = true; // Close to it, not before it
}

bool play_busy(void) { return now_plays.state == PLAY_OPENING || now_plays.state == PLAY_ON; }

// --- Questions ---

static void fail(enum media_state why)
{
    // In a pocket the music goes on with the next song.
    if (by_itself && !opened && play_next(1)) {
        by_itself = true;
        return;
    }
    hang_up();
    sound_drop();
    now_plays.state = PLAY_FAILED;
    now_plays.trouble = why;
    now_plays.w = now_plays.h = 0;
}

static bool ask(struct media_ask *q, int beside, int as, int64_t now)
{
    q->zoom = 1;
    if (!q->w) q->w = q->h = 1;
    if (!media_line_ask(&line, q, beside)) return false;
    busy = as;
    deadline = now + ANSWER_MS;
    return true;
}

static void look(int64_t now)
{
    if (now < again) return;
    int file = media_line_file(path);
    struct media_ask q = { .what = MEDIA_LOOK, .slot = 0, .turn = across ? MEDIA_ACROSS : 0, .w = 240, .h = height, .room = cover };
    if (file >= 0 && media_line_open(&line, media_kind(path, NULL) == MEDIA_FILM) && ask(&q, file, LOOKING, now)) again = 0;
    else if (file < 0 || ++tries >= TRIES) fail(file < 0 ? MEDIA_MISSING : MEDIA_UNAVAILABLE);
    else hang_up(), again = now + AGAIN_MS;
    if (file >= 0) close(file);
}

static void looked(const struct media_answer *a)
{
    if (a->result != MEDIA_OK || a->form < MEDIA_AS_SOUND || a->form > MEDIA_AS_FILM) {
        fail(media_line_state(a->result));
        return;
    }
    const char *name = strrchr(path, '/') + 1;
    title = *a->title ? media_line_text(a->title, (int)strlen(a->title)) : strndup(name, (size_t)media_stem(name));
    by = media_line_text(a->by, (int)strlen(a->by));
    now_plays.title = title ? title : "";
    now_plays.by = by ? by : "";
    now_plays.sound = a->sound;
    now_plays.film = a->sight;
    now_plays.wide = a->width > a->height;
    now_plays.length = a->length > 0 ? a->length : 0;
    now_plays.song = others && !now_plays.film && song_count > 1 && now_plays.length < SONG_MS;
    bool fits = a->w > 0 && a->h > 0 && a->w <= 240 && a->h <= 320;
    now_plays.w = fits ? a->w : 0;
    now_plays.h = fits ? a->h : 0;
    now_plays.pixels = (const uint16_t *)(const void *)line.shared;
    opened = true;
    sight_over = !now_plays.film;
    sound_over = !now_plays.sound;
    card = now_plays.sound && sound_open();
    sound_hold(false);
    now_plays.state = PLAY_ON;
    clock_set_to(0);
    hold();
    if (resume) play_go(resume);
    resume = 0;
}

// Goes on by the clock, since there is no sound that it could follow.
static void without_sound(void)
{
    int64_t here = play_position();
    card = false;
    clock_set_to(here);
}

static void went(const struct media_answer *a)
{
    int64_t here = a->x > 0 ? a->x : 0;
    sound_drop();
    base = here;
    given = 0;
    sound_over = !now_plays.sound;
    sight_over = !now_plays.film;
    card = now_plays.sound;
    next_here = false;
    seen_when = -1;
    stale = now_plays.film;
    if (card) sound_hold(now_plays.state != PLAY_ON);
    clock_set_to(here);
}

static void heard(const struct media_answer *a)
{
    int n = a->text / 4;
    if (a->result != MEDIA_OK || n <= 0 || n > MEDIA_SLOT / 4) {
        sound_over = true;
        return;
    }
    static int16_t samples[MEDIA_SLOT / 2];
    int64_t due = base + given * 1000 / SOUND_RATE, gap = a->x - due;
    // A hole in the sound. What comes after it waits for its time, unless that's far away.
    if (given && gap > 200 && gap < GAP_MS) {
        memset(samples, 0, sizeof samples);
        for (int64_t quiet = gap * SOUND_RATE / 1000; quiet > 0 && sound_room() > n;) {
            int part = quiet < MEDIA_SLOT / 4 ? (int)quiet : MEDIA_SLOT / 4;
            if (part > sound_room() - n) part = sound_room() - n;
            sound_put(samples, part);
            given += part;
            quiet -= part;
        }
    } else if (!given || gap > 200 || gap < -200) base += gap;
    memcpy(samples, line.shared + HEAR_SLOT * MEDIA_SLOT, (size_t)n * 4);
    sound_put(samples, n);
    given += n;
}

static void saw(const struct media_answer *a)
{
    if (a->result != MEDIA_OK || a->w <= 0 || a->h <= 0 || a->w > 240 || a->h > 320) {
        sight_over = true;
        stale = false;
        return;
    }
    next_here = true;
    next_when = a->x;
    next_w = a->w;
    next_h = a->h;
}

// --- The loop ---

static bool turn_page(void)
{
    if (!next_here || (!stale && next_when > play_position())) return false;
    shown = !shown;
    next_here = stale = false;
    seen_when = next_when;
    now_plays.w = next_w;
    now_plays.h = next_h;
    now_plays.pixels = (const uint16_t *)(const void *)(line.shared + shown * MEDIA_SLOT);
    return true;
}

// What to ask for next, or QUIET if that has time
static int next_question(struct media_ask *q)
{
    int64_t waiting = card ? given - sound_heard() : 0;
    bool hear = card && !sound_over && waiting < AHEAD && sound_room() > CHUNK;
    bool see = now_plays.film && !sight_over && !next_here && !dark && (going() || stale);
    if (!opened || now_plays.state >= PLAY_OVER) return QUIET;
    if (go_to >= 0) {
        *q = (struct media_ask){ .what = MEDIA_GO, .x = (int32_t)go_to, .y = onward };
        return GOING;
    }
    if (hear && (!see || waiting < CHUNK)) {
        *q = (struct media_ask){ .what = MEDIA_HEAR, .slot = HEAR_SLOT, .room = given ? CHUNK : FIRST };
        return HEARING;
    }
    if (!see) return QUIET;
    int64_t at = play_position();
    if (at <= seen_when) at = seen_when + 1;
    *q = (struct media_ask){ .what = MEDIA_SEE, .slot = (uint8_t)!shown, .turn = across ? MEDIA_ACROSS : 0, .w = 240, .h = height, .x = (int32_t)at };
    return SEEING;
}

static void ask_next(int64_t now)
{
    struct media_ask q;
    int as = next_question(&q);
    if (as == QUIET) return;
    if (!ask(&q, -1, as, now)) fail(MEDIA_UNREADABLE);
    else if (as == GOING) card = false, clock_set_to(go_to), go_to = -1;
}

bool play_update(int64_t now, bool nobody_sees)
{
    dark = nobody_sees;
    struct media_answer a;
    bool changed = false;
    if (now_plays.state == PLAY_NOTHING || now_plays.state == PLAY_FAILED) return false;
    if (dark && now_plays.film && going()) play_pause(true);
    if (now_plays.state != PLAY_PAUSED) paused_at = -1;
    else if (paused_at < 0) paused_at = now;
    else if (opened && halt && now - paused_at >= REST_MS) {
        resume = play_position();
        opened = false;
        hang_up();
        sound_close();
    }
    for (int n; (n = media_line_hear(&line, &a));) {
        // Right after the call it was only the place that wasn't free yet.
        if (n < 0 && busy == LOOKING && ++tries < TRIES) {
            hang_up();
            again = now + AGAIN_MS;
            break;
        }
        int was = busy;
        busy = QUIET;
        if (n < 0) fail(MEDIA_UNREADABLE);
        else if (a.number != line.number) busy = was;
        else if (was == LOOKING) looked(&a);
        else if (was == GOING && go_to < 0) went(&a);
        else if (was == HEARING && go_to < 0) heard(&a);
        else if (was == SEEING && go_to < 0) saw(&a);
        changed |= was == LOOKING || was == GOING || n < 0;
        if (n < 0) return true;
    }
    if (busy != QUIET && now >= deadline) {
        fail(MEDIA_UNREADABLE);
        return true;
    }
    if (!opened) {
        if (now_plays.state == PLAY_PAUSED) return false;
        if (busy == QUIET) look(now);
        return changed || now_plays.state == PLAY_FAILED;
    }
    now_plays.silent = now_plays.sound && !sound_works();
    if (now_plays.silent && card && now_plays.film) without_sound();
    // Its clock stands still, and it would keep the phone awake until the battery is empty.
    if (!now_plays.silent || now_plays.film || !going()) silent_at = -1;
    else if (silent_at < 0) silent_at = now;
    else if (now - silent_at >= SILENT_MS) {
        play_pause(true);
        return true;
    }
    changed |= turn_page();
    bool quiet = !card || (sound_over && given <= sound_heard());
    if (quiet && card && !sight_over) without_sound();
    if (going() && quiet && sight_over && !next_here && go_to < 0 && busy == QUIET) {
        if (!now_plays.song || !play_next(1)) {
            now_plays.state = PLAY_OVER;
            clock_set_to(now_plays.length ? now_plays.length : play_position());
            card = false;
        } else by_itself = true;
        return true;
    }
    if (busy == QUIET) ask_next(now);
    return changed;
}

int play_wait(struct pollfd *peer, int timeout, int64_t now)
{
    struct media_ask q;
    int64_t due = INT64_MAX;
    *peer = (struct pollfd){ .fd = line.fd, .events = POLLIN };
    if (now_plays.state == PLAY_NOTHING || now_plays.state >= PLAY_OVER || (now_plays.state == PLAY_PAUSED && !opened)) return timeout;
    if (busy != QUIET) due = deadline;
    else if (!opened) due = again;
    else if (next_question(&q) != QUIET) due = now;
    if (opened && going()) {
        int64_t picture = next_here ? next_when - play_position() : INT32_MAX;
        // Until there's room for more sound, or the last of it was heard
        int64_t sound = !card ? sight_over ? 0 : INT32_MAX : (given - sound_heard() - (sound_over ? 0 : AHEAD)) * 1000 / SOUND_RATE + 5;
        if (busy != QUIET) sound = INT32_MAX;
        else if (now_plays.silent && sound < LISTEN_MS) sound = LISTEN_MS;
        if (picture < 0) picture = 0;
        if (sound < 0) sound = 0;
        if (now + picture < due) due = now + picture;
        if (now + sound < due) due = now + sound;
    }
    if (due == INT64_MAX) return timeout;
    int wait = due > now ? (int)(due - now) : 0;
    return timeout < 0 || wait < timeout ? wait : timeout;
}
