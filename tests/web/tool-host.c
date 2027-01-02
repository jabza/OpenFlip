// Exercise the production transport and manifest without starting a browser.
#define _GNU_SOURCE
#define OPENFLIP_TOOL_HOST_TEST
#include <sys/socket.h>
// The kernel refuses a packet while its memory is full.
static int accepts, refusals, refusal;      // some packets leave before that
static ssize_t try_send(int fd, const struct msghdr *packet, int flags);
#define sendmsg try_send
#include "../../native/web/tool-host.c"
#undef sendmsg
static size_t largest;      // packet so far
static ssize_t try_send(int fd, const struct msghdr *packet, int flags)
{
    if (accepts) --accepts;
    else if (refusals && refusals--) { errno = refusal; return -1; }
    ssize_t n = sendmsg(fd, packet, flags);
    if (n > (ssize_t)largest) largest = (size_t)n;
    return n;
}
#include "../../native/web/address.h"
#include "../../native/web/client.h"
#include <assert.h>
#include <stdio.h>

// native/when.c has the phone's languages as well. native/trains-test.c looks at the dates.
struct tm when_date(int number)
{
    (void)number;
    return (struct tm){ .tm_year = 127, .tm_mday = 2 };
}

// A place becomes text in an address, and can't add anything else to it.
static void addresses(void)
{
    char url[WEB_URL_MAX];
    struct spot at = { 51.508, -0.1276, "", "" };
    struct address_fill with = { .language = "fr", .text = "\"Heroes\" (album)/2", .here = &at, .to = &at };
    assert(address_fill(url, sizeof url, "https://{lang}.wikipedia.org/wiki/{text}", &with));
    assert(!strcmp(url, "https://fr.wikipedia.org/wiki/%22Heroes%22%20%28album%29%2F2"));
    strcpy(at.name, "Caf\u00e9 \"A\"");
    strcpy(at.address, "1\\2");
    assert(address_fill(url, sizeof url, "{to}|{tolat}|{lon}|{from}|{odd}", &with) && !strcmp(url, "Caf%C3%A9%20-A-%2C%201-2|51.508000|-0.127600|1-2|"));
    with.to = with.here = NULL;
    assert(address_fill(url, sizeof url, "{to}{from}{text}", &with) && !strncmp(url, "%22Heroes", 9));
    // Uber Eats: every length of the address, so every end that Base64 has.
    with.here = &at;
    for (int i = 0; i < 7; ++i) {
        snprintf(at.address, sizeof at.address, "%.*s", i, "ab \"\u00e9");
        assert(address_fill(url, sizeof url, "{feed}", &with));
        g_autofree char *word = g_uri_unescape_string(url, NULL);
        gsize size = 0;
        g_autofree guchar *bytes = g_base64_decode(word, &size);
        g_autofree char *text = g_strndup((char *)bytes, size), *json = g_uri_unescape_string(text, NULL), *again = g_base64_encode(bytes, size);
        char plain[sizeof at.address];
        snprintf(plain, sizeof plain, "%s", at.address);
        for (char *c = plain; *c; ++c) if (*c == '"') *c = '-';
        g_autofree char *want = g_strdup_printf("{\"address\":\"%s\",\"latitude\":51.508000,\"longitude\":-0.127600}", plain);
        if (i != 5) assert(json && !strcmp(json, want));    // half a letter
        assert(!strcmp(again, word));
    }
}

static void packet(int fd, const void *bytes, size_t n)
{
    assert(send(fd, bytes, n, MSG_DONTWAIT | MSG_NOSIGNAL) == (ssize_t)n);
}

// What the shell sees next: the rows of a whole picture in `seen`, 0 for a text in
// `read_text`, or -1 if there is nothing.
static uint16_t seen[WEB_PIXELS];
static char read_text[WEB_TEXT_MAX];
static size_t text_size;
static int look(int peer)
{
    for (;;) {
        int rows = 0;
        switch (web_receive(peer, seen, &rows, read_text, &text_size)) {
        case WEB_PICTURE: return rows;
        case WEB_TEXT: return 0;
        case WEB_WAIT: if (recv(peer, NULL, 0, MSG_PEEK | MSG_DONTWAIT) < 0) return -1; break;
        default: assert(!"the shell would leave");
        }
    }
}

