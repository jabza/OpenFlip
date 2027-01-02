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
#include "../../native/web/ahead.h"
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
    assert(address_fill(url, sizeof url, "{to}|{tolat}|{lon}|{odd}", &with) && !strcmp(url, "Caf%C3%A9%20-A-%2C%201-2|51.508000|-0.127600|"));
    struct spot here = { 1, 2, "", "1 Street" };            // the phone knows no name for where it is
    with.here = &here;
    assert(address_fill(url, sizeof url, "{from}|{to}", &with) && !strncmp(url, "1%20Street|Caf", 14));
    with.to = with.here = NULL;
    assert(address_fill(url, sizeof url, "{to}{from}{text}", &with) && !strncmp(url, "%22Heroes", 9));
    // To sign in first and then go on, with the query as it was. Too long is no address.
    const char *login = "https://m.uber.com/go/login-redirect/?previousPathname=";
    assert(address_login(url, sizeof url, login, "https://m.uber.com/go") && g_str_has_suffix(url, "/?previousPathname=%2Fgo"));
    assert(address_login(url, sizeof url, login, "https://m.uber.com/go/trips?a=%22b%22&c=2") &&
           g_str_has_suffix(url, "/?previousPathname=%2Fgo%2Ftrips&a=%22b%22&c=2"));
    for (size_t size = 1; size < strlen(url) + 1; ++size) assert(!address_login(url, size, login, "https://m.uber.com/go/trips?a=%22b%22&c=2"));
}

// A page that opens before it is asked for, without WebKit: what was loaded, gone to and shown
static struct { char loaded[40], went[40]; int shown; bool empty, loading, leads; } view = { .empty = true };
static void page_load(const char *uri) { g_strlcpy(view.loaded, uri, sizeof view.loaded); view.empty = false; }
static void page_show(void) { ++view.shown; }
static void page_go(const char *uri, bool over) { g_snprintf(view.went, sizeof view.went, "%s %d", uri, over); }
static bool page_leads(const char *uri) { return view.leads && *uri == 'l'; }
static bool page_loading(void) { return view.loading; }
static bool page_empty(void) { return view.empty; }

