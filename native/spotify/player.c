// Runs Spotify's player and talks to it over its WebSocket on this phone. It gets
// its sound out through our own libpulse, see pulse.c.
#define _GNU_SOURCE
#include "json.h"
#include "service.h"
#include "text.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define DATA SPOTIFY_FOLDER "/soloist"
#define PORT DATA "/ws.port"
#define KEYED SPOTIFY_FOLDER "/keyed"       // Spotify's player has the owner's key
#define PAIRED SPOTIFY_FOLDER "/paired"     // And the owner's account
#ifndef SPOTIFY_LIBS
#define SPOTIFY_LIBS "/usr/lib/openflip/spotify"
#endif
enum { LOOK_MS = 150, MOST = 1 << 20, NEXT = 50, BYE_MS = 3000 };

struct spotify_now player_now;
char player_cover[256];
int player_changes;

static struct {
    pid_t child;
    sd_event_source *ends, *looks, *reads, *kills;
    void (*ended)(int), (*again)(int); // Again: it ends, and is wanted once more
    bool wipe;
    int fd;
    bool open, in, active, was_active;
    char *data;                 // What came, a zero after it
    size_t size, room;
    char *text;                 // A message in parts
    size_t text_size;
    int64_t position, at, skew; // Skew: clock_ms() less the player's clock
    bool runs;
    struct spotify_item next[NEXT];
    int next_count;
    void (*keyed)(bool);
} p = { .fd = -1, .skew = INT64_MAX };

static bool there(const char *path) { return !access(path, F_OK); }
bool player_keyed(void) { return there(KEYED); }
bool player_paired(void) { return there(PAIRED); }
bool player_runs(void) { return p.child; }
bool player_ready(void) { return p.in; }
int player_next(struct spotify_item *out, int most)
{
    int n = p.next_count < most ? p.next_count : most;
    memcpy(out, p.next, sizeof *out * (size_t)n);
    return n;
}
void player_position(int64_t *ms, int64_t *at)
{
    *ms = p.position;
    *at = p.runs ? p.at : clock_ms();
}

// --- what it says ---

static void read_item(const char *entity, struct spotify_item *out)
{
    static const struct { const char *name; enum spotify_kind kind; } kinds[] = {
        { "episode", SPOTIFY_EPISODE }, { "album", SPOTIFY_ALBUM }, { "playlist", SPOTIFY_PLAYLIST }, { "artist", SPOTIFY_ARTIST }, { "show", SPOTIFY_SHOW }
    };
    const char *facts = json_at(entity, "decorations");
    *out = (struct spotify_item){0};
    json_text(json_at(entity, "uri"), out->uri, sizeof out->uri);
    json_text(json_at(facts, "identity/name"), out->name, sizeof out->name);
    for (size_t i = 0; i < sizeof kinds / sizeof *kinds; ++i) if (json_is(json_at(entity, "entity_type"), kinds[i].name)) out->kind = kinds[i].kind;
    out->length = (int)((json_number(json_at(facts, "playback/duration_ms"), 0) + 500) / 1000);
    for (const char *who = json_first(json_at(facts, "creators")); who; who = json_next(who)) {
        char name[SPOTIFY_NAME], all[SPOTIFY_NAME * 2 + 2];
        json_text(json_at(who, "entity/decorations/identity/name"), name, sizeof name);
        snprintf(all, sizeof all, "%s%s%s", out->by, *out->by && *name ? ", " : "", name);
        COPY(out->by, all);
    }
    if (!*out->by) json_text(json_at(facts, "parent/entity/decorations/identity/name"), out->by, sizeof out->by);
}
static void read_song(const char *item)
{
    struct spotify_now *n = &player_now;
    const char *facts = json_at(item, "decorations"), *parent = json_at(facts, "parent/entity");
    *player_cover = 0;
    if (!item || *item != '{') {
        n->item = (struct spotify_item){0};
        *n->album = *n->album_uri = *n->artist_uri = 0;
        return;
    }
    read_item(item, &n->item);
    json_text(json_at(parent, "decorations/identity/name"), n->album, sizeof n->album);
    json_text(json_at(parent, "uri"), n->album_uri, sizeof n->album_uri);
    json_text(json_at(json_first(json_at(facts, "creators")), "entity/uri"), n->artist_uri, sizeof n->artist_uri);
    const char *covers = json_at(facts, "visual_identity/cover");
    if (!covers) covers = json_at(parent, "decorations/visual_identity/cover");
    for (const char *c = json_first(covers); c; c = json_next(c))
        if (!*player_cover || json_is(json_at(c, "size"), "default")) json_text(json_at(c, "url"), player_cover, sizeof player_cover);
}
static void read_status(const char *status)
{
    if (!status) return;
    player_now.state = json_is(status, "playing") ? SPOTIFY_PLAYS : json_is(status, "paused") ? SPOTIFY_PAUSED :
                       json_is(status, "buffering") ? SPOTIFY_LOADING : SPOTIFY_NOTHING;
}
static void read_position(const char *position)
{
    if (!position) return;
    // The player's clock is Spotify's, and the phone's own may be wrong. What took
    // the shortest time to get here shows how far they are apart.
    int64_t now = clock_ms(), stamp = json_number(json_at(position, "timestamp_ms"), 0);
    if (now - stamp < p.skew) p.skew = now - stamp;
    p.position = json_number(json_at(position, "position_ms"), 0);
    p.at = stamp + p.skew;
    p.runs = !json_is(json_at(position, "speed"), "0") && !json_is(json_at(position, "speed"), "0.0");
}
static void read_from(const char *context)
{
    struct spotify_item from = {0};
    if (context && *context == '{') read_item(context, &from);
    COPY(player_now.from, from.name);
}
static void read_options(const char *options)
{
    if (!options) return;
    const char *repeat = json_at(options, "repeat");
    player_now.shuffle = json_is(json_at(options, "shuffle"), "true");
    player_now.repeat = json_is(repeat, "track") ? SPOTIFY_ONE : json_is(repeat, "context") ? SPOTIFY_ALL : SPOTIFY_ONCE;
}
static void read_queue(const char *entry)
{
    p.next_count = 0;
    ++player_changes;
    for (; entry && p.next_count < NEXT; entry = json_next(entry)) read_item(json_at(entry, "item"), &p.next[p.next_count++]);
}