static bool heard(int peer, const char *text)
{
    return !look(peer) && text_size == strlen(text) && !memcmp(read_text, text, text_size);
}

static void policies(void)
{
    profile = lookup((const uint8_t *)"browser", 7);
    assert(profile == &browser && allowed("about:blank"));
    assert(allowed("https://example.net/path") && allowed("https://en.wikipedia.org/"));
    assert(allowed("https://example.org:8443/path?user=name") && allowed("https://[2001:db8::1]/"));
    const char *invalid[] = {
        NULL, "about:blank#other", "file:///x", "http://example.org/", "data:text/plain,f",
        "javascript:alert(1)", "https://", "https:///path", "https://example.org@attacker.test/",
        "https://user:pass@example.org/", "https://example.org:99999/", "https://a b/"
    };
    for (size_t i = 0; i < G_N_ELEMENTS(invalid); ++i) assert(!allowed(invalid[i]));
    // Where each tool starts is somewhere it may go.
    for (size_t i = 0; i < G_N_ELEMENTS(web_tools); ++i) {
        profile = lookup((const uint8_t *)web_tools[i].id, strlen(web_tools[i].id));
        assert(profile == &web_tools[i] && allowed(profile->url) && !allowed("about:blank"));
        for (int j = 0; j < profile->action_count; ++j) {
            const struct web_action *a = &profile->actions[j];
            char url[WEB_URL_MAX];
            static const struct spot from = { 51.5, -0.1, "", "2 \"High\" Street\\" }, to = { -33.9, 151.2, "Caf\u00e9 & #1", "?" };
            static const struct journey there = { .from = "YRK8263", .to = "LDS8487", .who = { .adults = 4, .children = 5, .cards = 9, .card = "NEW" } };
            const struct address_fill with = { "de", "A/B?c=d&\"e\" f", &from, &to, &there };
            assert(!a->url == (a->ask == WEB_TICKETS) && !a->back == (a->ask != WEB_TRAIN));
            if (!a->url) continue;
            assert(address_fill(url, sizeof url, a->url, &with) && allowed(url) && !strpbrk(url, "{}\" \\"));
            assert(!a->back || (address_fill(url, sizeof url, a->back, &with) && allowed(url) && !strpbrk(url, "{}\" \\")));
            assert(!a->here || (profile->location && address_fill(url, sizeof url, a->here, &with) && allowed(url) && !strpbrk(url, "{}\" \\")));
            assert(!a->here || !address_fill(url, 60, a->here, &with));
        }
    }
    profile = lookup((const uint8_t *)"maps", 4);
    assert(profile && !strcmp(profile->id, "maps"));
    assert(allowed(profile->url) && allowed("https://www.openstreetmap.org/search?query=1"));
    const char *blocked[] = {
        NULL, "", "about:blank", "javascript:window.alert(1)", "file:///etc/passwd",
        "http://www.openstreetmap.org/", "https://user@www.openstreetmap.org/", "https://www.openstreetmap.org",
        "https://www.openstreetmap.org:8443/", "https://www.openstreetmap.org.other.example/",
        "https://www.openstreetmap.org@other.example/", "https://en.wikipedia.org/"
    };
    for (size_t i = 0; i < G_N_ELEMENTS(blocked); i++) assert(!allowed(blocked[i]));
    profile = lookup((const uint8_t *)"uber", 4);
    assert(profile && allowed("https://m.uber.com/go/home") && allowed("https://auth.uber.com/"));
    assert(!allowed("http://m.uber.com/") && !allowed("https://auth.uber.com.example.org/"));
    assert(!allowed("https://m.uber.com@other.example/") && !allowed("https://www.openstreetmap.org/"));
    profile = lookup((const uint8_t *)"wikipedia", 9);
    assert(profile && allowed("https://en.wikipedia.org/wiki/Linux") && !allowed("https://www.openstreetmap.org/"));
    // The saved copy in a test image has no address of its own.
    profile = lookup((const uint8_t *)"saved", 5);
    assert(profile == &saved && allowed("about:blank") && !allowed("https://en.wikipedia.org/"));
    assert(permitted_key(HS_UP) && permitted_key(HS_OK) && permitted_key(HS_DIGIT_9) && permitted_key(HS_HOLD_0));
    assert(permitted_key(WEB_SHOW) && permitted_key(WEB_HIDE) && permitted_key(HS_STAR) && permitted_key(HS_HASH) && permitted_key(HS_LEFT_SOFT));
    profile = lookup((const uint8_t *)"offline", 7);
    assert(profile == &offline && allowed("about:blank"));
    assert(!allowed("about:blank#redirect") && !allowed("https://www.openstreetmap.org/"));
    assert(permitted_key(HS_OK) && permitted_key(HS_DIGIT_9) && !permitted_key(WEB_HIDE));
    // Everything else belongs to the shell.
    static const int shells[] = { HS_NONE, HS_BACK, HS_LEFT_SOFT, HS_RIGHT_SOFT, HS_CALL,
                                  HS_POWER, HS_END, HS_CLOSED, HS_TORCH, 255 };
    for (size_t i = 0; i < G_N_ELEMENTS(shells); ++i) assert(!permitted_key((uint8_t)shells[i]));
    assert(local_frame("about:srcdoc") && local_frame("blob:https://a.test/1") && !local_frame("https://a.test/"));
}