static void early_pages(void)
{
    #define LOADED(uri) (!strcmp(view.loaded, uri) && (*view.loaded = 0, true))
    #define WENT(uri) (!strcmp(view.went, uri) && (*view.went = 0, true))
    // The one that was opened early is the one that is asked for. Nothing loads again.
    open_early("a");
    assert(LOADED("a") && ahead.quiet);
    open_early("a");
    assert(LOADED("") && ahead.quiet);
    open_asked("a", false);
    assert(LOADED("") && view.shown == 1 && !ahead.quiet);
    // It is the owner's now, and stays.
    open_early("b");
    assert(LOADED("") && !ahead.quiet);

    // A page that goes on by itself, once it is there. Without an answer, or a good one, the next one loads.
    view.empty = view.leads = view.loading = true;
    open_early("a");
    open_asked("l1", false);
    assert(LOADED("a") && WENT("") && ahead.quiet);
    ahead_go();
    open_asked("l2", false);
    assert(WENT("l1 1"));
    ahead_gone("l1", true);
    assert(WENT("l2 1") && ahead.quiet);
    ahead_gone("l2", true);
    assert(view.shown == 2 && !ahead.quiet && !ahead.timer);
    view.loading = false;
    open_asked("l3", false);
    assert(WENT("l3 0"));
    ahead_gone("l3", false);
    assert(LOADED("l3") && !ahead.quiet);
    open_asked("l4", false);
    g_source_remove(ahead.timer);
    ahead_late(NULL);
    assert(LOADED("l4") && !ahead.quiet);
    ahead_gone("l4", true);

    // The early page goes on out of sight when the shell knows more. Then it waits to be asked for again, or is
    // shown on arrival if that came first. One that doesn't go along loads, and nobody sees that either.
    view.empty = true;
    view.shown = 0;
    open_early("a");
    open_early("l1");
    open_early("l1");
    assert(LOADED("a") && WENT("l1 1") && ahead.quiet);
    open_early("l2");
    ahead_gone("l1", true);
    assert(WENT("l2 1"));
    ahead_gone("l2", true);
    assert(!view.shown && ahead.quiet && !ahead.timer && WENT(""));
    open_asked("l2", false);
    assert(view.shown == 1 && !ahead.quiet && LOADED(""));
    view.empty = true;
    open_early("a");
    open_early("l3");
    open_asked("l3", false);
    ahead_gone("l3", true);
    assert(LOADED("a") && WENT("l3 1") && view.shown == 2 && !ahead.quiet);
    view.empty = true;
    open_early("a");
    open_early("l4");
    assert(LOADED("a") && WENT("l4 1"));
    ahead_gone("l4", false);
    assert(LOADED("l4") && ahead.quiet && !ahead_failed());
    open_early("b");
    assert(LOADED("b") && ahead.quiet);
    // One that came without what it's for stays out of sight, and loads again for who asks for it.
    ahead_useless();
    open_asked("b", false);
    assert(LOADED("b") && !ahead.quiet);
    ahead_useless();
    view.empty = true;

    // Nobody hears of an early page that fails. If something else was asked for meanwhile, that gets
    // its own try, and its own word if it fails too.
    view.empty = true;
    open_early("a");
    assert(LOADED("a") && !ahead_failed() && LOADED(""));
    view.loading = true;
    open_asked("l5", false);
    assert(!ahead_failed() && LOADED("l5") && ahead_failed());

    // The site checks the browser. What is asked for waits for that, unless it is another tool's.
    view.empty = true;
    view.shown = 0;
    open_early("login");
    check.on = true;
    open_asked("place", true);
    assert(LOADED("login") && view.shown == 1 && !ahead.quiet && !ahead_checked());
    check.on = false;
    assert(ahead_checked() && LOADED("place") && !ahead_checked());
    check.on = true;
    open_asked("other", false);
    assert(LOADED("other"));
    // One that fails is over. Another try loads it again instead of waiting for its end.
    open_asked("place", true);
    assert(LOADED("") && ahead_failed() && !check.on);
    open_asked("place", true);
    assert(LOADED("place"));
    ahead_end();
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
static int read_file;
static int look(int peer)
{
    for (;;) {
        int rows = 0;
        switch (web_receive(peer, seen, &rows, read_text, &text_size, &read_file)) {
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

// Uber's own pages and the way to its sign-in know this browser by a name without "Android". All others get WebKit's own.
static void names(void)
{
    const char *phone = "Mozilla/5.0 (Linux; like Android 4.4) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/60.5 Mobile Safari/605.1.15";
    const struct utsname system = { .sysname = "Linux", .machine = "armv7l" };
    g_autofree char *name = plain_name(phone, &system);
    assert(!strcmp(name, "Mozilla/5.0 (X11; Linux armv7l) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/60.5 Mobile Safari/605.1.15"));
    assert(!plain_name(NULL, &system) && !plain_name("WebKit", &system));
    profile = lookup((const uint8_t *)"uber", 4);
    assert(plain_page("https://m.uber.com/go/home") && plain_page("https://m.uber.com/go/product-selection?pickup=x"));
    assert(!plain_page(NULL) && !plain_page("about:blank") && !plain_page("https://auth.uber.com/v2/"));
    assert(plain_page("https://m.uber.com/go/login-redirect/?previousPathname=%2Fgo%2Fhome"));     // or its form lacks the code to scan
    profile = &browser;
    assert(!plain_page("https://m.uber.com/go/home"));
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
            static const struct journey there = { .from = "YRK", .to = "LDS", .who = { .adults = 4, .children = 5, .cards = 9, .card = "NEW" } };
            const struct address_fill with = { "de", "A/B?c=d&\"e\" f", &from, &to, &there };
            assert(!a->url == (a->ask == WEB_TICKETS) && !a->back == (a->ask != WEB_TRAIN));
            if (!a->url) continue;
            assert(address_fill(url, sizeof url, a->url, &with) && allowed(url) && !strpbrk(url, "{}\" \\"));
            assert(!a->back || (address_fill(url, sizeof url, a->back, &with) && allowed(url) && !strpbrk(url, "{}\" \\")));
            assert(!a->here || (profile->location && address_fill(url, sizeof url, a->here, &with) && allowed(url) && !strpbrk(url, "{}\" \\")));
            assert(!a->here || !address_fill(url, 60, a->here, &with));
            assert(!a->go || (a->start && a->ask == WEB_PLACE));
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

// What the shell says about the phone in its first packet, and what pages hear of it.
static void greetings(void)
{
    char hello[WEB_HELLO_MAX];
    web_hello(hello, "browser", "Europe/London", "en", true);
    assert(greet(hello) == &browser && !strcmp(phone.zone, "Europe/London") && !strcmp(phone.language, "en") && !phone.plain);
    web_hello(hello, "maps", "America/Argentina/Buenos_Aires", "de", false);
    assert(!strcmp(greet(hello)->id, "maps") && !strcmp(phone.zone, "America/Argentina/Buenos_Aires") && !strcmp(phone.language, "de") && phone.plain);
    web_hello(hello, "offline", NULL, NULL, true);      // an older shell says no more than this
    assert(!strcmp(hello, "offline") && greet(hello) == &offline && !*phone.zone && !*phone.language && !phone.plain);
    static const char *const wrong[] = { "maps\nz", "maps\nzEurope/London:", "maps\nz../../etc/passwd x", "maps\nlEN", "maps\nlenglish",
                                         "maps\nq", "maps\npx", "maps\n\np", "maps\nzaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "" };
    for (size_t i = 0; i < G_N_ELEMENTS(wrong); ++i) assert(!greet(wrong[i]));
    static const char *const reads[][4] = { { "en", "Europe/London", "en-GB", "en" }, { "", "", "en-GB", "en" }, { "en", "America/New_York", "en-US", "en" },
                                            { "en", "Pacific/Honolulu", "en-US", "en" }, { "pl", "Europe/Warsaw", "pl", "en" } };
    for (size_t i = 0; i < G_N_ELEMENTS(reads); ++i) {
        const char *out[3];
        languages(out, reads[i][0], reads[i][1]);
        assert(!strcmp(out[0], reads[i][2]) && !strcmp(out[1], reads[i][3]) && !out[2]);
    }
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
    static const char bad[WEB_HELLO_MAX + 1] = "maps";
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
        assert(web_receive(peer, seen, &rows, read_text, &text_size, &read_file) == WEB_ERROR && errno == EPROTO);
        assert(recv(peer, read_text, sizeof read_text, 0) > 0);
    }

    // A long text ends at a whole character.
    GString *rows = g_string_new("qa");
    while (rows->len <= WEB_TEXT_MAX) g_string_append(rows, "\u00e9");
    say(fd, g_string_free(rows, FALSE));
    assert(!look(peer) && text_size > WEB_TEXT_MAX - 2 && text_size <= WEB_TEXT_MAX &&
           g_utf8_validate(read_text, (gssize)text_size, NULL));

    // Text y brings an open file, and every other packet that does ends the connection. So does y alone.
    int file = open("/dev/null", O_RDONLY | O_CLOEXEC), lowest = file;
    assert(file >= 0);
    say_file(fd, file);
    assert(heard(peer, "y") && read_file > 2 && fcntl(read_file, F_GETFD) == FD_CLOEXEC && fetched < 0);
    close(read_file);
    assert(transmit(fd, &(struct iovec){ "p50", 3 }, 1, fd) == 1);
    assert(web_receive(peer, seen, &(int){0}, read_text, &text_size, &read_file) == WEB_ERROR && errno == EPROTO && read_file < 0);
    packet(fd, "y", 1);
    assert(web_receive(peer, seen, &(int){0}, read_text, &text_size, &read_file) == WEB_ERROR && errno == EPROTO && read_file < 0);
    assert((file = open("/dev/null", O_RDONLY | O_CLOEXEC)) == lowest);       // Nothing stayed open
    close(file);

    // A file needs its size twice and 32 MB, and a site may say any size.
    guint64 mb = 1 << 20;
    assert(file_fits(53 * mb, 10 * mb) && !file_fits(52 * mb, 10 * mb) && file_fits(33 * mb, 0) && !file_fits(mb, 0));
    assert(!file_fits(500 * mb, INT64_MAX) && !file_fits(500 * mb, (guint64)1 << 63) && !file_fits(500 * mb, UINT64_MAX));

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
    assert(may_wait(150 * MIB * MIB, 128 * MIB, 0, false) && !may_wait(160 * MIB * MIB, 128 * MIB, 0, false));
    assert(!may_wait(150 * MIB * MIB, 127 * MIB, 0, false) && !may_wait(0, 200 * MIB, 200 * MIB, false));
    // With compressed memory a large page may stay, until that is full too.
    assert(may_wait(300 * MIB * MIB, 64 * MIB, 64 * MIB, false) && !may_wait(300 * MIB * MIB, 63 * MIB, 64 * MIB, false));
    assert(!may_wait(300 * MIB * MIB, 200 * MIB, 63 * MIB, false));
    // One that follows a ride stays whatever its size, as long as the phone has some memory left.
    assert(may_wait(300 * MIB * MIB, 64 * MIB, 0, true) && !may_wait(150 * MIB * MIB, 63 * MIB, 0, true));
}

int main(int argc, char **argv)
{
    assert(argc == 2 && FRAME_SIZE == 153600);
    addresses();
    policies();
    names();
    early_pages();
    greetings();
    places_for();
    waiting();
    session_paths(argv[1]);
    protocol();
    puts("OPENFLIP_TOOL_HOST_PROTOCOL_OK");
}
