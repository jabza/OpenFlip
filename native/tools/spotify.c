// Spotify: what plays, the owner's songs, playlists and podcasts, and a search.
// Up and Down choose, the centre key plays or opens. On the page of what plays,
// Left and Right go to the song before and after. The volume has its own keys.
// Setting it up is in spotify-setup.c.
#include "app.h"
#include "lang.h"
#include "media.h"
#include "os.h"
#include "settings.h"
#include "spotify-tool.h"
#include "text.h"
#include "ui.h"
#include "when.h"
#include <stdio.h>
#include <string.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum { LEVELS = 8, NOTE_MS = 2500, JUMP_MS = 15000, REPEAT_MS = 150, FIRST_MS = 300, STEP_MS = 120, SLOW_MS = 1500, END_MS = 5000, COVER_MAX = 160, STRIP_H = 52 };

static enum { LISTS, WORDS, PLAYER, MORE } page;
// The way to the list on the screen. The first one is the tool's own page.
static struct level { char list[SPOTIFY_LIST], title[SPOTIFY_NAME]; struct ui_list at; struct spotify_item item; } levels[LEVELS];
static int depth;
static struct ui_editor editor;
static char words[SPOTIFY_WORDS];
static struct spotify_item chosen;      // What More is about
static bool playing;                    // More came from the page of what plays
static struct ui_list options;
static const char *note;
static int64_t note_until;

static void say(const char *what, int64_t now)
{
    note = what;
    note_until = now + NOTE_MS;
}
static bool is_back(enum handset_key k) { return k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT; }
static struct level *level(void) { return &levels[depth]; }
static bool begins(const char *text, const char *with) { return !strncmp(text, with, strlen(with)); }

// --- lists ---

static const struct { const char *name; enum ui_icon icon; const char *list; } home[] = {
    { N_("Search"), UI_ICON_SEARCH, NULL }, { N_("Liked songs"), UI_ICON_STAR, SPOTIFY_LIKED },
    { N_("Playlists"), UI_ICON_LIST, SPOTIFY_PLAYLISTS }, { N_("Albums"), UI_ICON_GALLERY, SPOTIFY_ALBUMS },
    { N_("Podcasts"), UI_ICON_MIC, SPOTIFY_SHOWS }, { N_("Recently played"), UI_ICON_RECENTS, SPOTIFY_RECENT }
};
// After the best of every kind, the way to more of one.
static const struct { const char *name, *list; } kinds[] = {
    { N_("More songs"), "find-song" }, { N_("More artists"), "find-artist" }, { N_("More albums"), "find-album" },
    { N_("More playlists"), "find-playlist" }, { N_("More podcasts"), "find-show" }
};

static bool found(const struct level *l) { return begins(l->list, "find "); }

// Rows in front of a list's own.
enum head { HEAD_NONE, HEAD_PLAY, HEAD_SHUFFLE };
static int heads(const struct level *l)
{
    if (l->item.closed) return 2;
    return !strcmp(l->list, SPOTIFY_LIKED) || begins(l->list, "spotify:playlist:") || begins(l->list, "spotify:album:") || begins(l->list, "spotify:artist:");
}
static enum head head(const struct level *l, int row)
{
    if (row >= heads(l)) return HEAD_NONE;
    return row == 0 && (l->item.closed || begins(l->list, "spotify:artist:")) ? HEAD_PLAY : HEAD_SHUFFLE;
}

static void count(struct level *l)
{
    if (!depth) {
        // The row of what plays comes and goes above the chosen one.
        static bool strip;
        bool now = spotify_now()->state != SPOTIFY_NOTHING;
        if (now != strip) l->at.selected += now ? 1 : l->at.selected ? -1 : 0;
        strip = now;
        l->at.count = COUNT(home) + strip;
        return;
    }
    int n = l->item.closed ? 0 : spotify_count(l->list);
    l->at.count = n <= 0 && !l->item.closed ? 0 : n + heads(l) + (found(l) ? COUNT(kinds) : 0);
}

