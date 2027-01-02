// openflip-spotify: everything of Spotify that isn't a picture on the screen. The
// shell's first question starts it. It ends when nothing plays and nobody looks.
#define _GNU_SOURCE
#include "bus.h"
#include "json.h"
#include "service.h"
#include "text.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <systemd/sd-bus.h>
#include <unistd.h>

#define DEVICE "org.openflip.Device1"
#define COVERS SPOTIFY_FOLDER "/covers"
#ifndef SPOTIFY_REST
#define SPOTIFY_REST (5 * 60000) // The player stays so long after the music
#define SPOTIFY_IDLE 30000
#define SPOTIFY_WISH 45000       // A slow phone starts the player and signs in
#endif
enum {
    TELL_MS = 40,
    AIM_MS = 2000,          // So long the player has to do what it was told
    SENT_MS = 8000,         // Until what was asked for is heard
    RETRY_MS = 60000,       // To fetch the player, if that failed
    CRASHES = 3, COVER_COUNT = 30
};

sd_event *loop;

static struct {
    sd_bus *bus;
    sd_bus_slot *holding;
    int awake;
    sd_event_source *tell, *wish_ends, *soon, *idle, *later;
    bool open, leaving, music, telling;
    enum spotify_trouble trouble, setup_trouble;
    char *key;              // Until the player is here to take it
    bool keying, old, signing;
    int crashes;
    int64_t rest_until, fetch_after;
    // What should play. It stays until it does.
    struct { bool on, going, sent; char list[SPOTIFY_LIST], uri[SPOTIFY_URI], before[SPOTIFY_URI]; int place, tries; } wish;
    int shuffle;            // As the owner wants it, or -1
    bool hush, hushed;      // Somebody calls. And the music waits for that
    struct { enum spotify_playing at; bool met; int64_t since; } aim; // Paused or played by a key, and has the player said so?
    char device[64];        // This phone's own id at Spotify
    char asked[SPOTIFY_URI]; // Is that saved?
    char cover[SPOTIFY_PATH], covering[sizeof player_cover];
    int cover_file;
} m = { .awake = -1, .shuffle = -1 };

// --- small things ---