// Who may know where the phone is.
static void places_for(void)
{
    profile = lookup((const uint8_t *)"maps", 4);
    assert(may_locate("https://www.openstreetmap.org") == ALLOW);
    assert(may_locate("https://example.org") == REFUSE);
    profile = lookup((const uint8_t *)"wikipedia", 9);
    assert(may_locate("https://en.wikipedia.org") == REFUSE);
    profile = &offline;
    assert(may_locate("https://www.openstreetmap.org") == REFUSE);
    profile = &browser;
    assert(may_locate(NULL) == REFUSE && may_locate("null") == REFUSE);
    located.site = origin("https://example.org/map?q=1");
    assert(!strcmp(located.site, "https://example.org") && !origin("http://example.org/") && !origin(NULL));
    assert(may_locate("https://example.org") == REFUSE);
    located.yes = true;
    assert(may_locate("https://example.org") == ALLOW);
    assert(may_locate("https://www.example.org") == ASK);
    double at[3];
    assert(place_parse("53.479400 -2.245300 30", at) && at[0] == 53.4794 && at[1] == -2.2453 && at[2] == 30);
    static const char *const invalid[] = { "", "1", "1 2", "91 0 5", "0 181 5", "0 0 -1", "nan 0 5", "1 2 3 4", "1 2 3m" };
    for (size_t i = 0; i < G_N_ELEMENTS(invalid); ++i) assert(!place_parse(invalid[i], at));
}

// WebKit's identity for a phone, and for the same engine on a PC.
static void identities(void)
{
#define ENGINE "AppleWebKit/605.1.15 (KHTML, like Gecko) Version/60.5 "
    static const char *const webkit[] = { "Mozilla/5.0 (Linux; like Android 4.4) " ENGINE "Mobile Safari/605.1.15",
                                          "Mozilla/5.0 (X11; Linux x86_64) " ENGINE "Safari/605.1.15" };
    for (size_t i = 0; i < G_N_ELEMENTS(webkit); ++i) {
        g_autofree char *phone = agent_for(webkit[i], "armv7l");
        assert(!strcmp(phone, "Mozilla/5.0 (Linux; armv7l) " ENGINE "Mobile Safari/605.1.15"));
    }
    assert(!agent_for("", "armv7l"));
#undef ENGINE
}