// The list's own row behind the selection, or -1.
static int place(const struct level *l)
{
    int i = l->at.selected - heads(l), n = l->item.closed ? 0 : spotify_count(l->list);
    return depth && i >= 0 && i < n ? i : -1;
}
static bool selected(struct spotify_item *out)
{
    int i = place(level());
    return i >= 0 && spotify_row(level()->list, i, out);
}

static void push(const char *list, const char *title, const struct spotify_item *item)
{
    // Only going round in circles leads so deep. The first page stays.
    if (depth == LEVELS - 1) memmove(levels + 1, levels + 2, sizeof *levels * (size_t)--depth);
    struct level *l = &levels[++depth];
    *l = (struct level){0};
    COPY(l->list, list);
    COPY(l->title, title);
    if (item) l->item = *item;
    if (!l->item.closed) spotify_count(list); // Asks for it
    page = LISTS;
}

static void play(const char *list, const struct spotify_item *item, int from)
{
    spotify_play(list, item, from);
    page = PLAYER;
}

static bool plays(enum spotify_kind kind) { return kind == SPOTIFY_SONG || kind == SPOTIFY_EPISODE; }
// Only these go on with their next song by themselves.
static bool follows(const char *list) { return !strcmp(list, SPOTIFY_LIKED) || begins(list, "spotify:"); }

static void search(void)
{
    ui_editor_open(&editor, words, sizeof words);
    page = WORDS;
}

static void open_home(int row)
{
    row -= spotify_now()->state != SPOTIFY_NOTHING;
    if (row < 0) page = PLAYER;
    else if (!home[row].list) search();
    else push(home[row].list, T(home[row].name), NULL);
}

static void choose(struct level *l)
{
    struct spotify_item item;
    int n = l->item.closed ? 0 : spotify_count(l->list), more = l->at.selected - heads(l) - n;
    if (!depth) open_home(l->at.selected);
    else if (head(l, l->at.selected)) {
        spotify_shuffle(head(l, l->at.selected) == HEAD_SHUFFLE);
        play(l->list, NULL, 0);
    } else if (found(l) && more >= 0) {
        char list[SPOTIFY_LIST];
        snprintf(list, sizeof list, "%s%s", kinds[more].list, l->list + 4);
        push(list, T(kinds[more].name), NULL);
    } else if (!selected(&item) || !*item.uri) return;
    else if (plays(item.kind)) play(follows(l->list) ? l->list : NULL, &item, place(l));
    else push(item.uri, item.name, &item);
}

// --- what can be done with a song, a list or what plays ---

static enum option { UP_NEXT, PLAY, SHUFFLE, QUEUE, SAVE, UNSAVE, SHUFFLED, REPEAT, ALBUM, ARTIST } offered[8];
static int offers;

static bool ours(const struct level *l)
{
    return !strcmp(l->list, SPOTIFY_LIKED) || !strcmp(l->list, SPOTIFY_ALBUMS) || !strcmp(l->list, SPOTIFY_SHOWS);
}

static void offer(void)
{
    const struct spotify_now *now = spotify_now();
    bool song = chosen.kind == SPOTIFY_SONG;
    offers = 0;
    if (playing) {
        offered[offers++] = UP_NEXT;
        if (song) offered[offers++] = now->saved ? UNSAVE : SAVE;
        if (song) offered[offers++] = SHUFFLED, offered[offers++] = REPEAT;
        if (*now->album_uri) offered[offers++] = ALBUM;
        if (*now->artist_uri) offered[offers++] = ARTIST;
    } else if (song) {
        offered[offers++] = QUEUE;
        offered[offers++] = ours(level()) ? UNSAVE : SAVE;
    } else if (chosen.kind != SPOTIFY_EPISODE) {
        if (chosen.kind != SPOTIFY_SHOW) {
            offered[offers++] = PLAY;
            if (chosen.kind != SPOTIFY_ARTIST) offered[offers++] = SHUFFLE;
        }
        // To remove a playlist of one's own would delete it at Spotify.
        if (chosen.kind == SPOTIFY_ALBUM || chosen.kind == SPOTIFY_SHOW) offered[offers++] = ours(level()) ? UNSAVE : SAVE;
    }
    options.count = offers;
}

