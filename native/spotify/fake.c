// Spotify without a network, for the PC and the browser. The artists, songs and
// playlists are made up. Nothing makes a sound.
#include "fake.h"
#include "platform.h"
#include "text.h"
#include "when.h"
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum { ANSWER_MS = 500, COVER_MS = 300, LISTS = 24 };

static const struct { const char *name, *by, *album; int seconds; } songs[] = {
    { "Slow Ferry", "Harbour Lights", "Salt and Tide", 214 }, { "Paper Lanterns", "Mira Okonkwo", "Evening Classes", 187 },
    { "North Window", "The Allotments", "Small Gardens", 241 }, { "Carry the Two", "Long Division", "Remainders", 176 },
    { "Blue Hour", "Mira Okonkwo", "Evening Classes", 259 }, { "Kettle Song", "The Allotments", "Small Gardens", 132 },
    { "Signal Box", "Harbour Lights", "Salt and Tide", 305 }, { "Everybody Waves", "Tin Parade", "Brass for Beginners", 198 },
    { "Half Past", "Long Division", "Remainders", 223 }, { "The Last Bus Home from Somewhere Far Away", "Tin Parade and the Night Choir", "Brass for Beginners", 342 },
    { "Winter Coat", "Mira Okonkwo", "Evening Classes", 201 }, { "Good Ladder", "The Allotments", "Small Gardens", 167 },
    { "Pier", "Harbour Lights", "Salt and Tide", 98 }, { "Square Roots", "Long Division", "Remainders", 254 }
};
static const struct { const char *name, *by; int count; } playlists[] = {
    { "On the way to work", "Alex", 42 }, { "Sunday cooking", "Alex", 87 }, { "Quiet evenings", "Alex", 31 }, { "Long drives", "Alex", 128 },
    { "Road trip 2026", "Sam", 64 }, { "Running", "Alex", 25 }, { "Folk for cold days", "Spotify", 0 }, { "New this week", "Spotify", 0 }
};
static const struct { const char *name, *by; int count; } albums[] = {
    { "Evening Classes", "Mira Okonkwo", 11 }, { "Salt and Tide", "Harbour Lights", 9 }, { "Small Gardens", "The Allotments", 12 },
    { "Remainders", "Long Division", 10 }, { "Brass for Beginners", "Tin Parade", 14 }
};
static const struct { const char *name, *by; } shows[] = {
    { "The Slow Lane", "Kettle Audio" }, { "Maps and Mistakes", "Field Notes" }, { "Half an Hour of History", "Lantern House" }
};
static const char *const episodes[] = {
    "Why lighthouses blink", "The town that moved", "A short history of queues", "How to fold a map", "Night trains, part two", "Night trains, part one"
};

static struct {
    bool changed, hushed, setting_up;
    int64_t now, cover_at;
    enum spotify_account account;
    enum spotify_trouble trouble;
    struct spotify_setup setup;
    struct spotify_now play;
    int64_t begun;          // When the song would have started, if it had played since
    int64_t held;           // Where it waits
    char list[SPOTIFY_LIST];
    int place;
    struct { char name[SPOTIFY_LIST]; int64_t due; bool here; enum spotify_trouble failed; } lists[LISTS];
    int list_count;
    char queued[SPOTIFY_NAME];
} f;

// --- what there is ---