static void mark(const char *path, bool on)
{
    if (!on) unlink(path);
    else close(open(path, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600));
}
static void heard(const char *text)
{
    struct spotify_now *n = &player_now;
    if (!json_good(text)) return;
    const char *type = json_at(text, "type"), *active = json_at(text, "is_active"), *actions = json_at(text, "available_actions");
#define IS(name) json_is(type, name)
    if (active) {
        p.active = json_is(active, "true");
        p.was_active |= p.active;
    }
    if (IS("auth_state")) {
        bool in = json_is(json_at(text, "logged_in"), "true");
        // Somebody signed it out, or chose it with another account.
        if (in != p.in) mark(PAIRED, in);
        if (in && !p.in) player_say("\"command\":\"get_state\"");
        p.in = in;
    } else if (IS("playback_state")) {
        read_status(json_at(text, "status"));
        read_song(json_at(text, "item"));
        read_from(json_at(text, "context"));
        read_position(json_at(text, "position"));
        read_options(json_at(text, "options"));
        n->next = json_at(actions, "skip_next");
        n->previous = json_at(actions, "skip_prev");
        n->seek = json_at(actions, "seek");
    } else if (IS("track_changed")) read_song(json_at(text, "item"));
    else if (IS("playback_changed")) read_status(json_at(text, "status"));
    else if (IS("context_changed")) read_from(json_at(text, "context"));
    else if (IS("options_changed")) read_options(json_at(text, "options"));
    else if (IS("position_sync")) read_position(json_at(text, "position"));
    else if (IS("queue_changed")) read_queue(json_first(json_at(text, "upcoming")));
    else if (!IS("device_changed")) return;
#undef IS
    if (n->state != SPOTIFY_PLAYS) p.runs = false;
    n->elsewhere = p.was_active && !p.active && *n->item.uri;
    if (n->elsewhere) n->state = SPOTIFY_PAUSED;
    changed();
}

// --- the WebSocket, RFC 6455 ---