static bool open_more(void)
{
    options = (struct ui_list){0};
    offer();
    if (offers) page = MORE;
    return offers;
}

static enum app_action option_key(enum handset_key k, int64_t now)
{
    const struct spotify_now *what = spotify_now();
    offer();
    if (ui_list_key(&options, k)) return APP_DRAW;
    if (is_back(k)) return page = playing ? PLAYER : LISTS, APP_DRAW;
    if ((k != HS_OK && k != HS_RIGHT) || !offers) return APP_IGNORED;
    switch (offered[options.selected]) {
    case UP_NEXT: push(SPOTIFY_NEXT, T("Up next"), NULL); return APP_DRAW;
    case PLAY: case SHUFFLE:
        spotify_shuffle(offered[options.selected] == SHUFFLE);
        play(chosen.uri, NULL, 0);
        return APP_DRAW;
    case QUEUE:
        spotify_queue(&chosen);
        say(N_("Comes after this song"), now);
        break;
    case SAVE: case UNSAVE: {
        bool save = offered[options.selected] == SAVE;
        spotify_save(&chosen, save);
        say(save ? N_("Added") : N_("Removed"), now);
        break;
    }
    case SHUFFLED: spotify_shuffle(!what->shuffle); return APP_DRAW;
    case REPEAT: spotify_set_repeat((what->repeat + 1) % 3); return APP_DRAW;
    case ALBUM: {
        struct spotify_item album = { .kind = chosen.kind == SPOTIFY_SONG ? SPOTIFY_ALBUM : SPOTIFY_SHOW };
        COPY(album.uri, what->album_uri);
        push(what->album_uri, what->album, &album);
        return APP_DRAW;
    }
    case ARTIST: {
        struct spotify_item artist = { .kind = SPOTIFY_ARTIST };
        COPY(artist.uri, what->artist_uri);
        push(what->artist_uri, what->item.by, &artist);
        return APP_DRAW;
    }
    }
    page = playing ? PLAYER : LISTS;
    return APP_DRAW;
}

// --- keys ---

static enum app_action list_key(enum handset_key k)
{
    struct level *l = level();
    count(l);
    if (is_back(k)) {
        if (!depth) return APP_BACK;
        if (found(l)) search();
        --depth;
    } else if (ui_list_key(&l->at, k)) {}
    else if (k == HS_RIGHT_SOFT && !depth) spotify_setup_account();
    else if (k == HS_RIGHT_SOFT) {
        playing = false;
        if (!selected(&chosen) || !*chosen.uri || !open_more()) return APP_IGNORED;
    } else if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    else if (!l->at.count && spotify_list_trouble(l->list)) spotify_again(l->list);
    else if (!l->at.count) return APP_IGNORED;
    else choose(l);
    return APP_DRAW;
}

static enum app_action words_key(enum handset_key k, int64_t now)
{
    enum ui_edit edit = ui_editor_key(&editor, k, now);
    if (edit == UI_EDIT_CANCEL) page = LISTS;
    if (edit == UI_EDIT_DONE && words[strspn(words, " ")]) {
        char list[SPOTIFY_LIST];
        snprintf(list, sizeof list, "find %s", words);
        push(list, words, NULL);
    }
    return edit == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
}

