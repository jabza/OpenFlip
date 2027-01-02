// A page for the owner's computer, as keys of 32 letters and more are no fun on a
// keypad. It's there only while the phone shows its address and code, only on
// Wi-Fi, and only for who knows the code: everything is under /CODE.
#define _GNU_SOURCE
#include "service.h"
#include "text.h"
#include <arpa/inet.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>

enum { FIRST_PORT = 8080, PORTS = 10, GUESTS = 6, ASKED = 8192, PAGE = 16384, HURRY_MS = 15000, LOOK_MS = 3000, TRIES = 5, ENOUGH = 30 };

static struct {
    bool open, joined;
    int fd, tries, guesses;
    char wifi[16], address[40], code[8];
    const char *wrong;          // With what was sent last
    sd_event_source *comes, *looks;
    struct guest {
        int fd;
        size_t size;
        char asked[ASKED];
        sd_event_source *reads, *hurries;
    } *guests[GUESTS];
} s = { .fd = -1 };

bool setup_joined(void) { return s.joined; }
const char *setup_address(void) { return s.address; }
const char *setup_code(void) { return s.code; }
void setup_say(const char *wrong) { s.wrong = wrong; }

static void new_code(void)
{
    unsigned n;
    // Every code is as likely as any other, but for one in some thousands.
    if (getrandom(&n, sizeof n, 0) != sizeof n) abort();
    snprintf(s.code, sizeof s.code, "%06u", n % 1000000);
    s.tries = 0;
}

// --- the page ---

static const char head[] =
    "<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'><title>OpenFlip and Spotify</title>"
    "<style>:root{color-scheme:light dark}body{font:17px/1.5 system-ui,sans-serif;max-width:36em;margin:2em auto;padding:0 1em}"
    "ol{padding:0;list-style:none}li{border-top:1px solid #8886;padding:1em 0}li.later{opacity:.5}h1{font-size:1.5em}h2{font-size:1.1em;margin:0}"
    "input{font:inherit;width:100%;box-sizing:border-box;padding:.6em;margin:.5em 0}button{font:inherit;font-weight:600;padding:.6em 1.4em}"
    "code{background:#8883;padding:.15em .4em;border-radius:.3em;overflow-wrap:anywhere}.wrong{color:#d33;font-weight:600}</style>";

static void page_add(char *page, const char *format, ...) __attribute__((format(printf, 2, 3)));
static void page_add(char *page, const char *format, ...)
{
    size_t n = strlen(page);
    va_list args;
    va_start(args, format);
    vsnprintf(page + n, PAGE - n, format, args);
    va_end(args);
}
static void page_link(char *page, const char *url)
{
    size_t n = strlen(page);
    for (; *url && n + 6 < PAGE; ++url) {
        if (*url == '&') n += (size_t)snprintf(page + n, PAGE - n, "&amp;");
        else if (*url != '\'' && *url != '<') page[n++] = *url;
    }
    page[n] = 0;
}
// Tells the browser to look again.
static void stamp(char *out, size_t size)
{
    struct setup_now now = service_setup();
    snprintf(out, size, "%d%d%d%d.%d.%d", now.done[0], now.done[1], now.done[2], now.done[3], now.percent < 0 ? -1 : now.percent / 5, now.trouble);
}