static void song(int i, struct spotify_item *out)
{
    i %= COUNT(songs);
    *out = (struct spotify_item){ .kind = SPOTIFY_SONG, .length = songs[i].seconds };
    snprintf(out->uri, sizeof out->uri, "spotify:track:%d", i);
    COPY(out->name, songs[i].name);
    COPY(out->by, songs[i].by);
}
static void playlist(int i, struct spotify_item *out)
{
    *out = (struct spotify_item){ .kind = SPOTIFY_PLAYLIST, .length = playlists[i].count, .closed = !playlists[i].count };
    snprintf(out->uri, sizeof out->uri, "spotify:playlist:%d", i);
    COPY(out->name, playlists[i].name);
    COPY(out->by, playlists[i].by);
}
static void album(int i, struct spotify_item *out)
{
    *out = (struct spotify_item){ .kind = SPOTIFY_ALBUM, .length = albums[i].count };
    snprintf(out->uri, sizeof out->uri, "spotify:album:%d", i);
    COPY(out->name, albums[i].name);
    COPY(out->by, albums[i].by);
}
static void artist(int i, struct spotify_item *out)
{
    *out = (struct spotify_item){ .kind = SPOTIFY_ARTIST };
    snprintf(out->uri, sizeof out->uri, "spotify:artist:%d", i);
    COPY(out->name, albums[i].by);
}
static void show(int i, struct spotify_item *out)
{
    *out = (struct spotify_item){ .kind = SPOTIFY_SHOW };
    snprintf(out->uri, sizeof out->uri, "spotify:show:%d", i);
    COPY(out->name, shows[i].name);
    COPY(out->by, shows[i].by);
}
static void episode(int of, int i, struct spotify_item *out)
{
    *out = (struct spotify_item){ .kind = SPOTIFY_EPISODE, .length = 1500 + i * 437 % 1900, .day = when_today(wall_clock(f.now)) - 2 - i * 7 };
    snprintf(out->uri, sizeof out->uri, "spotify:episode:%d%d", of, i);
    COPY(out->name, episodes[i]);
    COPY(out->by, shows[of].name);
}
static int album_of(const char *name)
{
    for (int i = 0; i < COUNT(albums); ++i) if (!strcmp(albums[i].name, name)) return i;
    return 0;
}
static bool begins(const char *text, const char *with) { return !strncmp(text, with, strlen(with)); }

// How many rows a list has. With out, one of them.
static int look(const char *list, int i, struct spotify_item *out)
{
    const char *number = strrchr(list, ':'), *words = strchr(list, ' ');
    int n = number ? number[1] - '0' : 0, count = 0;
    struct spotify_item none;
    if (!out) out = &none, i = 0;
    if (!strcmp(list, SPOTIFY_LIKED)) count = 214, song(i * 5 + 1, out);
    else if (!strcmp(list, SPOTIFY_PLAYLISTS)) count = COUNT(playlists), playlist(i, out);
    else if (!strcmp(list, SPOTIFY_ALBUMS)) count = COUNT(albums), album(i, out);
    else if (!strcmp(list, SPOTIFY_SHOWS)) count = COUNT(shows), show(i, out);
    else if (!strcmp(list, SPOTIFY_RECENT)) count = 20, song(i * 3, out);
    else if (!strcmp(list, SPOTIFY_NEXT)) {
        count = f.play.state ? look(f.list, 0, NULL) - f.place - 1 : 0;
        if (count > 10) count = 10;
        if (count > 0) look(f.list, f.place + 1 + i, out);
        else count = 0;
    }
    else if (begins(list, "spotify:playlist:")) count = playlists[n].count, song(i * 3 + n, out);
    else if (begins(list, "spotify:album:")) {
        for (int s = 0; s < COUNT(songs); ++s) if (album_of(songs[s].album) == n && count++ == i) song(s, out);
    }
    else if (begins(list, "spotify:artist:")) count = 1, album(n, out);
    else if (begins(list, "spotify:show:")) count = COUNT(episodes), episode(n, i, out);
    else if (words && !strncmp(words + 1, "zzz", 3)) count = 0;
    else if (begins(list, "find-song ")) count = 20, song(i, out);
    else if (begins(list, "find-artist ")) count = COUNT(albums), artist(i, out);
    else if (begins(list, "find-album ")) count = COUNT(albums), album(i, out);
    else if (begins(list, "find-playlist ")) count = COUNT(playlists), playlist(i, out);
    else if (begins(list, "find-show ")) count = COUNT(shows), show(i, out);
    else if (begins(list, "find ")) {
        count = 8;
        if (i == 0) artist(0, out);
        else if (i < 4) song((i - 1) * 4, out);
        else if (i == 4) album(0, out);
        else if (i == 5) playlist(6, out);
        else if (i == 6) show(1, out);
        else song(10, out);
    }
    return count;
}

// --- lists ---

