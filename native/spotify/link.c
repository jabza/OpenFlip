// The shell's side of spotify.h. It asks the service over D-Bus and remembers what
// that said. The bus starts the service with the first question.
#define _GNU_SOURCE
#include "bus.h"
#include "spotify.h"
#include "text.h"
#include "when.h"
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>
#include <time.h>

#define DBUS "org.freedesktop.DBus"
#define DBUS_PATH "/org/freedesktop/DBus"
enum { RECONNECT = 5000, AGAIN = 5000, SHEETS = 12, SEEK_MS = 300, SOUGHT_MS = 1900, NEAR_MS = 3000 };

// Some rows of a list, as they came.
struct sheet {
    char list[SPOTIFY_LIST];
    int from, total, count;
    enum spotify_trouble trouble;
    bool asked, here, stale;
    unsigned used, number;  // Number: the question it waits for
    struct spotify_item *items;
};
static struct {
    sd_bus *bus;
    int64_t now, retry_at, opened_at;
    bool failed, more, changed, open, hush, hushed;
    enum spotify_account account;
    enum spotify_trouble trouble;
    struct spotify_setup setup;
    struct spotify_now play;
    bool chosen;            // Its item is what the owner picked. The service doesn't have it yet
    int64_t position, since; // Since 0: it stands still
    // Somebody seeks. The player hears of it once the key is up, and until it's there
    // the old place that it still tells doesn't count.
    int64_t seek_at, seek_until;
    int changes;            // Of what comes next
    unsigned clock, number;
    struct sheet sheets[SHEETS];
} l = { .setup = { .percent = -1 } };