static void write_step(char *page, int step)
{
    static const char field[] = "<form method=post><input name=%d required autocomplete=off autocapitalize=off spellcheck=false placeholder='%s'><button>Next</button></form>";
    char url[1024];
    switch (step) {
    case SPOTIFY_KEY:
        page_add(page, "<p>Spotify's own player makes the sound, and it wants a key of yours. Open <a target=_blank rel=noreferrer href='https://developer.spotify.com/dashboard/soloist'>"
            "Soloist API Key</a> at Spotify, sign in with your Premium account, generate a key and copy it. The key is only yours: don't pass it on.");
        page_add(page, field, step, "Soloist API key");
        break;
    case SPOTIFY_APP:
        page_add(page, "<p>This lets the phone search and show your playlists. Open <a target=_blank rel=noreferrer href='https://developer.spotify.com/dashboard/create'>"
            "Create app</a> at Spotify and fill in:<ul><li style='border:0;padding:0'>App name and description: whatever you like, such as OpenFlip. Website: nothing<li style='border:0;padding:0'>Redirect URI: "
            "<code>http://127.0.0.1:8888/openflip</code>, then Add<li style='border:0;padding:0'>If it asks which API: Web API</ul><p>Save it, and copy the Client ID from its page. The secret isn't needed.");
        page_add(page, field, step, "Client ID");
        break;
    case SPOTIFY_PERMIT:
        web_permit_address(url, sizeof url);
        page_add(page, "<p>Open <a target=_blank rel=noreferrer href='");
        page_link(page, url);
        page_add(page, "'>Spotify's question</a> and agree. Spotify then sends the browser to <code>http://127.0.0.1:8888</code>, which means this computer. "
            "Nothing is there, so the browser says that it can't open the page. <b>That's as it should be:</b> Spotify's answer is in the address itself."
            "<p>Click on the address at the top of the browser, copy all of it, come back here and paste it. That hands the answer to the phone.");
        page_add(page, field, step, "http://127.0.0.1:8888/openflip?code=\xe2\x80\xa6");
        break;
    case SPOTIFY_CHOOSE:
        page_add(page, "<p>Open Spotify on a phone or a computer in this Wi-Fi and play something. Tap its sign for devices and choose <b>" SPOTIFY_DEVICE "</b>. "
            "It can take a minute until it's in the list.");
        break;
    }
}
static void write_page(char *page)
{
    static const char *const names[] = { "Player key", "Client ID", "Permission", "Choose this phone" };
    struct setup_now now = service_setup();
    int step = 0;
    char state[40];
    while (step < SPOTIFY_STEPS && now.done[step]) ++step;
    page_add(page, "%s<h1>Spotify on your OpenFlip phone</h1>", head);
    if (now.trouble) {
        static const char *const troubles[] = {
            [SPOTIFY_FINE] = "", [SPOTIFY_OFFLINE] = "The phone can't reach Spotify.", [SPOTIFY_BUSY] = "Spotify asks for a break. Try again in some minutes.",
            [SPOTIFY_REFUSED] = "Spotify had a problem. Try again.", [SPOTIFY_NO_PREMIUM] = "This account doesn't have Spotify Premium.",
            [SPOTIFY_OLD] = "The player is too old.", [SPOTIFY_SILENT] = "The player doesn't start on the phone.", [SPOTIFY_FULL] = "The phone is full. It needs 60 MB for the player."
        };
        page_add(page, "<p class=wrong>%s", troubles[now.trouble]);
    }
    if (s.wrong) page_add(page, "<p class=wrong>%s", s.wrong);
    if (step == SPOTIFY_STEPS) page_add(page, "<p>It's ready. You can close this page.");
    else {
        page_add(page, "<ol>");
        for (int i = 0; i < SPOTIFY_STEPS; ++i) {
            page_add(page, "<li%s><h2>%d. %s%s</h2>", i > step ? " class=later" : "", i + 1, names[i], now.done[i] ? " \xe2\x9c\x93" : "");
            if (i == step) write_step(page, i);
        }
        page_add(page, "</ol>");
    }
    if (now.percent >= 0) page_add(page, "<p>The phone is getting the player from Spotify: %d %%", now.percent);
    stamp(state, sizeof state);
    page_add(page, "<script>setInterval(()=>fetch('/%s/now').then(r=>r.ok?r.text():'').then(t=>{let i=document.querySelector('input');if(t&&t!='%s'&&!(i&&i.value))location.replace('/%s')}).catch(()=>{}),2000)</script>",
        s.code, state, s.code);
}

// --- HTTP ---