static int list_of(const char *name)
{
    int i = 0;
    while (i < f.list_count && strcmp(f.lists[i].name, name)) ++i;
    if (i < f.list_count) return i;
    if (i == LISTS) memmove(f.lists, f.lists + 1, sizeof *f.lists * (size_t)(i = --f.list_count));
    memset(&f.lists[i], 0, sizeof *f.lists);
    COPY(f.lists[i].name, name);
    f.lists[i].due = f.now + ANSWER_MS;
    ++f.list_count;
    return i;
}
int spotify_count(const char *list)
{
    int i = list_of(list);
    return !f.lists[i].here || f.lists[i].failed ? -1 : look(list, 0, NULL);
}
bool spotify_row(const char *list, int i, struct spotify_item *out)
{
    if (i < 0 || i >= spotify_count(list)) return false;
    look(list, i, out);
    return true;
}
enum spotify_trouble spotify_list_trouble(const char *list) { return f.lists[list_of(list)].failed; }
void spotify_again(const char *list)
{
    int i = list_of(list);
    f.lists[i].here = false;
    f.lists[i].failed = SPOTIFY_FINE;
    f.lists[i].due = f.now + ANSWER_MS;
}

// --- playing ---

const struct spotify_now *spotify_now(void) { return &f.play; }
static int64_t whole(void) { return f.play.item.length * 1000LL; }
int64_t spotify_position(int64_t now)
{
    int64_t at = f.play.state == SPOTIFY_PLAYS ? now - f.begun : f.held;
    return at > whole() ? whole() : at < 0 ? 0 : at;
}

static void begin(const struct spotify_item *item)
{
    struct spotify_now *p = &f.play;
    p->state = SPOTIFY_PLAYS;
    p->elsewhere = false;
    p->item = *item;
    p->saved = item->uri[strlen(item->uri) - 1] % 3 == 0;
    p->seek = true;
    p->next = f.place + 1 < look(f.list, 0, NULL);
    p->previous = true;
    *p->cover = 0;
    f.cover_at = f.now + COVER_MS;
    f.begun = f.now;
    bool tune = item->kind == SPOTIFY_SONG;
    int i = tune ? atoi(strrchr(item->uri, ':') + 1) % COUNT(songs) : 0;
    COPY(p->album, tune ? songs[i].album : item->by);
    snprintf(p->album_uri, sizeof p->album_uri, tune ? "spotify:album:%d" : "spotify:show:%d", tune ? album_of(songs[i].album) : 0);
    *p->artist_uri = 0;
    if (tune) snprintf(p->artist_uri, sizeof p->artist_uri, "spotify:artist:%d", album_of(songs[i].album));
}
static bool refused(void)
{
    if (f.trouble == SPOTIFY_FINE) return false;
    f.changed = true;
    return true;
}
void spotify_play(const char *list, const struct spotify_item *item, int place)
{
    struct spotify_item first;
    if (refused()) return;
    COPY(f.list, list ? list : "");
    f.place = place;
    if (!item && !look(f.list, 0, NULL)) song(3, &first);
    else if (!item) look(f.list, f.place, &first);
    begin(item ? item : &first);
    COPY(f.play.from, f.play.album);
    if (!strcmp(f.list, SPOTIFY_LIKED)) *f.play.from = 0;
    if (begins(f.list, "spotify:playlist:")) COPY(f.play.from, playlists[f.list[17] - '0'].name);
}
void spotify_pause(bool pause)
{
    if (f.play.state == SPOTIFY_NOTHING || refused() || pause == (f.play.state == SPOTIFY_PAUSED)) return;
    f.held = spotify_position(f.now);
    f.begun = f.now - f.held;
    f.play.state = pause ? SPOTIFY_PAUSED : SPOTIFY_PLAYS;
}
void spotify_skip(int way)
{
    int count = look(f.list, 0, NULL), to = f.place + way;
    struct spotify_item item = f.play.item;
    if (to < 0 || spotify_position(f.now) > 3000) to = way < 0 ? f.place : to;
    if (to < 0 || to >= count) return;
    f.place = to;
    look(f.list, to, &item);
    begin(&item);
}
void spotify_seek(int64_t ms)
{
    f.held = ms < 0 ? 0 : ms;
    f.begun = f.now - f.held;
}
void spotify_shuffle(bool on) { f.play.shuffle = on; }
void spotify_set_repeat(enum spotify_repeat repeat) { f.play.repeat = repeat; }
void spotify_queue(const struct spotify_item *item) { COPY(f.queued, item->name); }
void spotify_save(const struct spotify_item *item, bool save) { if (!strcmp(item->uri, f.play.item.uri)) f.play.saved = save; }
void spotify_hush(bool hush)
{
    if (hush == f.hushed) return;
    f.hushed = hush;
    if (hush ? f.play.state == SPOTIFY_PLAYS : f.play.state == SPOTIFY_PAUSED) spotify_pause(hush);
    f.changed = true;
}