static void hang_up(void)
{
    sd_event_source_disable_unref(p.reads);
    p.reads = NULL;
    if (p.fd >= 0) close(p.fd);
    p.fd = -1;
    free(p.data);
    free(p.text);
    p.data = p.text = NULL;
    p.size = p.room = p.text_size = 0;
    p.open = p.in = p.active = p.was_active = p.runs = false;
    p.skew = INT64_MAX;
    p.next_count = 0;
    player_now = (struct spotify_now){0};
    *player_cover = 0;
}
static bool put(int kind, const char *data, size_t n)
{
    unsigned char head[14] = { (unsigned char)(0x80 | kind) }, *mask;
    size_t size = 2;
    if (p.fd < 0 || n > 0xFFFF) return false;
    if (n < 126) head[1] = (unsigned char)(0x80 | n);
    else head[1] = 0x80 | 126, head[2] = (unsigned char)(n >> 8), head[3] = (unsigned char)n, size = 4;
    mask = head + size;
    if (getrandom(mask, 4, 0) != 4) return false;
    size += 4;
    char *frame = malloc(size + n);
    if (!frame) return false;
    memcpy(frame, head, size);
    for (size_t i = 0; i < n; ++i) frame[size + i] = (char)(data[i] ^ mask[i & 3]);
    // It's a few bytes to a program on the same phone. If even these don't fit, it hangs.
    bool sent = send(p.fd, frame, size + n, MSG_NOSIGNAL) == (ssize_t)(size + n);
    free(frame);
    return sent;
}
bool player_say(const char *format, ...)
{
    char text[1024];
    int n = snprintf(text, sizeof text, "{\"type\":\"command\",");
    va_list args;
    va_start(args, format);
    n += vsnprintf(text + n, sizeof text - (size_t)n, format, args);
    va_end(args);
    if (!p.open || n + 2 > (int)sizeof text) return false;
    text[n++] = '}';
    return put(1, text, (size_t)n);
}

// Takes one frame off the front. 0 if it isn't whole yet, -1 if this is no WebSocket.
static long frame(void)
{
    const unsigned char *d = (const unsigned char *)p.data;
    size_t head = 2, n;
    if (p.size < 2) return 0;
    bool last = d[0] & 0x80;
    int kind = d[0] & 15;
    n = d[1] & 127;
    if (d[1] & 0x80 || d[0] & 0x70) return -1;
    size_t more = n == 126 ? 2 : n == 127 ? 8 : 0;
    if (p.size < head + more) return 0;
    if (more) n = 0;
    for (size_t i = 0; i < more; ++i) n = n << 8 | d[head + i];
    head += more;
    if (n > MOST) return -1;
    if (p.size < head + n) return 0;
    char *body = p.data + head;
    if (kind == 8) return -1;
    if (kind == 9) put(10, body, n);
    if (kind > 2) return (long)(head + n);
    if (p.text_size + n > MOST) return -1;
    char *text = realloc(p.text, p.text_size + n + 1);
    if (!text) return -1;
    memcpy(text + p.text_size, body, n);
    text[p.text_size += n] = 0;
    p.text = text;
    if (last) {
        p.text = NULL;
        p.text_size = 0;
        heard(text);
        free(text);
    }
    return (long)(head + n);
}
static void broken(void)
{
    // Without this nothing can be done with it, so it starts again.
    hang_up();
    if (p.child) kill(p.child, SIGTERM);
    changed();
}
static int reads(sd_event_source *source, int fd, uint32_t events, void *ctx)
{
    (void)source, (void)events, (void)ctx;
    if (p.room - p.size < 4096) {
        size_t room = p.room * 2 + 8192;
        char *more = room > MOST * 2 + 16384 ? NULL : realloc(p.data, room);
        if (!more) return broken(), 0;
        p.data = more, p.room = room;
    }
    ssize_t n = recv(fd, p.data + p.size, p.room - p.size - 1, MSG_DONTWAIT);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
    if (n <= 0) return broken(), 0;
    p.data[p.size += (size_t)n] = 0;
    long used = 1;
    if (!p.open) {
        char *end = strstr(p.data, "\r\n\r\n");
        if (!end) return p.size > 8192 ? broken() : (void)0, 0;
        if (strncmp(p.data, "HTTP/1.1 101 ", 13)) return broken(), 0;
        p.open = true;
        p.size -= (size_t)(end + 4 - p.data);
        memmove(p.data, end + 4, p.size);
    }
    while (p.size && (used = frame()) > 0) memmove(p.data, p.data + used, p.size -= (size_t)used);
    if (used < 0) broken();
    return 0;
}

static int looks(sd_event_source *source, uint64_t when, void *ctx)
{
    (void)source, (void)when, (void)ctx;
    char text[16] = {0};
    int file = open(PORT, O_RDONLY | O_CLOEXEC), port = 0;
    if (file >= 0) {
        (void)!read(file, text, sizeof text - 1);
        close(file);
        port = atoi(text);
    }
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    static const char hello[] = "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                "Sec-WebSocket-Key: b3BlbmZsaXAgaXMgaGVyZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
    // On the same phone this connects at once or not at all.
    if (port <= 0 || port > 65535 || (p.fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0)) < 0 || connect(p.fd, (struct sockaddr *)&to, sizeof to) ||
        send(p.fd, hello, sizeof hello - 1, MSG_NOSIGNAL) != sizeof hello - 1 || sd_event_add_io(loop, &p.reads, p.fd, EPOLLIN, reads, NULL) < 0) {
        hang_up();
        timer(&p.looks, LOOK_MS, looks);
    }
    return 0;
}