// A key that is held comes again after a quarter of a second, and then thirty times a second.
static struct { enum handset_key key; int64_t last, since, step; } hold;
static bool held(enum handset_key k, int64_t now, int within)
{
    bool same = k == hold.key && now - hold.last < within;
    if (!same) hold.since = now;
    hold.key = k;
    hold.last = now;
    return same;
}
// 15 seconds for a press. Held it takes longer steps after a moment, so that any
// length is through in about a quarter of a minute.
static void seek(enum handset_key k, int64_t now)
{
    int64_t whole = spotify_now()->item.length * 1000LL, jump = JUMP_MS, far = whole / 120;
    bool on = held(k, now, REPEAT_MS);
    if (on && now - hold.step < STEP_MS) return;
    hold.step = now;
    if (on && now - hold.since > SLOW_MS && far > jump) jump = far;
    int64_t to = spotify_position(now) + (k == HS_LEFT ? -jump : jump);
    // A key that is held too long stops before the end, and doesn't go on to the next one.
    spotify_seek(whole && to > whole - END_MS ? whole - END_MS : to);
}

static enum app_action player_key(enum handset_key k, int64_t now)
{
    const struct spotify_now *p = spotify_now();
    bool episode = p->item.kind == SPOTIFY_EPISODE;
    if (k == HS_BACK || k == HS_LEFT_SOFT) page = LISTS;
    else if (p->state == SPOTIFY_NOTHING) return APP_IGNORED;
    else if (k == HS_OK) spotify_pause(p->state != SPOTIFY_PAUSED);
    else if ((k == HS_LEFT || k == HS_RIGHT) && episode) seek(k, now);
    else if (k >= HS_DIGIT_0 && k <= HS_DIGIT_9 && p->seek) spotify_seek(p->item.length * 100LL * (k - HS_DIGIT_0));
    else if ((k == HS_LEFT || k == HS_RIGHT) && held(k, now, FIRST_MS)) return APP_IGNORED; // One press, one song
    else if (k == HS_LEFT && p->previous) spotify_skip(-1);
    else if (k == HS_RIGHT && p->next) spotify_skip(1);
    else if (k == HS_RIGHT_SOFT) {
        playing = true;
        chosen = p->item;
        open_more();
    } else return APP_IGNORED;
    return APP_DRAW;
}

static void open(int64_t now)
{
    (void)now;
    page = spotify_now()->state == SPOTIFY_PLAYS ? PLAYER : LISTS;
    depth = 0;
    levels->at = (struct ui_list){0};
    *words = 0;
    note = NULL;
    spotify_open(true);
    spotify_setup_start();
}

static void closed(void)
{
    spotify_setup_stop();
    spotify_open(false);
    media_close();
}

static enum app_action key(enum handset_key k, int64_t now)
{
    note = NULL;
    if (spotify_setup_shown()) return spotify_setup_key(k);
    switch (page) {
    case LISTS: return list_key(k);
    case WORDS: return words_key(k, now);
    case PLAYER: return player_key(k, now);
    case MORE: return option_key(k, now);
    }
    return APP_IGNORED;
}

// --- pictures ---

// The cover, and Spotify's sign until it's here.
static void draw_cover(int x, int y, int side)
{
    const struct spotify_now *p = spotify_now();
    if (*p->cover) {
        struct media_part part = { .zoom = 1, .w = side, .h = side };
        COPY(part.path, p->cover);
        media_show(&part);
        const struct media_view *v = media_view();
        if (v->state == MEDIA_SHOWN && !strcmp(v->part.path, p->cover) && v->part.w <= side && v->part.h <= side) {
            ui_image(x + (side - v->part.w) / 2, y + (side - v->part.h) / 2, v->part.w, v->part.h, v->pixels);
            return;
        }
    }
    ui_fill(x, y, side, side, UI_FIELD);
    if (side >= 60) ui_icon(x + (side - 36) / 2, y + (side - 36) / 2, UI_L, UI_ICON_SPOTIFY, UI_MUTED);
}

static void home_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = T(home[i].name);
    out->icon = home[i].icon;
}