int64_t clock_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}
void timer(sd_event_source **source, int64_t ms, sd_event_time_handler_t then)
{
    uint64_t now;
    if (ms < 0) {
        if (*source) sd_event_source_set_enabled(*source, SD_EVENT_OFF);
        return;
    }
    sd_event_now(loop, CLOCK_MONOTONIC, &now);
    now += (uint64_t)ms * 1000;
    if (!*source) {
        if (sd_event_add_time(loop, source, CLOCK_MONOTONIC, now, 1000, then, NULL) < 0) abort();
        return;
    }
    sd_event_source_set_time(*source, now);
    sd_event_source_set_enabled(*source, SD_EVENT_ONESHOT);
}
bool on_wifi(char address[16])
{
    struct ifaddrs *all, *i;
    bool found = false;
    if (getifaddrs(&all)) return false;
    for (i = all; i && !found; i = i->ifa_next) {
        if (strcmp(i->ifa_name, SPOTIFY_WIFI) || !i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_RUNNING)) continue;
        found = inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_addr)->sin_addr, address, 16);
    }
    freeifaddrs(all);
    return found;
}
bool keep_file(const char *name, const char *text, size_t size)
{
    char path[160], fresh[168];
    snprintf(path, sizeof path, SPOTIFY_FOLDER "/%s", name);
    snprintf(fresh, sizeof fresh, "%s.new", path);
    unlink(fresh);
    int fd = open(fresh, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    bool good = write(fd, text, size) == (ssize_t)size && !fsync(fd);
    good = !close(fd) && good && !rename(fresh, path);
    if (!good) unlink(fresh);
    return good;
}
static bool begins(const char *text, const char *with) { return !strncmp(text, with, strlen(with)); }

// --- what the shell hears ---

static enum spotify_account account(void)
{
    if (web_expired()) return SPOTIFY_SIGN_IN;
    return player_keyed() && player_paired() && web_signed_in() ? SPOTIFY_READY : SPOTIFY_NEW;
}
struct setup_now service_setup(void)
{
    return (struct setup_now){ .done = { player_keyed() || m.key || m.keying, web_has_client(), web_signed_in(), player_paired() },
                               .percent = build_percent(), .trouble = m.setup_trouble };
}

// The shell shows at once what a key does, and the player takes a moment for it. What
// it still says meanwhile would turn Pause into Play and back again.
static void take_aim(enum spotify_playing at)
{
    m.aim.at = player_now.elsewhere || player_now.state == SPOTIFY_NOTHING ? SPOTIFY_NOTHING : at;
    m.aim.met = false;
    m.aim.since = clock_ms();
}
static void aim(struct spotify_now *n, int64_t *ms, int64_t *since)
{
    if (!m.aim.at) return;
    if (clock_ms() - m.aim.since >= AIM_MS || n->elsewhere || n->state == SPOTIFY_NOTHING || (m.aim.met && n->state != SPOTIFY_LOADING)) m.aim.at = SPOTIFY_NOTHING;
    else if (n->state == m.aim.at) m.aim.met = true; // It may still load after it has begun
    else {
        if (n->state == SPOTIFY_PLAYS) *ms += m.aim.since - *since;
        n->state = m.aim.at;
        *since = m.aim.since;
    }
}

static void settle(void);
static int tell(sd_event_source *source, uint64_t at, void *ctx)
{
    (void)source, (void)at, (void)ctx;
    settle();
    m.telling = false;
    timer(&m.tell, -1, NULL);
    struct spotify_now n = player_now;
    struct setup_now s = service_setup();
    char wifi[16];
    int64_t ms, since;
    player_position(&ms, &since);
    aim(&n, &ms, &since);
    if (m.aim.at) timer(&m.tell, m.aim.since + AIM_MS - clock_ms() + TELL_MS, tell);
    if (m.wish.on) n.state = SPOTIFY_LOADING, n.elsewhere = false;
    if (strcmp(m.asked, n.item.uri)) n.saved = false;
    sd_bus_emit_signal(m.bus, SPOTIFY_BUS_PATH, SPOTIFY_BUS, "Now", SPOTIFY_NOW, n.state, n.elsewhere, n.shuffle, n.saved, n.next, n.previous, n.seek, n.repeat,
                       n.item.kind, n.item.length, n.item.uri, n.item.name, n.item.by, n.album, n.album_uri, n.artist_uri, n.from, m.cover,
                       ms, n.state == SPOTIFY_PLAYS ? since : (int64_t)0, player_changes);
    sd_bus_emit_signal(m.bus, SPOTIFY_BUS_PATH, SPOTIFY_BUS, "Account", SPOTIFY_ACCOUNT, account(), m.trouble, on_wifi(wifi), setup_joined(), s.done[0], s.done[1], s.done[2], s.done[3],
                       s.percent, s.trouble, setup_address(), setup_code(), SPOTIFY_DEVICE);
    return 0;
}
// Several things change at once, and the shell hears of them together.
void changed(void)
{
    if (m.telling) return;
    m.telling = true;
    timer(&m.tell, TELL_MS, tell);
}
// The player was told something and will say so itself. If it doesn't, the shell hears how it is.
static void will_change(void)
{
    if (!player_ready()) changed();
    else if (!m.telling) timer(&m.tell, AIM_MS, tell);
}

static int held(sd_bus_message *r, void *ctx, sd_bus_error *error)
{
    (void)ctx, (void)error;
    int fd;
    m.holding = sd_bus_slot_unref(m.holding);
    if (!sd_bus_message_is_method_error(r, NULL) && sd_bus_message_read(r, "h", &fd) > 0) m.awake = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    return 0;
}
// The phone stays awake while music plays.
static void hold(bool on)
{
    m.holding = sd_bus_slot_unref(m.holding);
    if (m.awake >= 0) close(m.awake);
    m.awake = -1;
    if (on) sd_bus_call_method_async(m.bus, &m.holding, DEVICE, "/org/openflip/Device1", DEVICE, "Inhibit", held, NULL, "s", "spotify");
}

// --- the picture and the heart of what plays ---

static void tidy_covers(void)
{
    for (;;) {
        DIR *folder = opendir(COVERS);
        char oldest[NAME_MAX + 1] = "";
        struct stat is;
        int64_t age = INT64_MAX;
        int n = 0;
        if (!folder) return;
        for (struct dirent *e; (e = readdir(folder));) {
            if (*e->d_name == '.' || fstatat(dirfd(folder), e->d_name, &is, AT_SYMLINK_NOFOLLOW)) continue;
            ++n;
            if (is.st_mtime < age) age = is.st_mtime, COPY(oldest, e->d_name);
        }
        if (n > COVER_COUNT) unlinkat(dirfd(folder), oldest, 0);
        closedir(folder);
        if (n <= COVER_COUNT) return;
    }
}
static bool cover_path(const char *url, char *out, size_t size)
{
    const char *name = strrchr(url, '/');
    if (!begins(url, SPOTIFY_COVERS) || !name || strlen(name + 1) > 80 || !good_id(name + 1)) return false;
    snprintf(out, size, COVERS "/%s", name + 1);
    return true;
}
static void look_at_cover(void);
static void covered(int status, const char *body, int wait, void *ctx)
{
    (void)body, (void)wait, (void)ctx;
    char path[SPOTIFY_PATH];
    bool good = !close(m.cover_file) && status == 200 && cover_path(m.covering, path, sizeof path) && !rename(COVERS "/new", path);
    if (good && !strcmp(m.covering, player_cover)) COPY(m.cover, path), changed();
    tidy_covers();
    if (strcmp(m.covering, player_cover)) *m.covering = 0, look_at_cover();
    else if (good) *m.covering = 0;
}
static void look_at_cover(void)
{
    char path[SPOTIFY_PATH];
    if (!*player_cover || !cover_path(player_cover, path, sizeof path)) *m.cover = 0;
    else if (!access(path, R_OK)) COPY(m.cover, path);
    else {
        *m.cover = 0;
        if (*m.covering) return;
        mkdir(COVERS, 0750);
        unlink(COVERS "/new");
        if ((m.cover_file = open(COVERS "/new", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0640)) < 0) return;
        COPY(m.covering, player_cover);
        net_send(&(struct net_ask){ .url = m.covering, .file = m.cover_file, .most = 2 << 20 }, covered, NULL);
    }
}

static void contained(enum spotify_trouble trouble, int status, const char *answer, void *ctx)
{
    (void)status;
    if (!trouble && !strcmp(ctx, m.asked) && !strcmp(ctx, player_now.item.uri)) player_now.saved = json_is(json_first(answer), "true"), changed();
    free(ctx);
}
static void look_if_saved(void)
{
    char path[160];
    const char *uri = player_now.item.uri;
    if (!*uri || !strcmp(uri, m.asked) || !web_signed_in()) return;
    COPY(m.asked, uri);
    player_now.saved = false;
    snprintf(path, sizeof path, "/me/library/contains?uris=%s", uri);
    if (player_now.item.kind == SPOTIFY_SONG) web_ask("GET", path, NULL, contained, strdup(uri));
}

// --- to play something ---

static void give_up(enum spotify_trouble trouble)
{
    m.wish.on = false;
    m.trouble = trouble;
    timer(&m.wish_ends, -1, NULL);
    changed();
}
static int wish_over(sd_event_source *source, uint64_t at, void *ctx)
{
    (void)source, (void)at, (void)ctx;
    if (!m.wish.on) return 0;
    if (m.wish.sent && player_now.state != SPOTIFY_NOTHING) return give_up(SPOTIFY_FINE), 0;
    // Spotify answers us, but the player can't sign in. Then it has to be chosen anew.
    if (player_runs() && !player_ready() && web_answers()) return player_unpair(), give_up(SPOTIFY_FINE), 0;
    return give_up(player_ready() ? SPOTIFY_REFUSED : player_runs() ? SPOTIFY_OFFLINE : SPOTIFY_SILENT), 0;
}
static void sent(void)
{
    m.wish.sent = true;
    timer(&m.wish_ends, SENT_MS, wish_over);
}
static void grant(void);
static int again(sd_event_source *source, uint64_t at, void *ctx)
{
    (void)source, (void)at, (void)ctx;
    if (m.wish.on && !m.wish.sent) grant();
    return 0;
}

static void answered(enum spotify_trouble trouble, int status, const char *answer, void *ctx);
static void put_play(const char *what)
{
    char path[128], body[PAGE_ITEMS * (SPOTIFY_URI + 3) + 64];
    snprintf(path, sizeof path, "/me/player/play?device_id=%s", m.device);
    snprintf(body, sizeof body, "{%s}", what);
    web_ask("PUT", path, body, answered, NULL);
}
// Spotify takes no such list. Then the songs themselves, as many as it shows at once.
static void listed(const struct page *page, void *ctx)
{
    (void)ctx;
    char what[PAGE_ITEMS * (SPOTIFY_URI + 3) + 32] = "\"uris\":[";
    size_t n = strlen(what), none = n;
    if (!m.wish.on || m.wish.sent) return;
    if (page->trouble) return give_up(page->trouble);
    for (int i = 0; i < page->count; ++i) {
        const struct spotify_item *item = &page->items[i];
        if (item->kind != SPOTIFY_SONG && item->kind != SPOTIFY_EPISODE) continue;
        if (*item->uri) n += (size_t)snprintf(what + n, sizeof what - n, "%s\"%s\"", n > none ? "," : "", item->uri);
    }
    if (n == none) return give_up(SPOTIFY_REFUSED);
    snprintf(what + n, sizeof what - n, "]");
    put_play(what);
}
static void answered(enum spotify_trouble trouble, int status, const char *answer, void *ctx)
{
    (void)answer, (void)ctx;
    if (!m.wish.on || m.wish.sent) return;
    if (!trouble) return sent();
    ++m.wish.tries;
    if (trouble != SPOTIFY_REFUSED || m.wish.tries > 3) return give_up(trouble);
    if (status == 404 && m.wish.tries == 1) { // It has another id now, or is asleep
        *m.device = 0;
        player_say("\"command\":\"activate\"");
        timer(&m.soon, 1500, again);
    } else library_read(m.wish.list, m.wish.place, listed, NULL);
}
static void devices(enum spotify_trouble trouble, int status, const char *answer, void *ctx)
{
    (void)status, (void)ctx;
    if (!m.wish.on || m.wish.sent) return;
    if (trouble) return give_up(trouble);
    for (const char *d = json_first(json_at(answer, "devices")); d; d = json_next(d)) {
        char id[sizeof m.device];
        if (!json_is(json_at(d, "name"), SPOTIFY_DEVICE) || !json_text(json_at(d, "id"), id, sizeof id) || strspn(id, "0123456789abcdefABCDEF-") != strlen(id)) continue;
        // Another phone may have the same name. The one that's active is us, once we asked for it.
        if (!*m.device || json_is(json_at(d, "is_active"), "true")) COPY(m.device, id);
    }
    if (*m.device) grant();
    else if (++m.wish.tries > 4) give_up(SPOTIFY_REFUSED);
    else {
        player_say("\"command\":\"activate\"");
        timer(&m.soon, 1500, again);
    }
}

// The player takes one thing at a time. To begin inside a list, Spotify has to be asked.
static void grant(void)
{
    const char *list = m.wish.list, *uri = m.wish.uri;
    if (!(m.wish.going = player_ready())) return;
    const char *whole = *list ? list : uri;
    bool simple = begins(whole, "spotify:track:") || begins(whole, "spotify:episode:") || begins(whole, "spotify:album:") || begins(whole, "spotify:playlist:");
    if (simple && !m.wish.place && (!*list || !*uri)) {
        if (player_say("\"command\":\"play\",\"uri\":\"%s\"", whole)) sent();
        return;
    }
    if (!*m.device) return web_ask("GET", "/me/player/devices", NULL, devices, NULL);
    char context[SPOTIFY_NAME + 32], quoted[sizeof context * 2], what[512];
    if (!strcmp(list, SPOTIFY_LIKED)) snprintf(context, sizeof context, "spotify:user:%s:collection", web_user());
    else snprintf(context, sizeof context, "%s", whole);
    json_quote(quoted, sizeof quoted, context);
    if (m.wish.place) snprintf(what, sizeof what, "\"context_uri\":%s,\"offset\":{\"position\":%d}", quoted, m.wish.place);
    else snprintf(what, sizeof what, "\"context_uri\":%s", quoted);
    put_play(what);
}
static void want_shuffle(void)
{
    if (m.shuffle >= 0 && player_ready() && m.shuffle != player_now.shuffle) player_say("\"command\":\"set_shuffle\",\"enabled\":%s", m.shuffle ? "true" : "false");
}
// Does it play what was asked for?
static void look_at_wish(void)
{
    const char *uri = player_now.item.uri;
    if (!m.wish.on || !m.wish.sent || player_now.state != SPOTIFY_PLAYS) return;
    if (strcmp(uri, m.wish.uri) && !strcmp(uri, m.wish.before)) return;
    give_up(SPOTIFY_FINE);
    want_shuffle();
}

// --- the player ---

static void fetched(enum spotify_trouble trouble)
{
    m.setup_trouble = trouble;
    if (!trouble) {
        m.old = false;
        m.crashes = 0;
        if (m.wish.on) timer(&m.wish_ends, SPOTIFY_WISH, wish_over);
        // The next one starts with what's new.
        if (player_runs() && player_now.state != SPOTIFY_PLAYS && !m.wish.on) player_stop();
        return;
    }
    m.fetch_after = clock_ms() + RETRY_MS;
    if (m.wish.on && (m.old || !build_here())) give_up(m.old ? SPOTIFY_OLD : trouble);
}
static void keyed(bool good)
{
    m.keying = false;
    if (!good) m.setup_trouble = SPOTIFY_SILENT;
    changed();
}
static void ended(int code)
{
    m.wish.going = m.wish.sent = false;
    if (code == PLAYER_OLD) m.old = true, timer(&m.wish_ends, -1, NULL);
    else if (++m.crashes < CRASHES) return;
    else if (m.signing && !player_paired()) player_unkey(), setup_say("Spotify's player doesn't start with this key. Copy it once more, or generate another one.");
    else if (m.wish.on) give_up(SPOTIFY_SILENT);
}

static int wake(sd_event_source *source, uint64_t at, void *ctx)
{
    (void)source, (void)at, (void)ctx;
    changed();
    return 0;
}
// Nothing happened for a while. Whoever calls once the name is gone starts the
// next one, and what came before that is still answered.
static int tired(sd_event_source *source, uint64_t at, void *ctx)
{
    (void)source, (void)at, (void)ctx;
    m.leaving = true;
    sd_bus_release_name(m.bus, SPOTIFY_BUS);
    while (sd_bus_process(m.bus, NULL) > 0) {}
    if (m.leaving) return sd_event_exit(loop, 0);
    return sd_bus_request_name(m.bus, SPOTIFY_BUS, 0);
}

// Everything that follows from how things are now.
static void settle(void)
{
    char wifi[16];
    int64_t now = clock_ms();
    bool ready = account() == SPOTIFY_READY, music = player_now.state == SPOTIFY_PLAYS || player_now.state == SPOTIFY_LOADING;
    if (music != m.music) {
        hold(m.music = music);
        if (!music) m.rest_until = now + SPOTIFY_REST;
        if (music) m.crashes = 0;
    }
    look_at_wish();
    look_at_cover();
    look_if_saved();

    // A new player if there is none, if it has expired, and in good time before that.
    bool wanted = m.signing || ((m.open || m.wish.on) && ready), needed = m.old || !build_here();
    if (wanted && !build_busy() && now >= m.fetch_after && (needed || (build_aged() && on_wifi(wifi)))) {
        m.setup_trouble = SPOTIFY_FINE;
        build_fetch(fetched);
    }
    if (m.key && !m.keying && build_here() && !build_busy() && !player_runs()) {
        m.keying = true;
        player_key(m.key, keyed);
        explicit_bzero(m.key, strlen(m.key));
        free(m.key);
        m.key = NULL;
    }
    bool run = (ready && (m.open || m.wish.on || music || now < m.rest_until)) || (m.signing && !player_paired());
    run = run && !m.old && build_here() && player_keyed() && !m.key && !m.keying && m.crashes < CRASHES;
    if (run && !player_runs()) player_start(ended);
    if (!run && player_runs() && !music) player_stop();
    if (m.wish.on && !m.wish.going && player_ready()) grant();
    int64_t later = INT64_MAX;
    if (ready && !m.open && !music && now < m.rest_until) later = m.rest_until;
    if (wanted && needed && !build_busy() && m.fetch_after > now && m.fetch_after < later) later = m.fetch_after;
    timer(&m.later, later == INT64_MAX ? -1 : later - now + 10, wake);

    bool quiet = !m.open && !m.signing && !player_runs() && !build_busy() && !m.keying && !m.wish.on;
    timer(&m.idle, quiet ? SPOTIFY_IDLE : -1, tired);
}

// --- what the shell asks for ---

#define METHOD(name) static int name(sd_bus_message *call, void *ctx, sd_bus_error *error)
#define BEGIN (void)ctx, (void)error; m.leaving = false; changed()
#define BEGIN_TOLD (void)ctx, (void)error; m.leaving = false; will_change()
#define READ(...) do { int r_ = sd_bus_message_read(call, __VA_ARGS__); if (r_ < 0) return r_; } while (0)
#define DONE return sd_bus_reply_method_return(call, "")

static bool good_uri(const char *uri)
{
    const char *kind = begins(uri, "spotify:") ? strchr(uri + 8, ':') : NULL;
    return kind && strlen(uri) < SPOTIFY_URI && good_id(kind + 1);
}

METHOD(get) { BEGIN; DONE; }
METHOD(tool_open)
{
    BEGIN;
    int open;
    READ("b", &open);
    m.open = open;
    m.crashes = 0;
    m.fetch_after = 0;
    if (!open) m.rest_until = clock_ms() + SPOTIFY_REST;
    DONE;
}

static void send_list(const struct page *page, void *ctx)
{
    sd_bus_message *call = ctx, *reply = NULL;
    if (sd_bus_message_new_method_return(call, &reply) >= 0 && sd_bus_message_append(reply, "ii", page->total, page->trouble) >= 0 &&
        sd_bus_message_open_container(reply, 'a', SPOTIFY_ROWS) >= 0) {
        for (int i = 0; i < page->count; ++i) {
            const struct spotify_item *t = &page->items[i];
            sd_bus_message_append(reply, SPOTIFY_ROWS, t->kind, t->closed, t->length, t->day, t->uri, t->name, t->by);
        }
        if (sd_bus_message_close_container(reply) >= 0) sd_bus_send(NULL, reply, NULL);
    }
    sd_bus_message_unref(reply);
    sd_bus_message_unref(call);
}
METHOD(list)
{
    BEGIN;
    const char *name;
    int from;
    READ(SPOTIFY_ASK_LIST, &name, &from);
    if (from < 0 || from > 100000 || strlen(name) >= SPOTIFY_LIST) return -EINVAL;
    library_read(name, from, send_list, sd_bus_message_ref(call));
    return 1;
}

METHOD(play)
{
    BEGIN;
    const char *name, *uri;
    int place;
    READ(SPOTIFY_PLAY, &name, &uri, &place);
    if ((*uri && !good_uri(uri)) || (*name && strcmp(name, SPOTIFY_LIKED) && !good_uri(name)) || (!*name && !*uri) || place < 0) return -EINVAL;
    m.aim.at = SPOTIFY_NOTHING;
    m.wish.on = true;
    m.wish.going = m.wish.sent = false;
    m.wish.tries = 0;
    m.wish.place = place;
    COPY(m.wish.list, name);
    COPY(m.wish.uri, uri);
    COPY(m.wish.before, player_now.item.uri);
    m.trouble = SPOTIFY_FINE;
    m.hushed = false;
    m.crashes = 0;
    m.fetch_after = 0;
    timer(&m.wish_ends, build_here() && !m.old ? SPOTIFY_WISH : -1, wish_over);
    grant();
    DONE;
}
static void resume(void)
{
    if (player_now.elsewhere) player_say("\"command\":\"activate\"");
    player_say("\"command\":\"play\"");
}
METHOD(pause_it)
{
    BEGIN;
    int pause;
    READ("b", &pause);
    m.trouble = SPOTIFY_FINE;
    m.hushed = false;
    if (!m.wish.on) take_aim(pause ? SPOTIFY_PAUSED : SPOTIFY_PLAYS);
    if (pause) m.wish.on = false, player_say("\"command\":\"pause\"");
    else resume();
    DONE;
}
METHOD(skip)
{
    BEGIN;
    int way;
    READ("i", &way);
    player_say("\"command\":\"%s\"", way < 0 ? "skip_prev" : "skip_next");
    DONE;
}
METHOD(seek)
{
    BEGIN_TOLD;
    int64_t to;
    READ("x", &to);
    player_say("\"command\":\"seek\",\"position_ms\":%lld", (long long)(to < 0 ? 0 : to));
    DONE;
}
METHOD(shuffle)
{
    BEGIN_TOLD;
    READ("b", &m.shuffle);
    if (player_now.state != SPOTIFY_NOTHING && !m.wish.on) want_shuffle();
    DONE;
}
METHOD(repeat)
{
    BEGIN_TOLD;
    int how;
    READ("i", &how);
    // One after the other, as the song's own goes before the list's.
    player_say("\"command\":\"set_repeat_track\",\"enabled\":%s", how == SPOTIFY_ONE ? "true" : "false");
    player_say("\"command\":\"set_repeat_context\",\"enabled\":%s", how == SPOTIFY_ALL ? "true" : "false");
    DONE;
}
// It happens elsewhere, and only a failure is worth a word.
static void done(enum spotify_trouble trouble, int status, const char *answer, void *ctx)
{
    (void)status, (void)answer;
    sd_bus_message *call = ctx;
    m.trouble = trouble;
    if (trouble) changed();
    sd_bus_reply_method_return(call, "");
    sd_bus_message_unref(call);
}
METHOD(queue)
{
    BEGIN;
    const char *uri;
    char path[128];
    READ("s", &uri);
    if (!good_uri(uri)) return -EINVAL;
    if (begins(uri, "spotify:track:") && player_say("\"command\":\"add_to_queue\",\"uri\":\"%s\"", uri)) DONE;
    snprintf(path, sizeof path, "/me/player/queue?uri=%s", uri);
    web_ask("POST", path, NULL, done, sd_bus_message_ref(call));
    return 1;
}
METHOD(save)
{
    BEGIN;
    const char *uri;
    char path[128];
    int keep;
    READ("sb", &uri, &keep);
    if (!good_uri(uri)) return -EINVAL;
    if (!strcmp(uri, player_now.item.uri)) player_now.saved = keep, COPY(m.asked, uri);
    snprintf(path, sizeof path, "/me/library?uris=%s", uri);
    web_ask(keep ? "PUT" : "DELETE", path, NULL, done, sd_bus_message_ref(call));
    return 1;
}
METHOD(hush)
{
    BEGIN;
    int on;
    READ("b", &on);
    m.aim.at = SPOTIFY_NOTHING;
    if (on && !m.hush && player_now.state == SPOTIFY_PLAYS) m.hushed = player_say("\"command\":\"pause\"");
    if (!on && m.hushed) m.hushed = false, resume();
    m.hush = on;
    DONE;
}

METHOD(setup)
{
    BEGIN;
    int on;
    READ("b", &on);
    m.signing = on;
    m.setup_trouble = SPOTIFY_FINE;
    m.crashes = 0;
    m.fetch_after = 0;
    setup_open(on);
    DONE;
}
static void permitted(enum spotify_trouble trouble) { m.setup_trouble = trouble; changed(); }
const char *service_take(enum spotify_step step, const char *text)
{
    changed();
    m.setup_trouble = SPOTIFY_FINE;
    m.fetch_after = 0;
    m.crashes = 0;
    if (step == SPOTIFY_KEY) {
        if (strlen(text) < 8 || strlen(text) > 1024) return "That doesn't look like a key. Copy all of it.";
        if (m.key) explicit_bzero(m.key, strlen(m.key)), free(m.key);
        m.key = strdup(text);
        player_stop();
    } else if (step == SPOTIFY_APP) {
        if (!web_client(text)) return "A Client ID has 32 letters and digits. Copy all of it, and not the secret.";
    } else if (!web_permit(text, permitted)) return strstr(text, "error=") ? "Spotify says that you didn't agree. Try again." :
        "That isn't the address of the last page. Open Spotify's question again and copy the address after you've agreed.";
    return NULL;
}
METHOD(forget)
{
    BEGIN;
    DIR *folder = opendir(COVERS);
    m.wish.on = false;
    player_forget();
    web_forget();
    build_forget();
    for (struct dirent *e; folder && (e = readdir(folder));) unlinkat(dirfd(folder), e->d_name, 0);
    if (folder) closedir(folder);
    *m.device = *m.asked = *m.cover = 0;
    m.trouble = m.setup_trouble = SPOTIFY_FINE;
    m.shuffle = -1;
    DONE;
}

#define ASK(name, types, handler) SD_BUS_METHOD(name, types, "", handler, SD_BUS_VTABLE_UNPRIVILEGED)
static const sd_bus_vtable api[] = {
    SD_BUS_VTABLE_START(0),
    ASK("Get", "", get), ASK("Open", "b", tool_open), ASK("Play", SPOTIFY_PLAY, play), ASK("Pause", "b", pause_it), ASK("Skip", "i", skip), ASK("Seek", "x", seek),
    ASK("Shuffle", "b", shuffle), ASK("Repeat", "i", repeat), ASK("Queue", "s", queue), ASK("Save", "sb", save), ASK("Hush", "b", hush),
    ASK("Setup", "b", setup), ASK("Forget", "", forget),
    SD_BUS_METHOD("List", SPOTIFY_ASK_LIST, SPOTIFY_A_LIST, list, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("Now", SPOTIFY_NOW, 0),
    SD_BUS_SIGNAL("Account", SPOTIFY_ACCOUNT, 0),
    SD_BUS_VTABLE_END
};

static int told_to_end(sd_event_source *source, const struct signalfd_siginfo *info, void *ctx)
{
    (void)source, (void)info, (void)ctx;
    return sd_event_exit(loop, 0);
}

int main(void)
{
    umask(027);
    sigset_t block;
    sigemptyset(&block);
    sigaddset(&block, SIGTERM);
    sigaddset(&block, SIGINT);
    sigaddset(&block, SIGCHLD);
    sigprocmask(SIG_BLOCK, &block, NULL);
    signal(SIGPIPE, SIG_IGN);
    if (sd_event_default(&loop) < 0 || !net_start() || sd_bus_open_system(&m.bus) < 0 || sd_bus_set_exit_on_disconnect(m.bus, 1) < 0 || sd_bus_attach_event(m.bus, loop, 0) < 0 ||
        sd_bus_add_object_vtable(m.bus, NULL, SPOTIFY_BUS_PATH, SPOTIFY_BUS, api, NULL) < 0 ||
        sd_event_add_signal(loop, NULL, SIGTERM, told_to_end, NULL) < 0 || sd_event_add_signal(loop, NULL, SIGINT, told_to_end, NULL) < 0) return 1;
    web_start();
    changed();
    if (sd_bus_request_name(m.bus, SPOTIFY_BUS, 0) < 0) return 1;
    int r = sd_event_loop(loop);
    setup_open(false);
    player_stop();
    hold(false);
    sd_bus_flush_close_unref(m.bus);
    net_stop();
    return r < 0;
}