// --- the account ---

void spotify_open(bool open) { (void)open; }
enum spotify_account spotify_account(void) { return f.account; }
enum spotify_trouble spotify_trouble(void) { return f.trouble; }
struct spotify_setup spotify_setup(void) { return f.setup; }
void spotify_setup_open(bool open) { f.setting_up = open; if (!open) f.setup.joined = false; }
void spotify_forget(void) { fake_spotify_empty(); }

// --- for the shell ---

bool spotify_update(int64_t now)
{
    bool changed = f.changed;
    f.now = now;
    f.changed = false;
    for (int i = 0; i < f.list_count; ++i) if (!f.lists[i].here && now >= f.lists[i].due) {
        f.lists[i].here = changed = true;
        f.lists[i].failed = f.trouble;
    }
    struct spotify_now *p = &f.play;
    if (f.cover_at && now >= f.cover_at) {
        f.cover_at = 0;
        snprintf(p->cover, sizeof p->cover, "/spotify/%s.jpg", p->album);
        changed = true;
    }
    if (p->state == SPOTIFY_PLAYS && spotify_position(now) >= whole()) {
        if (p->next) spotify_skip(1);
        else p->state = SPOTIFY_PAUSED, f.held = 0;
        changed = true;
    }
    return changed;
}
int spotify_wait(struct pollfd *peer, int timeout, int64_t now)
{
    *peer = (struct pollfd){ .fd = -1 };
    int64_t due = f.changed ? now : f.cover_at ? f.cover_at : INT64_MAX;
    for (int i = 0; i < f.list_count; ++i) if (!f.lists[i].here && f.lists[i].due < due) due = f.lists[i].due;
    if (f.play.state == SPOTIFY_PLAYS && f.begun + whole() < due) due = f.begun + whole();
    if (due == INT64_MAX) return timeout;
    int left = due > now ? (int)(due - now) : 0;
    return timeout < 0 || left < timeout ? left : timeout;
}

// --- for the tests ---

void fake_spotify_empty(void)
{
    int64_t now = f.now;
    memset(&f, 0, sizeof f);
    f.now = now;
    f.changed = true;
    f.account = SPOTIFY_NEW;
    f.setup = (struct spotify_setup){ .wifi = true, .percent = -1, .address = "192.168.1.20:8080", .code = "482913", .device = "OpenFlip" };
}
void fake_spotify_start(void)
{
    fake_spotify_empty();
    f.account = SPOTIFY_READY;
    for (int i = 0; i < SPOTIFY_STEPS; ++i) f.setup.done[i] = true;
}
void fake_spotify_trouble(enum spotify_trouble trouble)
{
    f.trouble = f.setup.trouble = trouble;
    f.changed = true;
}
void fake_spotify_setup(int step)
{
    f.setup.joined = true;
    for (int i = 0; i < SPOTIFY_STEPS; ++i) f.setup.done[i] = i < step;
    f.setup.percent = step == 1 ? 40 : -1;
    if (step == SPOTIFY_STEPS) f.account = SPOTIFY_READY;
    f.changed = true;
}
void fake_spotify_expire(void)
{
    f.account = SPOTIFY_SIGN_IN;
    f.setup.done[SPOTIFY_PERMIT] = false;
    f.changed = true;
}
bool fake_spotify_hushed(void) { return f.hushed; }
const char *fake_spotify_queued(void) { return f.queued; }