// What plays comes first, with its cover. The rest are words.
static void draw_home(void)
{
    struct level *l = level();
    const struct spotify_now *p = spotify_now();
    count(l);
    int top = UI_TOP, strip = p->state != SPOTIFY_NOTHING;
    if (strip) {
        bool on = !l->at.selected;
        int text = UI_PAD + STRIP_H, w = UI_W - text - UI_PAD, body = ui_height(UI_BODY), small = ui_height(UI_SMALL);
        int y = top + (STRIP_H - body - small - 2) / 2;
        if (on) setting(SET_theme) == UI_MINIMAL ? ui_select(4, top + 1, UI_W - 8, STRIP_H - 2) : ui_select(0, top, UI_W, STRIP_H);
        draw_cover(UI_PAD, top + 5, STRIP_H - 10);
        ui_text(text, y, w, UI_LEFT, on ? UI_BOLD : UI_BODY, on ? UI_ON_SELECT : UI_INK, p->item.name);
        ui_text(text, y + body + 2, w, UI_LEFT, UI_SMALL, on ? UI_ON_SELECT : UI_MUTED, p->item.by);
        top += STRIP_H;
    }
    struct ui_list rows = { .count = COUNT(home), .selected = l->at.selected - strip, .first = l->at.first };
    ui_list_draw_in(&rows, 1, top, UI_BOTTOM, home_row, NULL);
    l->at.first = rows.first;
    ui_title("Spotify");
    ui_keys("Back", "Open", "Account");
}

static const char *how_many(enum spotify_kind kind, int n)
{
    static char text[32];
    (void)kind;
    snprintf(text, sizeof text, n == 1 ? T("1 song") : T("%d songs"), n);
    return text;
}

static const char *describe(const struct spotify_item *item, bool mixed)
{
    static const char *const names[] = { N_("Song"), N_("Episode"), N_("Album"), N_("Playlist"), N_("Artist"), N_("Podcast") };
    static char text[SPOTIFY_NAME + 40];
    if (item->kind == SPOTIFY_ARTIST) return T(names[item->kind]);
    if (mixed) {
        snprintf(text, sizeof text, "%s \u00b7 %s", T(names[item->kind]), item->by);
        return text;
    }
    if (item->kind == SPOTIFY_EPISODE) {
        char day[24];
        struct tm date = when_date(item->day);
        when_date_text(day, sizeof day, WHEN_SHORT, &date);
        snprintf(text, sizeof text, T("%s \u00b7 %d min"), day, (item->length + 59) / 60);
        return text;
    }
    if (item->kind != SPOTIFY_PLAYLIST || !item->length) return item->by;
    snprintf(text, sizeof text, "%s \u00b7 %s", item->by, how_many(item->kind, item->length));
    return text;
}

static void list_row(int i, struct ui_row *out, void *ctx)
{
    static struct spotify_item item;
    const struct level *l = ctx;
    enum head first = head(l, i);
    int n = l->item.closed ? 0 : spotify_count(l->list), at = i - heads(l);
    if (first) {
        bool shuffle = first == HEAD_SHUFFLE;
        out->icon = shuffle ? UI_ICON_SHUFFLE : UI_ICON_PLAY;
        out->text = shuffle ? T("Shuffle play") : T("Play");
        if (begins(l->list, "spotify:artist:")) out->detail = T("The best known songs");
        else if (!l->item.closed) out->detail = how_many(SPOTIFY_SONG, n);
    } else if (at >= n) {
        out->icon = UI_ICON_SEARCH;
        out->text = T(kinds[at - n].name);
    } else if (!spotify_row(l->list, at, &item)) out->text = "\u2026", out->dim = true;
    else if (!*item.name) out->text = T("Not available"), out->dim = true;
    else {
        const struct spotify_now *p = spotify_now();
        out->text = item.name;
        out->detail = describe(&item, found(l));
        if (p->state && !strcmp(p->item.uri, item.uri)) out->tag = p->state == SPOTIFY_PAUSED ? T("Paused") : T("Playing");
    }
}