static int64_t clock_now(clockid_t which)
{
    struct timespec t;
    clock_gettime(which, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

// --- asking ---

static void lost(enum spotify_trouble trouble)
{
    l.trouble = trouble;
    if (l.chosen) l.chosen = false, l.play = (struct spotify_now){0};
    l.changed = true;
}
static int answered(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    if (sd_bus_message_is_method_error(m, NULL)) lost(SPOTIFY_SILENT);
    return 0;
}
#define TELL(member, ...) do { \
        if (!l.bus || sd_bus_call_method_async(l.bus, NULL, SPOTIFY_BUS, SPOTIFY_BUS_PATH, SPOTIFY_BUS, member, answered, NULL, __VA_ARGS__) < 0) lost(SPOTIFY_SILENT); \
    } while (0)

// --- lists ---

static void drop(struct sheet *s)
{
    free(s->items);
    *s = (struct sheet){0};
}
static int on_list(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct sheet *s = NULL;
    for (int i = 0; i < SHEETS; ++i) if (l.sheets[i].asked && l.sheets[i].number == (uintptr_t)data) s = &l.sheets[i];
    if (!s) return 0;
    int total = 0, trouble = SPOTIFY_SILENT, n = 0, kind, closed, length, day;
    const char *uri, *name, *by;
    struct spotify_item *items = NULL;
    if (!sd_bus_message_is_method_error(m, NULL) && sd_bus_message_read(m, "ii", &total, &trouble) > 0 && sd_bus_message_enter_container(m, 'a', SPOTIFY_ROWS) > 0) {
        items = calloc((size_t)spotify_rows(s->list), sizeof *items);
        while (items && n < spotify_rows(s->list) && sd_bus_message_read(m, SPOTIFY_ROWS, &kind, &closed, &length, &day, &uri, &name, &by) > 0) {
            struct spotify_item *t = &items[n++];
            *t = (struct spotify_item){ .kind = (enum spotify_kind)kind, .closed = closed, .length = length };
            if (day) t->day = when_number(&(struct tm){ .tm_year = day / 10000 - 1900, .tm_mon = day / 100 % 100 - 1, .tm_mday = day % 100 });
            COPY(t->uri, uri);
            COPY(t->name, name);
            COPY(t->by, by);
        }
    }
    l.changed = true;
    s->asked = s->stale = false;
    // What's here already is better than a word about the connection.
    if (trouble && s->here && !s->trouble) return free(items), 0;
    free(s->items);
    s->items = items;
    s->total = total;
    s->trouble = (enum spotify_trouble)trouble;
    s->count = n;
    s->here = true;
    return 0;
}
static void ask(struct sheet *s)
{
    s->asked = true;
    s->number = ++l.number;
    if (l.bus && sd_bus_call_method_async(l.bus, NULL, SPOTIFY_BUS, SPOTIFY_BUS_PATH, SPOTIFY_BUS, "List", on_list, (void *)(uintptr_t)s->number, SPOTIFY_ASK_LIST, s->list, s->from) >= 0) return;
    s->asked = false;
    s->here = true;
    s->trouble = SPOTIFY_SILENT;
}
static struct sheet *sheet(const char *list, int from)
{
    struct sheet *oldest = l.sheets;
    for (int i = 0; i < SHEETS; ++i) {
        struct sheet *s = &l.sheets[i];
        if (s->used < oldest->used) oldest = s;
        if (s->from != from || strcmp(s->list, list)) continue;
        s->used = ++l.clock;
        if (s->stale && !s->asked) ask(s);
        return s;
    }
    drop(oldest);
    COPY(oldest->list, list);
    oldest->from = from;
    oldest->used = ++l.clock;
    ask(oldest);
    return oldest;
}
static void spoil(const char *list)
{
    for (int i = 0; i < SHEETS; ++i) if (!strcmp(l.sheets[i].list, list)) l.sheets[i].stale = true;
}

int spotify_count(const char *list)
{
    const struct sheet *s = sheet(list, 0);
    return s->here && !s->trouble ? s->total : -1;
}
bool spotify_row(const char *list, int i, struct spotify_item *out)
{
    int rows = spotify_rows(list), from = i / rows * rows;
    if (i < 0) return false;
    const struct sheet *s = sheet(list, from);
    if (!s->here || s->trouble || i - from >= s->count) return false;
    *out = s->items[i - from];
    return true;
}
enum spotify_trouble spotify_list_trouble(const char *list)
{
    const struct sheet *s = sheet(list, 0);
    return s->here ? s->trouble : SPOTIFY_FINE;
}
void spotify_again(const char *list)
{
    for (int i = 0; i < SHEETS; ++i) if (!strcmp(l.sheets[i].list, list)) drop(&l.sheets[i]);
    sheet(list, 0);
}

// --- what the service says ---

static void stand(int64_t ms);
static int on_now(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    int state, elsewhere, shuffle, saved, next, previous, seek, repeat, kind, length, changes;
    const char *uri, *name, *by, *album, *album_uri, *artist_uri, *from, *cover;
    int64_t position, since;
    if (sd_bus_message_read(m, SPOTIFY_NOW, &state, &elsewhere, &shuffle, &saved, &next, &previous, &seek, &repeat, &kind, &length, &uri, &name, &by,
                            &album, &album_uri, &artist_uri, &from, &cover, &position, &since, &changes) <= 0) return 0;
    l.changed = true;
    struct spotify_now n = { .state = (enum spotify_playing)state, .elsewhere = elsewhere, .shuffle = shuffle, .saved = saved, .next = next, .previous = previous,
                             .seek = seek, .repeat = (enum spotify_repeat)repeat, .item = { .kind = (enum spotify_kind)kind, .length = length } };
    COPY(n.item.uri, uri);
    COPY(n.item.name, name);
    COPY(n.item.by, by);
    COPY(n.album, album);
    COPY(n.album_uri, album_uri);
    COPY(n.artist_uri, artist_uri);
    COPY(n.from, from);
    COPY(n.cover, cover);
    if (l.chosen && state == SPOTIFY_LOADING) return 0;
    l.chosen = false;
    if (changes != l.changes) spoil(SPOTIFY_NEXT);
    l.changes = changes;
    if (strcmp(n.item.uri, l.play.item.uri)) spoil(SPOTIFY_RECENT), l.seek_at = l.seek_until = 0;
    int64_t at = spotify_position(l.now);
    l.play = n;
    l.position = position;
    // Both clocks go on alike while music plays.
    l.since = since ? since - clock_now(CLOCK_BOOTTIME) + clock_now(CLOCK_MONOTONIC) : 0;
    if (!l.seek_at && llabs(spotify_position(l.now) - at) < NEAR_MS) l.seek_until = 0;
    if (l.seek_at || l.now < l.seek_until) stand(at);
    return 0;
}
static int on_account(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    int account, trouble, wifi, joined, done[SPOTIFY_STEPS], percent, setup_trouble;
    const char *address, *code, *device;
    if (sd_bus_message_read(m, SPOTIFY_ACCOUNT, &account, &trouble, &wifi, &joined, &done[0], &done[1], &done[2], &done[3], &percent, &setup_trouble, &address, &code, &device) <= 0) return 0;
    l.changed = true;
    l.account = (enum spotify_account)account;
    l.trouble = (enum spotify_trouble)trouble;
    l.setup = (struct spotify_setup){ .wifi = wifi, .joined = joined, .percent = percent, .trouble = (enum spotify_trouble)setup_trouble };
    for (int i = 0; i < SPOTIFY_STEPS; ++i) l.setup.done[i] = done[i];
    COPY(l.setup.address, address);
    COPY(l.setup.code, code);
    COPY(l.setup.device, device);
    return 0;
}
// It ends by itself when it has nothing to do. Else it failed, and is started once more.
static int on_owner(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *name, *old, *new;
    if (sd_bus_message_read(m, "sss", &name, &old, &new) <= 0 || *new) return 0;
    l.changed = true;
    l.play = (struct spotify_now){0};
    l.chosen = l.hushed = false;
    for (int i = 0; i < SHEETS; ++i) if (l.sheets[i].asked) drop(&l.sheets[i]);
    if (l.open && l.now > l.opened_at + AGAIN) spotify_open(true);
    return 0;
}
static int installed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    if (sd_bus_message_is_method_error(m, NULL)) l.failed = true;
    return 0;
}
static int nothing(sd_bus_message *m, void *data, sd_bus_error *error) { return (void)m, (void)data, (void)error, 0; }

