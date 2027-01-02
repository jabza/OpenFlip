// The owner's own account over Spotify's Web API, with the owner's own Client ID.
// The permission is OAuth's for programs that can't keep a secret (PKCE): Spotify
// shows its page in a browser, and what that leads to is worthless without the
// number that only this phone knows.
#define _GNU_SOURCE
#include "json.h"
#include "service.h"
#include "text.h"
#include <ctype.h>
#include <curl/curl.h>
#include <fcntl.h>
#include <openssl/evp.h>
#include <openssl/sha.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <unistd.h>

#define ACCOUNT "account"
#define BACK "http://127.0.0.1:8888/openflip" // Nothing is there. The owner copies the address
#define SCOPES "user-library-read+user-library-modify+playlist-read-private+user-read-playback-state" \
               "+user-modify-playback-state+user-read-recently-played"
enum { WAITING = 16, MOST = 4 << 20, TOKEN = 2048 };

struct question {
    char method[8], path[512];
    char *body;
    web_done done;
    void *ctx;
    bool again;                 // The second time
};
static struct {
    char client[64], refresh[TOKEN], user[SPOTIFY_NAME];
    char access[TOKEN];
    int64_t access_until, busy_until, answered;
    char verifier[48], state[24];
    bool refreshing, expired;
    unsigned life;              // Another one after everything was forgotten
    void (*permitted)(enum spotify_trouble);
    struct question *waiting[WAITING];
    int count;
} w;

bool web_has_client(void) { return *w.client; }
bool web_signed_in(void) { return *w.refresh && !w.expired; }
bool web_expired(void) { return w.expired; }
const char *web_user(void) { return w.user; }
bool web_answers(void) { return w.answered && clock_ms() - w.answered < 60000; }

// --- the file ---

