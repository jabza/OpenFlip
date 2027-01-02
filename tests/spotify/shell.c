// Stands in for the shell: runs native/spotify/link.c against the real service, for
// tests/spotify/spotify.py. It does what each line of its input says, and answers
// some of them with a line of JSON.
#define _GNU_SOURCE
#include "json.h"
#include "settings.h"
#include "spotify.h"
#include "text.h"
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

int setting(enum setting s) { (void)s; return 0; }

static int64_t monotonic(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static void text(const char *name, const char *value)
{
    char quoted[512];
    json_quote(quoted, sizeof quoted, value);
    printf("\"%s\": %s, ", name, quoted);
}
static void item(const struct spotify_item *t)
{
    printf("{");
    text("uri", t->uri), text("name", t->name), text("by", t->by);
    printf("\"kind\": %d, \"closed\": %d, \"length\": %d, \"day\": %d}", t->kind, t->closed, t->length, t->day);
}
static void state(void)
{
    const struct spotify_now *n = spotify_now();
    struct spotify_setup s = spotify_setup();
    printf("{\"account\": %d, \"trouble\": %d, \"state\": %d, \"elsewhere\": %d, \"shuffle\": %d, \"saved\": %d, \"next\": %d, \"previous\": %d, \"seek\": %d, \"repeat\": %d, ",
           spotify_account(), spotify_trouble(), n->state, n->elsewhere, n->shuffle, n->saved, n->next, n->previous, n->seek, n->repeat);
    text("album", n->album), text("album_uri", n->album_uri), text("artist_uri", n->artist_uri), text("from", n->from), text("cover", n->cover);
    text("address", s.address), text("code", s.code), text("device", s.device);
    printf("\"wifi\": %d, \"joined\": %d, \"done\": [%d, %d, %d, %d], \"percent\": %d, \"setup_trouble\": %d, \"position\": %lld, \"item\": ",
           s.wifi, s.joined, s.done[0], s.done[1], s.done[2], s.done[3], s.percent, s.trouble, (long long)spotify_position(monotonic()));
    item(&n->item);
    printf("}\n");
}

// Each way it was since the last question, as the screen would have shown it, and a
// "<" whenever the time jumped back.
static char seen[64], last;
static void look(void)
{
    static int64_t was;
    int64_t at = spotify_position(monotonic());
    size_t n = strlen(seen);
    if (at < was - 1000 && n + 2 < sizeof seen) seen[n++] = '<';
    was = at;
    char now = (char)('0' + spotify_now()->state);
    if (now != last && n + 1 < sizeof seen) seen[n] = now;
    last = now;
}

static void obey(char *line)
{
    char *word[5] = {0};
    for (int i = 0; i < 5 && (word[i] = strsep(&line, "\t")); ++i) {}
    const char *what = word[0], *a = word[1] ? word[1] : "", *b = word[2] ? word[2] : "";
    struct spotify_item it = {0};
    int n = atoi(a);
#define IS(name) !strcmp(what, name)
    if (IS("state")) state();
    else if (IS("seen")) printf("\"%s\"\n", seen), memset(seen, 0, sizeof seen), last = 0;
    else if (IS("open")) spotify_open(n);
    else if (IS("setup")) spotify_setup_open(n);
    else if (IS("play")) {
        COPY(it.uri, b);
        COPY(it.name, "Picked");
        spotify_play(*a ? a : NULL, *b ? &it : NULL, word[3] ? atoi(word[3]) : 0);
    } else if (IS("pause")) spotify_pause(n);
    else if (IS("skip")) spotify_skip(n);
    else if (IS("seek")) spotify_seek(n);
    else if (IS("shuffle")) spotify_shuffle(n);
    else if (IS("repeat")) spotify_set_repeat((enum spotify_repeat)n);
    else if (IS("hush")) spotify_hush(n);
    else if (IS("forget")) spotify_forget();
    else if (IS("again")) spotify_again(a);
    else if (IS("queue")) COPY(it.uri, a), spotify_queue(&it);
    else if (IS("save")) COPY(it.uri, a), spotify_save(&it, atoi(b));
    else if (IS("count")) printf("{\"count\": %d, \"trouble\": %d}\n", spotify_count(a), spotify_list_trouble(a));
    else if (IS("row")) {
        if (spotify_row(a, atoi(b), &it)) item(&it);
        else printf("null");
        printf("\n");
    }
    fflush(stdout);
}

int main(void)
{
    char line[512];
    size_t size = 0;
    spotify_update(monotonic());
    for (;;) {
        struct pollfd p[2] = { { .fd = 0, .events = POLLIN } };
        int64_t now = monotonic();
        int wait = spotify_wait(&p[1], 1000, now);
        poll(p, 2, wait);
        spotify_update(monotonic());
        look();
        if (!p[0].revents) continue;
        ssize_t n = read(0, line + size, sizeof line - 1 - size);
        if (n <= 0) return 0;
        line[size += (size_t)n] = 0;
        for (char *end; (end = strchr(line, '\n'));) {
            *end = 0;
            obey(line);
            look();
            size -= (size_t)(end + 1 - line);
            memmove(line, end + 1, size + 1);
        }
    }
}