static void draw_list(void)
{
    struct level *l = level();
    struct spotify_item item;
    count(l);
    ui_title(l->title);
    enum spotify_trouble trouble = l->item.closed ? SPOTIFY_FINE : spotify_list_trouble(l->list);
    if (l->item.closed) {
        int y = UI_TOP + 2 * (setting(SET_large_text) ? 43 : 37);
        ui_list_draw_in(&l->at, 1, UI_TOP, y, list_row, l);
        ui_para(UI_PAD, y + 12, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_MUTED, T("Spotify only shows here what's in your own playlists. The others play all the same."));
        ui_keys("Back", "Play", NULL);
    } else if (l->at.count) {
        ui_list_draw(&l->at, 2, list_row, l);
        bool one = selected(&item);
        ui_keys("Back", head(l, l->at.selected) || (one && plays(item.kind)) ? "Play" : "Open", one && item.kind != SPOTIFY_EPISODE ? "More" : NULL);
    } else if (trouble) {
        ui_empty(trouble == SPOTIFY_OFFLINE ? UI_ICON_WIFI : UI_ICON_WARNING, spotify_trouble_title(trouble), spotify_trouble_detail(trouble));
        ui_keys("Back", "Try again", NULL);
    } else {
        bool search = begins(l->list, "find");
        if (spotify_count(l->list) < 0) ui_empty(search ? UI_ICON_SEARCH : UI_ICON_SPOTIFY, search ? "Searching" : "Loading", NULL);
        else ui_empty(search ? UI_ICON_SEARCH : UI_ICON_SPOTIFY, search ? "Nothing found" : "Nothing here yet", NULL);
        ui_keys("Back", NULL, NULL);
    }
}

static void draw_player(int64_t now)
{
    const struct spotify_now *p = spotify_now();
    int small = ui_height(UI_SMALL), body = ui_height(UI_BODY), w = UI_W - 2*UI_PAD, y = UI_BOTTOM - 6 - small;
    char at[16], length[16];
    ui_title(*p->from ? p->from : T("Now playing"));
    if (p->state == SPOTIFY_NOTHING || p->elsewhere) {
        enum spotify_trouble trouble = spotify_trouble();
        if (p->elsewhere) ui_empty(UI_ICON_SPOTIFY, "Plays on another device", NULL);
        else if (trouble) ui_empty(UI_ICON_WARNING, spotify_trouble_title(trouble), spotify_trouble_detail(trouble));
        else ui_empty(UI_ICON_SPOTIFY, "Nothing plays", NULL);
        ui_keys("Back", p->elsewhere ? "Play here" : NULL, NULL);
        return;
    }
    int64_t position = spotify_position(now);
    when_length(at, sizeof at, (int)(position / 1000));
    when_length(length, sizeof length, p->item.length);
    ui_text(UI_PAD, y, w / 3, UI_LEFT, UI_SMALL, UI_MUTED, at);
    ui_text(UI_PAD + w / 3, y, w / 3, UI_CENTRE, UI_SMALL, UI_MUTED, "Spotify");
    ui_text(UI_PAD + w - w / 3, y, w / 3, UI_RIGHT, UI_SMALL, UI_MUTED, length);
    ui_bar(UI_PAD, y -= 16, w, 12, (int)(position / 1000), p->item.length > 0 ? p->item.length : 1);
    ui_text(UI_PAD, y -= small + 8, w, UI_CENTRE, UI_SMALL, UI_MUTED, p->item.by);
    ui_text(UI_PAD, y -= body + 2, w, UI_CENTRE, UI_BOLD, UI_INK, p->item.name);
    int room = y - 8 - (UI_TOP + 8), side = room > COVER_MAX ? COVER_MAX : room, x = (UI_W - side) / 2;
    draw_cover(x, UI_TOP + 8 + (room - side) / 2, side);
    // What is switched on
    int sign = UI_W - UI_PAD - 16, down = UI_TOP + 10;
    const struct { bool on; enum ui_icon icon; } signs[] = {
        { p->saved, UI_ICON_STAR }, { p->shuffle, UI_ICON_SHUFFLE }, { p->repeat, UI_ICON_RESTART }
    };
    for (int i = 0; i < COUNT(signs); ++i) if (signs[i].on) ui_icon(sign, down, UI_S, signs[i].icon, UI_MUTED), down += 24;
    ui_keys("Back", p->state == SPOTIFY_PAUSED ? "Play" : p->state == SPOTIFY_LOADING ? "Loading" : "Pause", "More");
}