static void keep(void)
{
    char text[TOKEN + 256];
    int n = snprintf(text, sizeof text, "client %s\nrefresh %s\nuser %s\n", w.client, w.refresh, w.user);
    keep_file(ACCOUNT, text, (size_t)n);
    explicit_bzero(text, sizeof text);
}
void web_start(void)
{
    char text[TOKEN + 256] = {0};
    int fd = open(SPOTIFY_FOLDER "/" ACCOUNT, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    (void)!read(fd, text, sizeof text - 1);
    close(fd);
    char *rest = text;
    for (char *line; (line = strsep(&rest, "\n"));) {
        char *value = strchr(line, ' ');
        if (!value) continue;
        *value++ = 0;
        if (!strcmp(line, "client")) COPY(w.client, value);
        if (!strcmp(line, "refresh")) COPY(w.refresh, value);
        if (!strcmp(line, "user")) COPY(w.user, value);
    }
    explicit_bzero(text, sizeof text);
}

// --- questions ---

static void answer(struct question *q, enum spotify_trouble trouble, int status, const char *body)
{
    q->done(trouble, status, body, q->ctx);
    free(q->body);
    free(q);
}
static void ask_it(struct question *q);
static void renew(void);

static void answered(int status, const char *body, int wait, void *ctx)
{
    struct question *q = ctx;
    if (!json_good(body)) body = NULL;
    if (status) w.answered = clock_ms();
    if (status == 401 && !q->again && *w.refresh) {
        q->again = true;
        *w.access = 0;
        ask_it(q);
        return;
    }
    enum spotify_trouble trouble = SPOTIFY_FINE;
    if (!status) trouble = SPOTIFY_OFFLINE;
    else if (status == 429) {
        trouble = SPOTIFY_BUSY;
        w.busy_until = clock_ms() + (wait < 1 ? 1 : wait) * 1000LL;
    } else if (status == 403 && json_is(json_at(body, "error/reason"), "PREMIUM_REQUIRED")) trouble = SPOTIFY_NO_PREMIUM;
    else if (status < 200 || status > 299) trouble = SPOTIFY_REFUSED;
    answer(q, trouble, status, body);
}
static void ask_it(struct question *q)
{
    if (!*w.access || clock_ms() > w.access_until) {
        if (w.count == WAITING) answer(q, SPOTIFY_BUSY, 0, NULL);
        else w.waiting[w.count++] = q, renew();
        return;
    }
    char url[sizeof SPOTIFY_API + sizeof q->path];
    snprintf(url, sizeof url, "%s%s", SPOTIFY_API, q->path);
    net_send(&(struct net_ask){ .method = strcmp(q->method, "GET") ? q->method : NULL, .url = url, .body = q->body, .most = MOST,
                                .type = q->body ? "Content-Type: application/json" : NULL, .bearer = w.access }, answered, q);
}

static int refuse(sd_event_source *source, void *ctx)
{
    struct question *q = ctx;
    sd_event_source_unref(source);
    answer(q, q->again ? SPOTIFY_BUSY : SPOTIFY_REFUSED, 0, NULL);
    return 0;
}
void web_ask(const char *method, const char *path, const char *body, web_done done, void *ctx)
{
    struct question *q = calloc(1, sizeof *q);
    if (!q) abort();
    COPY(q->method, method);
    COPY(q->path, path);
    q->body = body ? strdup(body) : NULL;
    q->done = done;
    q->ctx = ctx;
    q->again = clock_ms() < w.busy_until;
    sd_event_source *source;
    if (!web_signed_in() || q->again || strlen(path) >= sizeof q->path) {
        if (sd_event_add_defer(loop, &source, refuse, q) < 0) abort();
    } else ask_it(q);
}

// --- tokens ---

static void go_on(enum spotify_trouble trouble)
{
    struct question *now[WAITING];
    int n = w.count;
    memcpy(now, w.waiting, sizeof now);
    w.count = 0;
    for (int i = 0; i < n; ++i) {
        if (trouble) answer(now[i], trouble, 0, NULL);
        else ask_it(now[i]);
    }
}
static bool take(const char *body)
{
    char fresh[TOKEN];
    if (!json_text(json_at(body, "access_token"), w.access, sizeof w.access)) return false;
    w.access_until = clock_ms() + (json_number(json_at(body, "expires_in"), 3600) - 60) * 1000;
    if (json_text(json_at(body, "refresh_token"), fresh, sizeof fresh) && *fresh && strcmp(fresh, w.refresh)) {
        COPY(w.refresh, fresh);
        keep();
    }
    return *w.access && *w.refresh;
}
static void renewed(int status, const char *body, int wait, void *ctx)
{
    (void)wait;
    if ((uintptr_t)ctx != w.life) return;
    w.refreshing = false;
    if (!json_good(body)) body = NULL;
    if (status == 200 && take(body)) return go_on(SPOTIFY_FINE);
    // Six months are over, or the owner took it back on Spotify's site.
    if (status == 400 && json_is(json_at(body, "error"), "invalid_grant")) w.expired = true, changed();
    go_on(!status ? SPOTIFY_OFFLINE : status == 429 ? SPOTIFY_BUSY : SPOTIFY_REFUSED);
}
static void ask_token(const char *form, net_done done)
{
    net_send(&(struct net_ask){ .url = SPOTIFY_ACCOUNTS "/api/token", .body = form, .most = 64 << 10 }, done, (void *)(uintptr_t)w.life);
}
static void renew(void)
{
    if (w.refreshing) return;
    w.refreshing = true;
    char form[TOKEN * 3 + 256], *token = curl_easy_escape(NULL, w.refresh, 0);
    snprintf(form, sizeof form, "grant_type=refresh_token&refresh_token=%s&client_id=%s", token, w.client);
    curl_free(token);
    ask_token(form, renewed);
    explicit_bzero(form, sizeof form);
}

// --- signing in ---

static void url_base64(char *out, const unsigned char *data, int n)
{
    EVP_EncodeBlock((unsigned char *)out, data, n);
    for (char *c = out; *c; ++c) *c = *c == '+' ? '-' : *c == '/' ? '_' : *c == '=' ? 0 : *c;
}
static void draw(char *out, int n)
{
    unsigned char bytes[32];
    if (getrandom(bytes, (size_t)n, 0) != n) abort();
    url_base64(out, bytes, n);
}

bool good_id(const char *id)
{
    size_t n = strspn(id, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ");
    return n && !id[n];
}
bool web_client(const char *id)
{
    if (strlen(id) != 32 || !good_id(id)) return false;
    if (strcmp(id, w.client)) {
        web_forget();
        COPY(w.client, id);
        keep();
    }
    return true;
}
void web_permit_address(char *out, size_t size)
{
    unsigned char hash[SHA256_DIGEST_LENGTH];
    char challenge[48];
    if (!*w.verifier) draw(w.verifier, 32), draw(w.state, 15);
    SHA256((const unsigned char *)w.verifier, strlen(w.verifier), hash);
    url_base64(challenge, hash, sizeof hash);
    snprintf(out, size, SPOTIFY_ACCOUNTS "/authorize?response_type=code&client_id=%s&scope=" SCOPES "&redirect_uri=" BACK
             "&code_challenge_method=S256&code_challenge=%s&state=%s", w.client, challenge, w.state);
}

static void met(enum spotify_trouble trouble, int status, const char *body, void *ctx)
{
    (void)status, (void)ctx;
    json_text(json_at(body, "id"), w.user, sizeof w.user);
    keep();
    w.permitted(trouble);
}
static void permitted(int status, const char *body, int wait, void *ctx)
{
    (void)wait;
    if ((uintptr_t)ctx != w.life) return;
    if (!json_good(body)) body = NULL;
    if (status != 200 || !take(body)) return w.permitted(status ? SPOTIFY_REFUSED : SPOTIFY_OFFLINE);
    w.expired = false;
    explicit_bzero(w.verifier, sizeof w.verifier);
    *w.state = 0;
    web_ask("GET", "/me", NULL, met, NULL);
}
// The value of "code" or "state", if it's of harmless letters.
static bool value(const char *address, const char *name, char *out, size_t size)
{
    size_t n = strlen(name);
    *out = 0;
    for (const char *c = strchr(address, '?'); c; c = strchr(c, '&')) {
        if (strncmp(++c, name, n) || c[n] != '=') continue;
        c += n + 1;
        size_t length = strspn(c, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-_.~%");
        if (!length || length >= size) return false;
        memcpy(out, c, length);
        out[length] = 0;
        return true;
    }
    return false;
}
bool web_permit(const char *address, void (*done)(enum spotify_trouble))
{
    char code[1024], state[sizeof w.state], form[1536];
    if (!*w.verifier || !value(address, "state", state, sizeof state) || strcmp(state, w.state) || !value(address, "code", code, sizeof code)) return false;
    w.permitted = done;
    snprintf(form, sizeof form, "grant_type=authorization_code&code=%s&redirect_uri=" BACK "&client_id=%s&code_verifier=%s", code, w.client, w.verifier);
    ask_token(form, permitted);
    return true;
}

void web_forget(void)
{
    unsigned life = w.life + 1;
    *w.refresh = 0;
    go_on(SPOTIFY_REFUSED);
    explicit_bzero(&w, sizeof w);
    w.life = life;
    unlink(SPOTIFY_FOLDER "/" ACCOUNT);
}