static int looks(sd_event_source *source, uint64_t at, void *ctx);
static void leave(struct guest *g)
{
    for (int i = 0; i < GUESTS; ++i) if (s.guests[i] == g) s.guests[i] = NULL;
    sd_event_source_disable_unref(g->reads);
    timer(&g->hurries, -1, NULL);
    sd_event_source_disable_unref(g->hurries);
    close(g->fd);
    explicit_bzero(g->asked, sizeof g->asked);
    free(g);
}
static void reply(struct guest *g, const char *status, const char *more, const char *type, const char *body)
{
    char head_lines[512];
    int n = snprintf(head_lines, sizeof head_lines, "HTTP/1.1 %s\r\nContent-Type: %s; charset=utf-8\r\nContent-Length: %zu\r\nConnection: close\r\n"
                     "Cache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nX-Content-Type-Options: nosniff\r\nContent-Security-Policy: default-src 'none'; "
                     "style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'; form-action 'self'; frame-ancestors 'none'\r\n%s\r\n", status, type, strlen(body), more);
    // All of it fits into the socket's own buffer, so nobody can keep us waiting.
    int room = 64 << 10;
    setsockopt(g->fd, SOL_SOCKET, SO_SNDBUF, &room, sizeof room);
    if (send(g->fd, head_lines, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT | MSG_MORE) == n) (void)!send(g->fd, body, strlen(body), MSG_NOSIGNAL | MSG_DONTWAIT);
    shutdown(g->fd, SHUT_WR);
}
static void redirect(struct guest *g)
{
    char where[40];
    snprintf(where, sizeof where, "Location: /%s\r\n", s.code);
    reply(g, "303 See Other", where, "text/plain", "");
}

static int digit(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }
// The form's only field. Its name is the step's number.
static void take(const char *form)
{
    char text[2048];
    size_t n = 0;
    int step = *form - '0';
    if (step < 0 || step >= SPOTIFY_CHOOSE || form[1] != '=') return;
    for (form += 2; *form && *form != '&' && n + 1 < sizeof text; ++form) {
        char c = *form == '+' ? ' ' : *form;
        if (c == '%' && digit(form[1]) >= 0 && digit(form[2]) >= 0) c = (char)(digit(form[1]) << 4 | digit(form[2])), form += 2;
        // Copied with a space or a new line around it
        if (c > ' ' && c < 127) text[n++] = c;
    }
    text[n] = 0;
    s.wrong = service_take((enum spotify_step)step, text);
    explicit_bzero(text, sizeof text);
}

static void answer(struct guest *g, const char *body)
{
    bool post = !strncmp(g->asked, "POST /", 6);
    const char *path = g->asked + (post ? 6 : 5);
    size_t n = strcspn(path, " ?");
    if (!post && strncmp(g->asked, "GET /", 5)) reply(g, "405 Method Not Allowed", "", "text/plain", "");
    else if (!n) {
        // The address without the code, or the form of this very page
        const char *code = path[0] == '?' && !strncmp(path, "?c=", 3) ? path + 3 : NULL;
        if (code && strspn(code, "0123456789") == 6) {
            char where[32];
            snprintf(where, sizeof where, "Location: /%.6s\r\n", code);
            return reply(g, "303 See Other", where, "text/plain", "");
        }
        char page[PAGE] = "";
        page_add(page, "%s<h1>Spotify on your OpenFlip phone</h1><form><p>The phone shows a code of six digits:<input name=c required inputmode=numeric pattern='[0-9]{6}' maxlength=6 autocomplete=off autofocus><button>Next</button></form>", head);
        reply(g, "200 OK", "", "text/html", page);
    } else if (!strncmp(path, "favicon.ico", 11)) reply(g, "404 Not Found", "", "text/plain", "");
    else if (n < 6 || strncmp(path, s.code, 6) || (n > 6 && path[6] != '/')) {
        // Who guesses gets another code to guess at, and the owner sees that on the
        // phone. After some of these the page is gone until the owner opens it again.
        if (++s.guesses >= ENOUGH) timer(&s.looks, 0, looks);
        if (++s.tries >= TRIES) new_code(), s.joined = false, changed();
        char page[PAGE] = "";
        page_add(page, "%s<h1>Spotify on your OpenFlip phone</h1><p class=wrong>That isn't the code on the phone.<p><a href='/'>Try again</a>", head);
        reply(g, "403 Forbidden", "", "text/html", page);
    } else if (post) {
        take(body);
        redirect(g);
    } else if (!strncmp(path + 6, "/now", 4)) {
        char state[40];
        stamp(state, sizeof state);
        reply(g, "200 OK", "", "text/plain", state);
    } else {
        char page[PAGE] = "";
        s.tries = 0;
        if (!s.joined) s.joined = true, changed();
        write_page(page);
        reply(g, "200 OK", "", "text/html", page);
    }
}

