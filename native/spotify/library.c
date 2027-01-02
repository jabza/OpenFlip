// The lists: what the owner keeps on Spotify, what's in it, and searches. Each
// page comes from Spotify when somebody looks at it, and nothing of it is kept.
#define _GNU_SOURCE
#include "json.h"
#include "service.h"
#include "text.h"
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { FOUND = 200 };                   // Nobody presses down more often

static const struct { const char *list, *path, *inside; enum spotify_kind kind; } own[] = {
    { SPOTIFY_LIKED, "/me/tracks?limit=50&offset=%d", "track", SPOTIFY_SONG },
    { SPOTIFY_PLAYLISTS, "/me/playlists?limit=50&offset=%d", "", SPOTIFY_PLAYLIST },
    { SPOTIFY_ALBUMS, "/me/albums?limit=50&offset=%d", "album", SPOTIFY_ALBUM },
    { SPOTIFY_SHOWS, "/me/shows?limit=50&offset=%d", "show", SPOTIFY_SHOW },
    { SPOTIFY_RECENT, "/me/player/recently-played?limit=50", "track", SPOTIFY_SONG }
}, inside[] = {
    { "spotify:playlist:", "/playlists/%s/items?limit=50&offset=%d", "item", SPOTIFY_SONG },
    { "spotify:album:", "/albums/%s/tracks?limit=50&offset=%d", "", SPOTIFY_SONG },
    { "spotify:artist:", "/artists/%s/albums?include_groups=album,single&limit=10&offset=%d", "", SPOTIFY_ALBUM },
    { "spotify:show:", "/shows/%s/episodes?limit=50&offset=%d", "", SPOTIFY_EPISODE }
};
// How many of each the page with everything shows.
static const struct { const char *name, *plural; enum spotify_kind kind; int some; } kinds[] = {
    { "track", "tracks", SPOTIFY_SONG, 3 }, { "song", "tracks", SPOTIFY_SONG, 0 }, { "artist", "artists", SPOTIFY_ARTIST, 2 },
    { "album", "albums", SPOTIFY_ALBUM, 2 }, { "playlist", "playlists", SPOTIFY_PLAYLIST, 2 }, { "show", "shows", SPOTIFY_SHOW, 1 },
    { "episode", "episodes", SPOTIFY_EPISODE, 0 }
};
#define EACH(i, list) for (size_t i = 0; i < sizeof list / sizeof *list; ++i)

struct reading {
    void (*done)(const struct page *, void *);
    void *ctx;
    const char *inside;
    enum spotify_kind kind;
    int from;
    bool artist, find, all, recent;
    struct page page;
};

// --- one entry ---

// As 20261230. The shell counts days its own way.
static int day_of(const char *date)
{
    char text[16];
    int year, month, day;
    if (!json_text(date, text, sizeof text) || sscanf(text, "%4d-%2d-%2d", &year, &month, &day) != 3 || year < 1900) return 0;
    return year * 10000 + month * 100 + day;
}
static void read_item(const char *entry, enum spotify_kind kind, bool artist, struct spotify_item *out)
{
    // Something that isn't there any more keeps its place, so that the next ones keep theirs.
    *out = (struct spotify_item){ .kind = kind };
    if (!entry || *entry != '{') return;
    EACH(i, kinds) if (json_is(json_at(entry, "type"), kinds[i].name)) out->kind = kinds[i].kind;
    json_text(json_at(entry, "name"), out->name, sizeof out->name);
    json_text(json_at(entry, "uri"), out->uri, sizeof out->uri);
    for (const char *who = json_first(json_at(entry, "artists")); who; who = json_next(who)) {
        char name[SPOTIFY_NAME], all[SPOTIFY_NAME * 2 + 2];
        json_text(json_at(who, "name"), name, sizeof name);
        snprintf(all, sizeof all, "%s%s%s", out->by, *out->by && *name ? ", " : "", name);
        COPY(out->by, all);
    }
    switch (out->kind) {
    case SPOTIFY_EPISODE:
        json_text(json_at(entry, "show/name"), out->by, sizeof out->by);
        out->day = day_of(json_at(entry, "release_date"));
        // fall through
    case SPOTIFY_SONG: out->length = (int)((json_number(json_at(entry, "duration_ms"), 0) + 500) / 1000); break;
    case SPOTIFY_ALBUM:
        out->length = (int)json_number(json_at(entry, "total_tracks"), 0);
        // All are by the same one, who's above them already.
        if (artist) json_text(json_at(entry, "release_date"), out->by, 5);
        break;
    case SPOTIFY_PLAYLIST: {
        char owner[SPOTIFY_NAME];
        json_text(json_at(entry, "owner/display_name"), out->by, sizeof out->by);
        json_text(json_at(entry, "owner/id"), owner, sizeof owner);
        out->closed = strcmp(owner, web_user()) && !json_is(json_at(entry, "collaborative"), "true");
        out->length = (int)json_number(json_at(entry, "items/total"), json_number(json_at(entry, "tracks/total"), 0));
        break;
    }
    case SPOTIFY_SHOW:
        json_text(json_at(entry, "publisher"), out->by, sizeof out->by);
        out->length = (int)json_number(json_at(entry, "total_episodes"), 0);
        break;
    case SPOTIFY_ARTIST: break;
    }
}