static bool connect(void)
{
#define FROM(name, path, member) "type='signal',sender='" name "',interface='" name "',path='" path "',member='" member "'"
    static const struct { const char *match; sd_bus_message_handler_t handler; } matches[] = {
        { FROM(SPOTIFY_BUS, SPOTIFY_BUS_PATH, "Now"), on_now }, { FROM(SPOTIFY_BUS, SPOTIFY_BUS_PATH, "Account"), on_account },
        { FROM(DBUS, DBUS_PATH, "NameOwnerChanged") ",arg0='" SPOTIFY_BUS "'", on_owner },
    };
    sd_bus_message *get = NULL;
    if (sd_bus_open_system(&l.bus) < 0 || sd_bus_set_method_call_timeout(l.bus, 60000000) < 0) return false;
    for (size_t i = 0; i < sizeof matches / sizeof *matches; ++i)
        if (sd_bus_add_match_async(l.bus, NULL, matches[i].match, matches[i].handler, installed, NULL) < 0) return false;
    // If it's there already, music may be playing. If not, it isn't started for this.
    bool good = sd_bus_message_new_method_call(l.bus, &get, SPOTIFY_BUS, SPOTIFY_BUS_PATH, SPOTIFY_BUS, "Get") >= 0 && sd_bus_message_set_auto_start(get, 0) >= 0 &&
                sd_bus_call_async(l.bus, NULL, get, nothing, NULL, 0) >= 0;
    sd_bus_message_unref(get);
    return good;
}
static void disconnect(void)
{
    l.bus = sd_bus_close_unref(l.bus);
    l.failed = l.more = false;
    l.retry_at = l.now + RECONNECT;
    l.play = (struct spotify_now){0};
    l.chosen = false;
    for (int i = 0; i < SHEETS; ++i) drop(&l.sheets[i]);
    l.changed = true;
}

// --- the shell's side ---

enum spotify_account spotify_account(void) { return l.account; }
enum spotify_trouble spotify_trouble(void) { return l.trouble; }
struct spotify_setup spotify_setup(void) { return l.setup; }
const struct spotify_now *spotify_now(void) { return &l.play; }

void spotify_open(bool open)
{
    // Nobody looks at the lists any more, and next time they may be others.
    if (!open) for (int i = 0; i < SHEETS; ++i) drop(&l.sheets[i]);
    l.open = open;
    l.opened_at = l.now;
    l.trouble = SPOTIFY_FINE;
    TELL("Open", "b", (int)open);
}
void spotify_setup_open(bool open)
{
    static bool was;
    if (open != was) TELL("Setup", "b", (int)open);
    was = open;
}
void spotify_forget(void)
{
    l.play = (struct spotify_now){0};
    l.account = SPOTIFY_NEW;
    for (int i = 0; i < SHEETS; ++i) drop(&l.sheets[i]);
    TELL("Forget", "", NULL);
}