static void option_row(int i, struct ui_row *out, void *ctx)
{
    static const char *const names[] = {
        [UP_NEXT] = N_("Up next"), [PLAY] = N_("Play"), [SHUFFLE] = N_("Shuffle play"), [QUEUE] = N_("Play after this song"),
        [SHUFFLED] = N_("Shuffle"), [REPEAT] = N_("Repeat"), [ALBUM] = N_("Go to the album"), [ARTIST] = N_("Go to the artist")
    };
    const struct spotify_now *p = spotify_now();
    bool song = chosen.kind == SPOTIFY_SONG;
    (void)ctx;
    switch (offered[i]) {
    case SAVE: out->text = song ? T("Add to liked songs") : T("Add to library"); break;
    case UNSAVE: out->text = song ? T("Remove from liked") : T("Remove from library"); break;
    case ALBUM: out->text = song ? T(names[ALBUM]) : T("Go to the podcast"); break;
    case SHUFFLED:
        out->text = T(names[SHUFFLED]);
        out->mark = p->shuffle ? UI_ON : UI_OFF;
        break;
    case REPEAT:
        out->text = T(names[REPEAT]);
        out->tag = p->repeat == SPOTIFY_ONCE ? T("Off|repeat") : p->repeat == SPOTIFY_ALL ? T("All|repeat") : T("This song");
        break;
    default: out->text = T(names[offered[i]]);
    }
}

static void draw(int64_t now)
{
    if (spotify_setup_shown()) {
        media_show(NULL);
        spotify_setup_draw();
        return;
    }
    if (page != PLAYER && (page != LISTS || depth)) media_show(NULL);
    switch (page) {
    case LISTS: depth ? draw_list() : draw_home(); break;
    case WORDS:
        ui_title(T("Search"));
        ui_editor_draw(&editor, UI_TOP + 12, 40);
        ui_editor_hint(&editor, UI_TOP + 60);
        ui_keys("Back", "Search", "Delete");
        break;
    case PLAYER: draw_player(now); break;
    case MORE:
        offer();
        ui_title(chosen.name);
        ui_list_draw(&options, 1, option_row, NULL);
        ui_keys("Back", "Choose", NULL);
        break;
    }
    if (note && now < note_until) ui_note(note);
}

static int64_t next(int64_t now)
{
    if (spotify_setup_shown()) return APP_IDLE;
    int64_t due = note && now < note_until ? note_until : APP_IDLE;
    if (page == WORDS) {
        if (ui_editor_tick(&editor, now)) return now;
        int64_t letter = ui_editor_due(&editor);
        return letter && letter < due ? letter : due;
    }
    if (page == PLAYER && spotify_now()->state == SPOTIFY_PLAYS) {
        int64_t second = now + 1000 - spotify_position(now) % 1000;
        if (second < due) due = second;
    }
    return due;
}

static bool typing(void) { return page == WORDS && !spotify_setup_shown() && ui_editor_holds(&editor); }

const struct app spotify_app = {
    .name = "Spotify", .open = open, .close = closed, .key = key, .draw = draw, .next = next, .typing = typing
};
