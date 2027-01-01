// Exercise the production transport and manifest without starting a browser.
#define OPENFLIP_TOOL_HOST_TEST
#include "../../native/web/tool-host.c"
#include <assert.h>
#include <stdio.h>

static void packet(int fd, const void *bytes, size_t n)
{
    assert(send(fd, bytes, n, MSG_DONTWAIT | MSG_NOSIGNAL) == (ssize_t)n);
}

static void policies(void)
{
    profile = lookup((const uint8_t *)"browser", 7);
    assert(profile == &browser && allowed("about:blank") && permitted_key(HS_RIGHT_SOFT));
    assert(permitted_key(HS_LEFT_SOFT) && permitted_key(HS_HOLD_0) && permitted_key(HS_HOLD_9));
    assert(allowed("https://example.net/path") && allowed("https://en.wikipedia.org/"));
    const char *invalid[] = {
        NULL, "about:blank#other", "file:///x", "http://example.org/", "data:text/plain,f",
        "javascript:alert(1)", "https://", "https:///path", "https://example.org@attacker.test/",
        "https://user:pass@example.org/", "https://example.org:99999/", "https://a b/"
    };
    for (size_t i = 0; i < G_N_ELEMENTS(invalid); ++i) assert(!allowed(invalid[i]));
    char label[BROWSER_COLS + 1];
    assert(browser_address("https://example.org:8443/path?user=secret", label));
    assert(!strcmp(label, "example.org:8443"));
    assert(browser_address("https://a.really.long.and.misleading.host.example.org/", label));
    assert(strlen(label) == BROWSER_COLS && !strncmp(label, "...", 3));
    assert(g_str_has_suffix(label, ".example.org"));
    memset(frame, 0x77, sizeof frame);
    browser_bar(frame, label);
    assert(frame[0] == 0 && frame[BROWSER_BAR * WEB_WIDTH] == 0x7777);
    assert(frame[(BROWSER_BAR - 1) * WEB_WIDTH] == 0x4208);
    uint16_t *line = frame + (BROWSER_BAR - 1) * WEB_WIDTH;
    assert(browser_progress(frame, true, 0.5) && line[119] == 0x37e9 && line[120] == 0x4208);
    assert(!browser_progress(frame, true, 0.5));
    assert(browser_progress(frame, false, 1) && line[119] == 0x4208);
    for (size_t i = BROWSER_BAR * WEB_WIDTH; i < WEB_PIXELS; i++)
        assert(frame[i] == 0x7777);
    profile = lookup((const uint8_t *)"whatsapp", 8);
    assert(!permitted_key(HS_LEFT_SOFT) && !permitted_key(HS_RIGHT_SOFT));
    assert(profile && !strcmp(profile->id, "whatsapp"));
    assert(allowed(profile->url) && allowed("https://web.whatsapp.com/chat?q=1"));
    const char *blocked[] = {
        NULL, "", "about:blank", "javascript:window.alert(1)", "file:///etc/passwd",
        "http://web.whatsapp.com/", "https://user@web.whatsapp.com/",
        "https://web.whatsapp.com:8443/", "https://web.whatsapp.com.other.example/",
        "https://web.whatsapp.com@other.example/", "https://en.wikipedia.org/"
    };
    for (size_t i = 0; i < G_N_ELEMENTS(blocked); i++) assert(!allowed(blocked[i]));
    profile = lookup((const uint8_t *)"wikipedia", 9);
    assert(profile && allowed(profile->url) && allowed("https://en.wikipedia.org/wiki/Linux"));
    assert(!allowed("https://web.whatsapp.com/"));
    profile = lookup((const uint8_t *)"uber", 4);
    assert(profile && !strcmp(profile->url, "https://m.uber.com/"));
    assert(allowed(profile->url) && allowed("https://m.uber.com/go/home"));
    assert(allowed("https://auth.uber.com/"));
    assert(!allowed("http://m.uber.com/") && !allowed("https://www.uber.com/"));
    assert(!allowed("https://auth.uber.com.example.org/") && !allowed("https://m.uber.com:8443/"));
    assert(!allowed("https://m.uber.com@other.example/") && !allowed("https://web.whatsapp.com/"));
    profile = lookup((const uint8_t *)"offline", 7);
    assert(profile == &offline && allowed("about:blank"));
    assert(!allowed("about:blank#redirect") && !allowed("https://web.whatsapp.com/"));
    assert(permitted_key(HS_OK) && permitted_key(HS_BACK) && permitted_key(HS_DIGIT_9));
    assert(!permitted_key(HS_CALL) && !permitted_key(HS_POWER) && !permitted_key(HS_END));
    assert(!permitted_key(HS_NONE) && !permitted_key(HS_CLOSED) && !permitted_key(255));
}

static void session_paths(const char *root)
{
    assert(!profile_dir(root)); // Offline never opens user storage.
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
        publish(fd);
        if (!output_watch) ++queued;
    }
    assert(!stopped && output_watch && queued);
    guint watch = output_watch;
    for (unsigned i = 0; i < 100; i++) {
        memset(frame, i, sizeof(frame));
        publish(fd);
        assert(output_watch == watch);
    }
    static uint8_t got[FRAME_SIZE];
    for (unsigned i = 0; i < queued; i++) {
        assert(receive(peer, got, sizeof(got)) == FRAME_SIZE);
        for (size_t j = 0; j < sizeof(got); j++) assert(got[j] == 0x12);
    }
    assert(g_main_context_iteration(NULL, FALSE));
    assert(!output_watch && !stopped);
    assert(receive(peer, got, sizeof(got)) == FRAME_SIZE);
    assert(!memcmp(got, frame, sizeof(frame)));
    assert(receive(peer, got, sizeof(got)) == -1 && errno == EAGAIN);
    close(peer);
    assert(!receive(fd, &key, 1));
    publish(fd); // MSG_NOSIGNAL protects the service on peer loss.
    assert(stopped && !failed && !output_watch);
    close(fd);
    g_main_loop_unref(loop);
}

int main(int argc, char **argv)
{
    assert(argc == 2 && FRAME_SIZE == 153600);
    policies();
    session_paths(argv[1]);
    protocol();
    puts("OPENFLIP_TOOL_HOST_PROTOCOL_OK");
}