static void session_paths(const char *root)
{
    profile = &offline;
    assert(!profile_dir(root)); // Offline never opens user storage
    profile = &web_tools[0];
    assert(!profile_dir("/") && !profile_dir("relative") && !profile_dir(NULL));
    assert(!profile_dir("/a:/b"));
    g_autofree char *path = profile_dir(root);
    assert(path && g_str_has_suffix(path, "/wikipedia"));
    assert(chmod(path, 0755) == 0 && !profile_dir(root));
    assert(rmdir(path) == 0);
    assert(symlink(root, path) == 0 && !profile_dir(root));
    assert(unlink(path) == 0);
    assert(chmod(root, 0755) == 0 && !profile_dir(root));
    assert(chmod(root, 0700) == 0);
}

static void protocol(void)
{
    int sockets[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, sockets));
    assert(!handshake(sockets[0]));
    close(sockets[0]); close(sockets[1]);
    assert(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sockets));
    int fd = sockets[0], peer = sockets[1];
    static const char bad[ID_LIMIT + 1] = "maps";
    const char *ids[] = { "Maps", "maps\n", "https://www.openstreetmap.org/", "unknown" };
    for (size_t i = 0; i < G_N_ELEMENTS(ids); i++) {
        packet(peer, ids[i], strlen(ids[i]));
        assert(!handshake(fd));
    }
    packet(peer, bad, sizeof(bad));
    assert(!handshake(fd));
    packet(peer, bad, 5); // Embedded NUL.
    assert(!handshake(fd));
    packet(peer, "offline", 7);
    assert(handshake(fd) == &offline && (fcntl(fd, F_GETFD) & FD_CLOEXEC));
    uint8_t keys[] = { HS_UP, HS_DOWN }, key;
    packet(peer, keys, 2);
    assert(receive(fd, &key, 1) == -1 && errno == EPROTO);
    packet(peer, keys, 1);
    assert(receive(fd, &key, 1) == 1 && key == HS_UP);

    // Saturate the peer. Every later rendering replaces the same pending
    // buffer. Only the latest may arrive after the socket drains.
    loop = g_main_loop_new(NULL, FALSE);
    unsigned queued = 0;
    while (!output_watch && queued < 16) {
        memset(frame, 0x12, sizeof(frame));
        publish(fd, WEB_HEIGHT);
        if (!output_watch) ++queued;
    }
    assert(!stopped && output_watch && queued && frame_rows);
    guint watch = output_watch;
    for (unsigned i = 0; i < 100; i++) {
        memset(frame, i, sizeof(frame));
        publish(fd, i < 99 ? WEB_HEIGHT : WEB_PAGE_H);
        assert(output_watch == watch);
    }
    // Texts go first and in order. A newer state takes the place of an old one.
    say(fd, g_strdup("p10"));
    say(fd, g_strdup("qcSure?"));
    say(fd, g_strdup("p90"));
    say(fd, g_strdup("qaReally"));
    assert(output_watch == watch && g_queue_get_length(&texts) == 3);
    for (unsigned i = 0; i < queued; i++) {
        assert(look(peer) == WEB_HEIGHT);
        for (size_t j = 0; j < WEB_PIXELS; j++) assert(seen[j] == 0x1212);
    }
    // The start of the next one may be there already. It never gets to a screen.
    assert(look(peer) == -1);
    assert(g_main_context_iteration(NULL, FALSE));
    assert(!output_watch && !stopped && g_queue_is_empty(&texts) && !frame_rows);
    assert(heard(peer, "p90") && heard(peer, "qcSure?") && heard(peer, "qaReally"));
    const size_t page = WEB_PAGE_H * WEB_WIDTH * sizeof *frame;
    assert(look(peer) == WEB_PAGE_H && !memcmp(seen, frame, page) && look(peer) == -1);
    // The kernel wants memory for a packet in one piece. 16 KiB of it and the rest
    // in pages is the most that it always finds.
    assert(largest <= 16000 + 16 * 4096);

    // Full memory delays a picture and a text, and ends nothing.
    const int full[] = { ENOBUFS, ENOMEM };
    for (size_t i = 0; i < G_N_ELEMENTS(full); ++i) {
        refusal = full[i];
        refusals = 3;
        say(fd, g_strdup("p50"));
        frame[0] = (uint16_t)(0x3300 + i);
        publish(fd, WEB_PAGE_H);
        assert(!stopped && output_watch && look(peer) == -1);
        while (output_watch) g_main_context_iteration(NULL, TRUE);
        assert(!stopped && !refusals && heard(peer, "p50"));
        assert(look(peer) == WEB_PAGE_H && !memcmp(seen, frame, page) && look(peer) == -1);
    }
    // So does a shell that has no room for the picture left when memory comes back.
    for (queued = 0; !output_watch && queued < 16; queued += !output_watch) publish(fd, WEB_HEIGHT);
    refusals = 1;
    for (unsigned i = 0; i < queued; i++) assert(look(peer) == WEB_HEIGHT);
    assert(look(peer) == -1);
    while (output_watch) g_main_context_iteration(NULL, TRUE);
    assert(!stopped && !refusals && look(peer) == WEB_HEIGHT);

    // A newer picture takes the place of one that has half left, from the top.
    accepts = refusals = 1;
    publish(fd, WEB_HEIGHT);
    assert(frame_top == WEB_PART_ROWS && look(peer) == -1);
    memset(frame, 0x21, sizeof frame);
    publish(fd, WEB_HEIGHT);
    while (output_watch) g_main_context_iteration(NULL, TRUE);
    assert(look(peer) == WEB_HEIGHT && !memcmp(seen, frame, sizeof seen) && look(peer) == -1);

    // The shell takes no part that isn't whole rows or lies outside of the page.
    struct { struct web_part part; uint16_t row[WEB_WIDTH]; } bad_part[] = {
        { { .top = WEB_HEIGHT }, { 0 } }, { { .last = 1, .top = 65535 }, { 0 } },
        { { .last = 1, .top = 299 }, { 0 } }, { { .top = 0 }, { 0 } }
    };
    for (size_t i = 0; i < G_N_ELEMENTS(bad_part); ++i) {
        int rows;
        packet(fd, &bad_part[i], sizeof bad_part[i] - (i == 3));
        assert(web_receive(peer, seen, &rows, read_text, &text_size) == WEB_ERROR && errno == EPROTO);
        assert(recv(peer, read_text, sizeof read_text, 0) > 0);
    }

    // A long text ends at a whole character.
    GString *rows = g_string_new("qa");
    while (rows->len <= WEB_TEXT_MAX) g_string_append(rows, "\u00e9");
    say(fd, g_string_free(rows, FALSE));
    assert(!look(peer) && text_size > WEB_TEXT_MAX - 2 && text_size <= WEB_TEXT_MAX &&
           g_utf8_validate(read_text, (gssize)text_size, NULL));

    close(peer);
    assert(!receive(fd, &key, 1));
    publish(fd, WEB_HEIGHT); // MSG_NOSIGNAL protects the service on peer loss.
    assert(stopped && !failed && !output_watch);
    close(fd);
    g_main_loop_unref(loop);
}

static void waiting(void)
{
    enum { MIB = 1024 };
    assert(may_wait(150 * MIB * MIB, 128 * MIB, 0) && !may_wait(160 * MIB * MIB, 128 * MIB, 0));
    assert(!may_wait(150 * MIB * MIB, 127 * MIB, 0) && !may_wait(0, 200 * MIB, 200 * MIB));
    // With compressed memory a large page may stay, until that is full too.
    assert(may_wait(300 * MIB * MIB, 64 * MIB, 64 * MIB) && !may_wait(300 * MIB * MIB, 63 * MIB, 64 * MIB));
    assert(!may_wait(300 * MIB * MIB, 200 * MIB, 63 * MIB));
}

int main(int argc, char **argv)
{
    assert(argc == 2 && FRAME_SIZE == 153600);
    addresses();
    policies();
    identities();
    places_for();
    waiting();
    session_paths(argv[1]);
    protocol();
    puts("OPENFLIP_TOOL_HOST_PROTOCOL_OK");
}