static int reads(sd_event_source *source, int fd, uint32_t events, void *ctx)
{
    (void)source, (void)events;
    struct guest *g = ctx;
    ssize_t n = recv(fd, g->asked + g->size, sizeof g->asked - 1 - g->size, MSG_DONTWAIT);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
    if (n <= 0) return leave(g), 0;
    g->asked[g->size += (size_t)n] = 0;
    char *body = strstr(g->asked, "\r\n\r\n");
    if (!body) return g->size + 1 == sizeof g->asked ? leave(g) : (void)0, 0;
    char *length = strcasestr(g->asked, "\r\nContent-Length:");
    size_t wanted = length && length < body ? strtoul(length + 17, NULL, 10) : 0;
    body += 4;
    if (strlen(body) < wanted && g->size + 1 < sizeof g->asked) return 0;
    answer(g, body);
    leave(g);
    return 0;
}
static int hurries(sd_event_source *source, uint64_t at, void *ctx)
{
    (void)source, (void)at;
    leave(ctx);
    return 0;
}
static int comes(sd_event_source *source, int fd, uint32_t events, void *ctx)
{
    (void)source, (void)events, (void)ctx;
    int i = 0, guest = accept4(fd, NULL, NULL, SOCK_CLOEXEC);
    while (i < GUESTS && s.guests[i]) ++i;
    struct guest *g = i < GUESTS && guest >= 0 ? calloc(1, sizeof *g) : NULL;
    uint64_t now;
    if (!g) return guest < 0 ? 0 : close(guest), 0;
    g->fd = guest;
    s.guests[i] = g;
    sd_event_now(loop, CLOCK_MONOTONIC, &now);
    if (sd_event_add_io(loop, &g->reads, guest, EPOLLIN, reads, g) < 0 ||
        sd_event_add_time(loop, &g->hurries, CLOCK_MONOTONIC, now + HURRY_MS * 1000ULL, 0, hurries, g) < 0) leave(g);
    return 0;
}

static void stop(void)
{
    for (int i = 0; i < GUESTS; ++i) if (s.guests[i]) leave(s.guests[i]);
    sd_event_source_disable_unref(s.comes);
    s.comes = NULL;
    if (s.fd >= 0) close(s.fd);
    s.fd = -1;
    *s.address = *s.wifi = 0;
}
// Wi-Fi comes and goes, and not always with the same address.
static int looks(sd_event_source *source, uint64_t at, void *ctx)
{
    (void)source, (void)at, (void)ctx;
    char wifi[16];
    bool on = s.guesses < ENOUGH && on_wifi(wifi);
    timer(&s.looks, LOOK_MS, looks);
    if (on ? !strcmp(wifi, s.wifi) : !*s.wifi) return 0;
    stop();
    changed();
    if (!on) return 0;
    for (int port = FIRST_PORT; port < FIRST_PORT + PORTS; ++port) {
        struct sockaddr_in here = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
        int yes = 1;
        inet_pton(AF_INET, wifi, &here.sin_addr);
        if ((s.fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0)) < 0) return 0;
        setsockopt(s.fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
        if (!bind(s.fd, (struct sockaddr *)&here, sizeof here) && !listen(s.fd, 4) && sd_event_add_io(loop, &s.comes, s.fd, EPOLLIN, comes, NULL) >= 0) {
            COPY(s.wifi, wifi);
            snprintf(s.address, sizeof s.address, "%s:%d", wifi, port);
            return 0;
        }
        close(s.fd);
        s.fd = -1;
    }
    return 0;
}
void setup_open(bool open)
{
    if (open == s.open) return;
    s.open = open;
    s.joined = false;
    s.wrong = NULL;
    s.guesses = 0;
    if (open) new_code(), looks(NULL, 0, NULL);
    else stop(), timer(&s.looks, -1, NULL);
}