static bool known(const struct page *page, const char *uri)
{
    for (int i = 0; i < page->count; ++i) if (!strcmp(page->items[i].uri, uri)) return true;
    return false;
}
static void add(struct reading *r, const char *entry, enum spotify_kind kind)
{
    struct page *page = &r->page;
    if (page->count == PAGE_ITEMS) return;
    struct spotify_item *item = &page->items[page->count];
    read_item(entry, kind, r->artist, item);
    // The best one comes again among its kind, and a song may have been heard twice.
    if ((r->find || r->recent) && (!*item->uri || known(page, item->uri))) return;
    ++page->count;
}

// --- a page ---

static void arrived(enum spotify_trouble trouble, int status, const char *body, void *ctx)
{
    struct reading *r = ctx;
    struct page *page = &r->page;
    (void)status;
    page->trouble = trouble;
    if (!trouble && !body) page->trouble = SPOTIFY_REFUSED;
    if (page->trouble) goto out;
    if (r->all) {
        add(r, json_first(json_at(body, "best_match/items")), SPOTIFY_SONG);
        EACH(i, kinds) {
            int most = page->count + kinds[i].some;
            char path[32];
            snprintf(path, sizeof path, "%s/items", kinds[i].plural);
            for (const char *e = kinds[i].some ? json_first(json_at(body, path)) : NULL; e && page->count < most; e = json_next(e)) add(r, e, kinds[i].kind);
        }
        page->total = page->count;
        goto out;
    }
    if (r->find) EACH(i, kinds) if (kinds[i].kind == r->kind && json_at(body, kinds[i].plural)) { body = json_at(body, kinds[i].plural); break; }
    for (const char *e = json_first(json_at(body, "items")); e; e = json_next(e)) {
        const char *what = json_at(e, r->inside);
        if (!what && !strcmp(r->inside, "item")) what = json_at(e, "track"); // Its older name
        add(r, what, r->kind);
    }
    int64_t total = json_number(json_at(body, "total"), r->from + page->count);
    if (r->recent || (!page->count && !r->find)) total = r->from + page->count;
    if (r->find && total > FOUND) total = FOUND;
    page->total = total < 0 ? 0 : total > 100000 ? 100000 : (int)total;
out:
    r->done(page, r->ctx);
    free(r);
}

static int at_once(sd_event_source *source, void *ctx)
{
    struct reading *r = ctx;
    sd_event_source_unref(source);
    r->done(&r->page, r->ctx);
    free(r);
    return 0;
}
static bool begins(const char *text, const char *with) { return !strncmp(text, with, strlen(with)); }
static bool search(struct reading *r, const char *list, char *path, size_t size)
{
    const char *words = strchr(list, ' ');
    if (!begins(list, "find") || !words || !words[1]) return false;
    char *safe = curl_easy_escape(NULL, words + 1, 0);
    r->find = true;
    r->all = list + 4 == words;
    if (r->all) snprintf(path, size, "/search?type=track,artist,album,playlist,show&limit=3&best_match=true&q=%s", safe);
    else EACH(i, kinds) {
        size_t n = strlen(kinds[i].name);
        if (list[4] != '-' || list + 5 + n != words || strncmp(list + 5, kinds[i].name, n)) continue;
        r->kind = kinds[i].kind;
        for (i = 0; kinds[i].kind != r->kind; ++i) {}
        snprintf(path, size, "/search?type=%s&limit=10&offset=%d&q=%s", kinds[i].name, r->from, safe);
        break;
    }
    curl_free(safe);
    return *path;
}

void library_read(const char *list, int from, void (*done)(const struct page *, void *), void *ctx)
{
    struct reading *r = calloc(1, sizeof *r);
    char path[512] = "";
    sd_event_source *source;
    if (!r) abort();
    *r = (struct reading){ .done = done, .ctx = ctx, .inside = "", .from = from, .artist = begins(list, "spotify:artist:"), .recent = !strcmp(list, SPOTIFY_RECENT) };
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
    EACH(i, own) if (!strcmp(list, own[i].list)) {
        r->inside = own[i].inside, r->kind = own[i].kind;
        snprintf(path, sizeof path, own[i].path, from);
    }
    EACH(i, inside) if (begins(list, inside[i].list)) {
        const char *id = list + strlen(inside[i].list);
        r->inside = inside[i].inside, r->kind = inside[i].kind;
        if (good_id(id)) snprintf(path, sizeof path, inside[i].path, id, from);
    }
#pragma GCC diagnostic pop
    if (*path || search(r, list, path, sizeof path)) {
        web_ask("GET", path, NULL, arrived, r);
        return;
    }
    if (strcmp(list, SPOTIFY_NEXT)) r->page.trouble = SPOTIFY_REFUSED;
    else r->page.total = r->page.count = player_next(r->page.items, PAGE_ITEMS);
    if (sd_event_add_defer(loop, &source, at_once, r) < 0) abort();
}