// --- the program ---

static pid_t launch(const char *const *args, int in)
{
    pid_t child = fork();
    if (child) return child;
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    if (in >= 0) dup2(in, 0);
    setenv("LD_LIBRARY_PATH", SPOTIFY_LIBS, 1);
    setenv("HOME", SPOTIFY_FOLDER, 1);
    execv(args[0], (char *const *)args);
    _exit(127);
}

static void clear(int at, const char *name)
{
    int fd = openat(at, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    DIR *folder = fd < 0 ? NULL : fdopendir(fd);
    for (struct dirent *e; folder && (e = readdir(folder));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (unlinkat(fd, e->d_name, 0)) clear(fd, e->d_name);
    }
    if (folder) closedir(folder);
    unlinkat(at, name, AT_REMOVEDIR);
}

static int ended(sd_event_source *source, const siginfo_t *how, void *ctx)
{
    (void)source, (void)ctx;
    void (*then)(int) = p.ended, (*again)(int) = p.again;
    p.child = 0;
    p.ended = p.again = NULL;
    sd_event_source_disable_unref(p.ends);
    p.ends = NULL;
    timer(&p.looks, -1, NULL);
    timer(&p.kills, -1, NULL);
    hang_up();
    if (p.wipe) clear(AT_FDCWD, DATA);
    p.wipe = false;
    if (then) then(how->si_code == CLD_EXITED ? how->si_status : 1);
    if (again) player_start(again);
    changed();
    return 0;
}
void player_start(void (*then)(int code))
{
    static const char *const args[] = { BUILD_PROGRAM, "-n", SPOTIFY_DEVICE, "-D", DATA, "-C", DATA "/cache", "-z", "100", "-i", "100",
                                        "-w", "127.0.0.1:0", "--integrator-name", "OpenFlip", NULL };
    if (p.child) {
        if (!p.ended) p.again = then;
        return;
    }
    mkdir(DATA, 0700);
    unlink(PORT);
    p.child = launch(args, -1);
    if (p.child < 0 || sd_event_add_child(loop, &p.ends, p.child, WEXITED, ended, NULL) < 0) abort();
    p.ended = then;
    timer(&p.looks, LOOK_MS, looks);
}
static int kills(sd_event_source *source, uint64_t when, void *ctx)
{
    (void)source, (void)when, (void)ctx;
    if (p.child) kill(p.child, SIGKILL);
    return 0;
}
void player_stop(void)
{
    p.again = NULL;
    if (!p.child || !p.ended) return;
    p.ended = NULL;
    timer(&p.looks, -1, NULL);
    hang_up();
    kill(p.child, SIGTERM);
    timer(&p.kills, BYE_MS, kills);
    changed();
}

// --- the key and the account ---

static int key_kept(sd_event_source *source, const siginfo_t *how, void *ctx)
{
    (void)source, (void)ctx;
    bool good = how->si_code == CLD_EXITED && !how->si_status;
    if (good) mark(KEYED, true);
    p.keyed(good);
    return 0;
}
// Over a pipe, as everybody could read it in the command line.
void player_key(const char *key, void (*done)(bool good))
{
    static const char *const args[] = { BUILD_PROGRAM, "setup-api-key", "-D", DATA, NULL };
    int in[2];
    size_t n = strlen(key);
    mkdir(DATA, 0700);
    if (pipe2(in, O_CLOEXEC)) abort();
    bool wrote = write(in[1], key, n) == (ssize_t)n && write(in[1], "\n", 1) == 1;
    close(in[1]);
    p.keyed = done;
    pid_t child = launch(args, in[0]);
    close(in[0]);
    if (!wrote || child < 0 || sd_event_add_child(loop, NULL, child, WEXITED, key_kept, NULL) < 0) abort();
}

void player_unkey(void) { mark(KEYED, false); }
void player_unpair(void) { mark(PAIRED, false); }
void player_forget(void)
{
    player_stop();
    mark(KEYED, false);
    mark(PAIRED, false);
    if (p.child) p.wipe = true;
    else clear(AT_FDCWD, DATA);
}