int64_t spotify_position(int64_t now)
{
    int64_t at = l.position + (l.since && l.play.state == SPOTIFY_PLAYS ? now - l.since : 0), whole = l.play.item.length * 1000LL;
    return at < 0 ? 0 : whole && at > whole ? whole : at;
}
static void stand(int64_t ms)
{
    l.position = ms < 0 ? 0 : ms;
    l.since = l.play.state == SPOTIFY_PLAYS ? l.now : 0;
    l.changed = true;
}
void spotify_play(const char *list, const struct spotify_item *item, int place)
{
    struct spotify_item first = {0};
    bool shuffle = l.play.shuffle;
    // To mix a list, it begins anywhere.
    if (!item && shuffle && list) {
        int n = spotify_count(list);
        place = n > 1 ? (int)arc4random_uniform((uint32_t)n) : 0;
    }
    if (!item && list) spotify_row(list, place, &first);
    if (item) first = *item;
    l.play = (struct spotify_now){ .state = SPOTIFY_LOADING, .item = first, .shuffle = shuffle };
    l.chosen = l.changed = true;
    l.trouble = SPOTIFY_FINE;
    l.position = l.since = l.seek_at = l.seek_until = 0;
    TELL("Play", SPOTIFY_PLAY, list ? list : "", item ? item->uri : "", place);
}
void spotify_pause(bool pause)
{
    if (l.play.state == SPOTIFY_NOTHING) return;
    int64_t at = spotify_position(l.now);
    l.trouble = SPOTIFY_FINE;
    l.play.state = pause ? SPOTIFY_PAUSED : SPOTIFY_PLAYS;
    stand(at);
    TELL("Pause", "b", (int)pause);
}
void spotify_skip(int way)
{
    l.seek_at = l.seek_until = 0;
    TELL("Skip", "i", way);
}
void spotify_seek(int64_t ms)
{
    stand(ms);
    l.seek_at = l.now + SEEK_MS;
}
static void sought(void)
{
    if (!l.seek_at || l.now < l.seek_at) return;
    l.seek_at = 0;
    l.seek_until = l.now + SOUGHT_MS;
    TELL("Seek", "x", spotify_position(l.now));
}
void spotify_shuffle(bool on)
{
    l.play.shuffle = on;
    TELL("Shuffle", "b", (int)on);
}
void spotify_set_repeat(enum spotify_repeat repeat)
{
    l.play.repeat = repeat;
    TELL("Repeat", "i", (int)repeat);
}
void spotify_queue(const struct spotify_item *item)
{
    TELL("Queue", "s", item->uri);
}
static int kept(sd_bus_message *m, void *data, sd_bus_error *error)
{
    spoil(SPOTIFY_LIKED);
    spoil(SPOTIFY_ALBUMS);
    spoil(SPOTIFY_SHOWS);
    l.changed = true;
    return answered(m, data, error);
}
void spotify_save(const struct spotify_item *item, bool save)
{
    if (!strcmp(item->uri, l.play.item.uri)) l.play.saved = save;
    if (!l.bus || sd_bus_call_method_async(l.bus, NULL, SPOTIFY_BUS, SPOTIFY_BUS_PATH, SPOTIFY_BUS, "Save", kept, NULL, "sb", item->uri, (int)save) < 0) lost(SPOTIFY_SILENT);
}

static void hush(void)
{
    bool music = l.play.state == SPOTIFY_PLAYS || l.play.state == SPOTIFY_LOADING;
    if (l.hush ? l.hushed || !music : !l.hushed) return;
    l.hushed = l.hush;
    TELL("Hush", "b", (int)l.hush);
}
void spotify_hush(bool on)
{
    l.hush = on;
    hush();
}

bool spotify_update(int64_t now)
{
    l.now = now;
    if (!l.bus && now >= l.retry_at && !connect()) disconnect();
    l.more = l.bus;
    for (int i = 0; i < 16 && l.more; ++i) {
        int r = sd_bus_process(l.bus, NULL);
        if (l.failed || (r < 0 && r != -EINTR)) disconnect();
        if (r <= 0) l.more = false;
    }
    sought();
    bool changed = l.changed;
    l.changed = false;
    return changed;
}
static int sooner(int timeout, int64_t until, int64_t now)
{
    int64_t left = until > now ? until - now : 0;
    if (left > INT_MAX) left = INT_MAX;
    return timeout < 0 || left < timeout ? (int)left : timeout;
}
int spotify_wait(struct pollfd *peer, int timeout, int64_t now)
{
    *peer = (struct pollfd){ .fd = -1 };
    if (l.more || l.changed) return 0;
    if (l.seek_at) timeout = sooner(timeout, l.seek_at, now);
    if (!l.bus) return sooner(timeout, l.retry_at, now);
    uint64_t until;
    int fd = sd_bus_get_fd(l.bus), events = sd_bus_get_events(l.bus);
    if (fd < 0 || events < 0 || sd_bus_get_timeout(l.bus, &until) < 0) return disconnect(), 0;
    *peer = (struct pollfd){ .fd = fd, .events = (short)events };
    return until == UINT64_MAX ? timeout : sooner(timeout, (int64_t)(until + 999) / 1000, now);
}
