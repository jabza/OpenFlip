// Exercise the production transport and manifest without starting a browser.
#define _GNU_SOURCE
#define OPENFLIP_TOOL_HOST_TEST
#include <sys/socket.h>
// The kernel refuses a packet while its memory is full.
static int refusals, refusal;
static ssize_t try_send(int fd, const void *data, size_t size, int flags);
#define send try_send
#include "../../native/web/tool-host.c"
#undef send
static ssize_t try_send(int fd, const void *data, size_t size, int flags)
{
    if (refusals && refusals--) { errno = refusal; return -1; }
    return send(fd, data, size, flags);
}
#include <assert.h>
#include <stdio.h>

static void packet(int fd, const void *bytes, size_t n)
{
    assert(send(fd, bytes, n, MSG_DONTWAIT | MSG_NOSIGNAL) == (ssize_t)n);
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
            assert(allowed(a->url) && (!a->here || (profile->location && allowed(a->here))));
        }
    }
    profile = lookup((const uint8_t *)"whatsapp", 8);
    assert(profile && !strcmp(profile->id, "whatsapp"));
    assert(allowed(profile->url) && allowed("https://web.whatsapp.com/chat?q=1"));
    const char *blocked[] = {
        NULL, "", "about:blank", "javascript:window.alert(1)", "file:///etc/passwd",
        "http://web.whatsapp.com/", "https://user@web.whatsapp.com/", "https://web.whatsapp.com",
        "https://web.whatsapp.com:8443/", "https://web.whatsapp.com.other.example/",
        "https://web.whatsapp.com@other.example/", "https://en.wikipedia.org/"
    };
    for (size_t i = 0; i < G_N_ELEMENTS(blocked); i++) assert(!allowed(blocked[i]));
    profile = lookup((const uint8_t *)"uber", 4);
    assert(profile && allowed("https://m.uber.com/go/home") && allowed("https://auth.uber.com/"));
    assert(!allowed("http://m.uber.com/") && !allowed("https://auth.uber.com.example.org/"));
    assert(!allowed("https://m.uber.com@other.example/") && !allowed("https://web.whatsapp.com/"));
    profile = lookup((const uint8_t *)"wikipedia", 9);
    assert(profile && allowed("https://en.wikipedia.org/wiki/Linux") && !allowed("https://web.whatsapp.com/"));
    // The saved copy in a test image has no address of its own.
    profile = lookup((const uint8_t *)"saved", 5);
    assert(profile == &saved && allowed("about:blank") && !allowed("https://en.wikipedia.org/"));
    assert(permitted_key(HS_UP) && permitted_key(HS_OK) && permitted_key(HS_DIGIT_9) && permitted_key(HS_HOLD_0));
    assert(permitted_key(WEB_SHOW) && permitted_key(WEB_HIDE) && permitted_key(HS_STAR) && permitted_key(HS_HASH));
    profile = lookup((const uint8_t *)"offline", 7);
    assert(profile == &offline && allowed("about:blank"));
    assert(!allowed("about:blank#redirect") && !allowed("https://web.whatsapp.com/"));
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
    profile = lookup((const uint8_t *)"whatsapp", 8);
    assert(may_locate("https://web.whatsapp.com") == REFUSE);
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
        profile = lookup((const uint8_t *)"uber", 4);
        g_autofree char *phone = agent_for(webkit[i], "armv7l");
        assert(!strcmp(phone, "Mozilla/5.0 (Linux; armv7l) " ENGINE "Mobile Safari/605.1.15"));
        profile = lookup((const uint8_t *)"whatsapp", 8);
        g_autofree char *known = agent_for(webkit[i], "armv7l");
        assert(!strcmp(known, "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15) " ENGINE "Safari/605.1.15"));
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
    assert(path && g_str_has_suffix(path, "/whatsapp"));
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
    static const char bad[ID_LIMIT + 1] = "whatsapp";
    const char *ids[] = { "WhatsApp", "whatsapp\n", "https://web.whatsapp.com/", "unknown" };
    for (size_t i = 0; i < G_N_ELEMENTS(ids); i++) {
        packet(peer, ids[i], strlen(ids[i]));
        assert(!handshake(fd));
    }
    packet(peer, bad, sizeof(bad));
    assert(!handshake(fd));
    packet(peer, bad, 9); // Embedded NUL.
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
    assert(!stopped && output_watch && queued);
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
    static uint8_t got[FRAME_SIZE];
    for (unsigned i = 0; i < queued; i++) {
        assert(receive(peer, got, sizeof(got)) == FRAME_SIZE);
        for (size_t j = 0; j < sizeof(got); j++) assert(got[j] == 0x12);
    }
    assert(g_main_context_iteration(NULL, FALSE));
    assert(!output_watch && !stopped && g_queue_is_empty(&texts) && !frame_rows);
    const char *const said[] = { "p90", "qcSure?", "qaReally" };
    for (size_t i = 0; i < G_N_ELEMENTS(said); ++i)
        assert(receive(peer, got, sizeof got) == (ssize_t)strlen(said[i]) && !memcmp(got, said[i], strlen(said[i])));
    const ssize_t page = WEB_PAGE_H * WEB_WIDTH * (ssize_t)sizeof *frame;
    assert(receive(peer, got, sizeof(got)) == page && !memcmp(got, frame, (size_t)page));
    assert(receive(peer, got, sizeof(got)) == -1 && errno == EAGAIN);

    // Full memory delays a picture and a text, and ends nothing.
    const int full[] = { ENOBUFS, ENOMEM };
    for (size_t i = 0; i < G_N_ELEMENTS(full); ++i) {
        refusal = full[i];
        refusals = 3;
        say(fd, g_strdup("p50"));
        frame[0] = (uint16_t)(0x3300 + i);
        publish(fd, WEB_PAGE_H);
        assert(!stopped && output_watch && receive(peer, got, sizeof got) == -1);
        while (output_watch) g_main_context_iteration(NULL, TRUE);
        assert(!stopped && !refusals && receive(peer, got, sizeof got) == 3 && !memcmp(got, "p50", 3));
        assert(receive(peer, got, sizeof got) == page && !memcmp(got, frame, (size_t)page));
    }
    // So does a shell that has no room for the picture left when memory comes back.
    for (queued = 0; !output_watch && queued < 16; queued += !output_watch) publish(fd, WEB_HEIGHT);
    refusals = 1;
    for (unsigned i = 0; i < queued; i++) assert(receive(peer, got, sizeof got) == FRAME_SIZE);
    while (output_watch) g_main_context_iteration(NULL, TRUE);
    assert(!stopped && !refusals && receive(peer, got, sizeof got) == FRAME_SIZE);

    // A long text ends at a whole character.
    GString *rows = g_string_new("qa");
    while (rows->len <= WEB_TEXT_MAX) g_string_append(rows, "\u00e9");
    say(fd, g_string_free(rows, FALSE));
    ssize_t n = receive(peer, got, sizeof got);
    assert(n > WEB_TEXT_MAX - 2 && n <= WEB_TEXT_MAX && g_utf8_validate((char *)got, n, NULL));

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
    policies();
    identities();
    places_for();
    waiting();
    session_paths(argv[1]);
    protocol();
    puts("OPENFLIP_TOOL_HOST_PROTOCOL_OK");
}
