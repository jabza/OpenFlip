// One web tool per socket activation, as link.h describes. The socket unit
// restricts admission. The shell may be trusted, but every address it sends is
// still checked against the tool, as if a page had asked for it.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <limits.h>
#include <linux/capability.h>
#include <math.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "blocker.h"
#include "blocklist.h"
#include "browser.h"
#include "film.h"
#include "../keys.h"
#include "frame.h"
#include "link.h"
#include "tool.h"
#include "plugins.h"
#include "web-tools.h"

enum { COMMAND_MAX = 4096, FRAME_SIZE = WEB_PIXELS * sizeof(uint16_t) };
static const struct web_tool browser = { .id = "browser", .url = "about:blank", .sites = browser_sites, .site_count = G_N_ELEMENTS(browser_sites) };
static const struct web_tool offline = { .id = "offline" };
// A copy of one page for test images without a network. It has no address.
static const struct web_tool saved = { .id = "saved", .url = "about:blank" };
static const struct web_tool *profile;
// What the shell said about the phone and its owner, "" if nothing.
static struct { char zone[40], language[3]; bool plain; } phone;

static const struct web_tool *lookup(const uint8_t *packet, size_t length)
{
    if (!length) return NULL;
    if (length == strlen(browser.id) && !memcmp(packet, browser.id, length))
        return &browser;
    if (length == strlen(offline.id) && !memcmp(packet, offline.id, length))
        return &offline;
    if (length == strlen(saved.id) && !memcmp(packet, saved.id, length)) return &saved;
    for (size_t i = 0; i < G_N_ELEMENTS(web_tools); i++)
        if (strlen(web_tools[i].id) == length && !memcmp(packet, web_tools[i].id, length))
            return &web_tools[i];
    return NULL;
}

// The first packet: see link.h.
static const struct web_tool *greet(const char *hello)
{
    g_auto(GStrv) lines = g_strsplit(hello, "\n", -1);
    memset(&phone, 0, sizeof phone);
    for (char **line = lines; *line && *++line;) {
        const char *is = *line + 1;
        if (**line == 'z' && *is && strlen(is) < sizeof phone.zone &&
            !is[strspn(is, G_CSET_A_2_Z G_CSET_a_2_z G_CSET_DIGITS "_+-/")]) strcpy(phone.zone, is);
        else if (**line == 'l' && strlen(is) == 2 && !is[strspn(is, G_CSET_a_2_z)]) strcpy(phone.language, is);
        else if (!strcmp(*line, "p")) phone.plain = true;
        else return NULL;
    }
    return *lines ? lookup((const uint8_t *)*lines, strlen(*lines)) : NULL;
}

// What pages are told the owner reads, best first. English alone would be the American
// one to most sites, with its dates and miles.
static void languages(const char *out[static 3], const char *code, const char *zone)
{
    bool english = !*code || !strcmp(code, "en");
    bool states = g_str_has_prefix(zone, "America/") || !strcmp(zone, "Pacific/Honolulu");
    out[0] = english ? states ? "en-US" : "en-GB" : code;
    out[1] = "en";
    out[2] = NULL;
}

// These are canonical WebKit document URLs. Match the entire authority,
// including the slash boundary. Normal site subresources stay under WebKit's
// same-origin, TLS and content-security policies.
static bool allowed(const char *uri)
{
    if (!uri || !profile) return false;
    if (profile == &browser) return browser_address(uri);
    if (profile == &offline || profile == &saved) return !strcmp(uri, "about:blank");
    for (const char *const *origin = profile->origins; *origin; ++origin) {
        size_t n = strlen(*origin);
        if (!strncmp(uri, *origin, n) && uri[n] == '/') return true;
    }
    return false;
}

// Uber looks for "Android 4.4" in WebKit's name for a phone, and sends the page for browsers of 2013: 11 MB of script
// instead of 7. Its sign-in then also leaves out the code to scan with another phone. So the pages that a tool names,
// and where they lead, get the name that WebKit has on any other Linux, with "Mobile" in it.
static bool plain_page(const char *uri)
{
    return uri && profile->plain && g_str_has_prefix(uri, profile->plain);
}

// NULL if it isn't a name as WebKit's
static char *plain_name(const char *webkit, const struct utsname *system)
{
    const char *begin = webkit ? strchr(webkit, '(') : NULL, *end = begin ? strchr(begin, ')') : NULL;
    return end ? g_strdup_printf("%.*sX11; %s %s%s", (int)(begin + 1 - webkit), webkit, system->sysname, system->machine, end) : NULL;
}

static bool permitted_key(uint8_t key)
{
    return (key >= HS_UP && key <= HS_OK) || (key >= HS_DIGIT_0 && key <= HS_DIGIT_9) ||
           (key >= HS_HOLD_0 && key <= HS_HOLD_9) ||
           (profile != &offline && (key == WEB_SHOW || key == WEB_HIDE || key == HS_LEFT_SOFT || key == HS_STAR || key == HS_HASH));
}

// Documents a page creates for its own frames. They have no server of their
// own, and WebKit keeps data: documents out of the top level itself.
static bool local_frame(const char *uri)
{
    return g_str_has_prefix(uri, "about:") || g_str_has_prefix(uri, "blob:https://") ||
           g_str_has_prefix(uri, "data:");
}

// The only permission there is: to know where the phone is. Maps and Uber
// have it from tools.json. In Browser the owner answers once for each site.
enum consent { REFUSE, ASK, ALLOW };
static struct { char *site; bool yes; } located;

static char *origin(const char *uri)
{
    return uri && g_str_has_prefix(uri, "https://") ? g_strndup(uri, 8 + strcspn(uri + 8, "/?#")) : NULL;
}

static enum consent may_locate(const char *site)
{
    g_autofree char *address = site ? g_strconcat(site, "/", NULL) : NULL;
    if (!address || profile == &offline || profile == &saved || !allowed(address)) return REFUSE;
    if (profile != &browser) return profile->location ? ALLOW : REFUSE;
    return g_strcmp0(site, located.site) ? ASK : located.yes ? ALLOW : REFUSE;
}

// Latitude, longitude and metres.
static bool place_parse(const char *text, double out[static 3])
{
    char *end = (char *)text;
    for (int i = 0; i < 3; ++i) {
        const char *from = end;
        out[i] = g_ascii_strtod(from, &end);
        if (end == from) return false;
    }
    return !*end && fabs(out[0]) <= 90 && fabs(out[1]) <= 180 && out[2] >= 0 && out[2] < 1e7;
}

// Linux reports the full length on MSG_TRUNC, so an oversized packet cannot
// impersonate a shorter valid one. Reject ancillary data, including sent FDs.
static ssize_t receive(int fd, uint8_t *buffer, size_t size)
{
    struct iovec iov = { .iov_base = buffer, .iov_len = size };
    struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1 };
    ssize_t n;
    do n = recvmsg(fd, &msg, MSG_TRUNC | MSG_DONTWAIT);
    while (n < 0 && errno == EINTR);
    if (n >= 0 && (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC))) {
        errno = EPROTO;
        return -1;
    }
    return n;
}

static const struct web_tool *handshake(int fd)
{
    struct sockaddr_storage peer;
    socklen_t len = sizeof(peer);
    if (getpeername(fd, (struct sockaddr *)&peer, &len) || peer.ss_family != AF_UNIX)
        return NULL;
    int type;
    len = sizeof(type);
    if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &len) || type != SOCK_SEQPACKET)
        return NULL;
    // A complete frame must fit, so that one never waits half sent. Kernel limits
    // can silently cap the buffer, so check the effective size after setting it.
    int capacity = FRAME_SIZE;
    len = sizeof(capacity);
    if (setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &capacity, sizeof(capacity)) ||
        getsockopt(fd, SOL_SOCKET, SO_SNDBUF, &capacity, &len) || capacity < FRAME_SIZE + 32 ||
        fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) return NULL;

    struct pollfd p = { .fd = fd, .events = POLLIN };
    if (poll(&p, 1, 5000) != 1 || !(p.revents & POLLIN) ||
        (p.revents & (POLLERR | POLLHUP | POLLNVAL))) return NULL;
    char hello[WEB_HELLO_MAX];
    ssize_t n = receive(fd, (uint8_t *)hello, sizeof hello - 1);
    if (n <= 0 || memchr(hello, 0, (size_t)n)) return NULL;
    hello[n] = 0;
    return greet(hello);
}

// Twice, since the shell copies the file. Messages and settings need some room too. The
// size is the site's word, and can be any number.
static bool file_fits(guint64 room, guint64 size)
{
    guint64 spare = (guint64)32 << 20;
    return room > spare && (room - spare) / 2 > size;
}

// A hidden page may stay if the rest of the phone has enough memory without it.
// With compressed memory the kernel moves the page aside when something needs the
// room, so its own size doesn't count. Nor does it while the page follows a ride.
static bool may_wait(guint64 bytes, unsigned available_kib, unsigned swap_kib, bool follows)
{
    if (follows || swap_kib >= 64 * 1024) return bytes && available_kib >= 64 * 1024;
    return bytes && bytes < 160 * 1024 * 1024 && available_kib >= 128 * 1024;
}

#include "profile.h"

static char *profile_dir(const char *base)
{
    if (!profile || profile == &offline || profile == &saved) return NULL;
    return web_profile_dir(base, profile->id);
}

static GMainLoop *loop;
static bool stopped, failed;
static uint16_t frame[WEB_PIXELS];
static uint16_t turned[WEB_PIXELS];     // the frame, if it lies across the screen
static const uint16_t *ready = frame;
static int frame_rows, frame_top; // waiting to be sent, 0 if none, and how much of it has left
static GQueue texts = G_QUEUE_INIT;
static guint output_watch;
static int fetched = -1;        // goes with text y
static bool starved;            // the kernel had no memory for the last packet
enum { STARVED_MS = 40 };
#define DISCONNECTED (G_IO_HUP | G_IO_ERR | G_IO_NVAL)

static int reason;              // errno of what ended the host early

static void stop(bool error)
{
    if (error && !failed) reason = errno;
    failed |= error;
    stopped = true;
    g_main_loop_quit(loop);
}

// The phone's memory is nearly full while a large page loads. The kernel then
// refuses a packet, which says nothing about the one who reads it.
static bool no_memory(int error) { return error == ENOBUFS || error == ENOMEM; }

// 1 if it left, 0 if the shell is busy or the memory full and -1 if it has gone.
static int transmit(int fd, struct iovec *data, size_t count, int beside)
{
    struct msghdr packet = { .msg_iov = data, .msg_iovlen = count };
    union { struct cmsghdr head; char room[CMSG_SPACE(sizeof(int))]; } extra = {0};
    if (beside >= 0) {
        packet.msg_control = &extra;
        packet.msg_controllen = sizeof extra;
        extra.head = (struct cmsghdr){ .cmsg_level = SOL_SOCKET, .cmsg_type = SCM_RIGHTS, .cmsg_len = CMSG_LEN(sizeof(int)) };
        memcpy(CMSG_DATA(&extra.head), &beside, sizeof(int));
    }
    ssize_t n;
    do n = sendmsg(fd, &packet, MSG_NOSIGNAL | MSG_DONTWAIT);
    while (n < 0 && errno == EINTR);
    if (n >= 0 && (size_t)n == data[0].iov_len + (count > 1 ? data[1].iov_len : 0)) return 1;
    starved = n < 0 && no_memory(errno);
    if (starved || (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))) return 0;
    stop(n >= 0 || (errno != EPIPE && errno != ECONNRESET));
    return -1;
}

static gboolean send_later(gpointer fd);
static gboolean send_waiting(gint fd, GIOCondition condition, gpointer unused)
{
    (void)unused;
    int sent = 1;
    if (condition & DISCONNECTED) stop((condition & G_IO_NVAL) != 0);
    while (!stopped && sent > 0 && !g_queue_is_empty(&texts)) {
        char *text = g_queue_peek_head(&texts);
        sent = transmit(fd, &(struct iovec){ text, strlen(text) }, 1, *text == 'y' ? fetched : -1);
        if (sent <= 0) break;
        if (*text == 'y') close(fetched), fetched = -1;
        g_free(g_queue_pop_head(&texts));
    }
    while (!stopped && sent > 0 && frame_rows) {
        int rows = MIN(frame_rows - frame_top, WEB_PART_ROWS);
        struct web_part part = { .last = frame_top + rows == frame_rows, .top = (uint16_t)frame_top };
        sent = transmit(fd, (struct iovec[]){ { &part, sizeof part },
                                              { (void *)(ready + frame_top * WEB_WIDTH), (size_t)rows * WEB_WIDTH * sizeof *frame } }, 2, -1);
        if (sent <= 0) break;
        frame_top += rows;
        if (part.last) frame_rows = frame_top = 0;
    }
    if (!stopped && !sent && !starved) return G_SOURCE_CONTINUE;
    // The socket says it has room all the while, so a clock has to ask again.
    output_watch = !stopped && !sent ? g_timeout_add(STARVED_MS, send_later, GINT_TO_POINTER(fd)) : 0;
    return G_SOURCE_REMOVE;
}

// WebKit and G_IO_OUT run on the same GLib context. While the peer is
// blocked the next render overwrites our sole pending frame in place, and
// starts again at its top.
static void flush(int fd)
{
    if (!stopped && !output_watch && send_waiting(fd, G_IO_OUT, NULL) == G_SOURCE_CONTINUE)
        output_watch = g_unix_fd_add(fd, G_IO_OUT | DISCONNECTED, send_waiting, NULL);
}

static gboolean send_later(gpointer fd)
{
    output_watch = 0;
    flush(GPOINTER_TO_INT(fd));
    return G_SOURCE_REMOVE;
}

static void publish(int fd, int rows)
{
    ready = rows == WEB_WIDTH ? turned : frame;
    frame_rows = rows == WEB_WIDTH ? WEB_HEIGHT : rows;
    if (ready == turned) web_turn(turned, frame);
    frame_top = 0;
    flush(fd);
}

// Takes the text. Of these kinds only the newest state matters.
static void say(int fd, char *text)
{
    size_t size = strlen(text);
    if (size > WEB_TEXT_MAX) {
        size = WEB_TEXT_MAX;
        while (size && ((guchar)text[size] & 0xc0) == 0x80) --size;
        text[size] = 0;
    }
    for (GList *old = texts.head; strchr("puemg", *text) && old; old = old->next)
        if (*(char *)old->data == *text) {
            g_free(old->data);
            old->data = text;
            return;
        }
    g_queue_push_tail(&texts, text);
    flush(fd);
}

// An open file. It closes once it's sent.
static void say_file(int fd, int file)
{
    if (fetched >= 0) close(file);              // One is on its way.
    else {
        fetched = file;
        say(fd, g_strdup("y"));
    }
}

#ifndef OPENFLIP_TOOL_HOST_TEST
#include "keypad.h"
#include <systemd/sd-daemon.h>
#include <systemd/sd-journal.h>
#include <systemd/sd-login.h>
#include <stdio.h>
#include "render.h"

static bool dma;     // the GPU draws
static bool gpu_failed; // or did, until it went wrong. The service counts that.
static const char form[] =
#include "host-form.h"
;

static WebKitWebView *web;
static char *portal;   // the saved page
static int height = WEB_HEIGHT;        // and 240 of a page that is 320 wide: see web_width
static bool committed, painted, hidden;
static int shown_rows;      // of the last picture that the shell got, 0 to send any
static gint64 touched;      // when the owner did something last
static void hurry(void);
static struct web_keypad keypad;
static guint slow_timer, input_watch, budget_timer, field_timer;
static int filled = -1;                 // what the shell was told last: a map fills the page
static WebKitBackForwardListItem *first; // where the tool opened this page
// A page may open a window, which is `web` then. The page goes on below it, out of sight.
static struct {
    WebKitWebView *view;
    WebKitBackForwardListItem *first;
    gint64 opened;
    uint16_t *picture;      // the last one that it drew, in rows. It only draws again when something changes
    int rows;
} below;

// Only the GLib thread that owns the shell socket can signal liveness.
// A network wait or an idle screen should not require a fresh frame.
static gboolean heartbeat(gpointer unused)
{
    (void)unused;
    int told = sd_notify(0, "WATCHDOG=1");
    if (told <= 0 && !no_memory(-told)) stop(true);     // without memory, systemd counts on
    return G_SOURCE_CONTINUE;
}

static uint32_t milliseconds(void) { return (uint32_t)(g_get_monotonic_time() / 1000); }
static WPEView *surface(void) { return webkit_web_view_get_wpe_view(web); }
static bool online(void) { return profile != &offline; }

#include "ahead.h"

static void tell(char *text) { if (online() && !ahead.quiet) say(STDIN_FILENO, text); else g_free(text); }

// Ads and trackers are dropped by blocker.c inside the page's process. The owner
// can let a site have them. That site then goes into a file beside its cookies.
static struct {
    char *folder, *file;
    GPtrArray *sites;
    int told;
    struct blocklist list;      // for what to hide. The requests are looked up over there
    char *site;                 // the page's, as it is hidden now
    WebKitUserStyleSheet *sheet;
} blocker = { .told = -1 };

static char *owned_site(const char *uri)
{
    g_autoptr(GUri) parsed = uri ? g_uri_parse(uri, SOUP_HTTP_URI_FLAGS, NULL) : NULL;
    const char *host = parsed ? g_uri_get_host(parsed) : NULL, *base = host ? soup_tld_get_base_domain(host, NULL) : NULL;
    return g_strdup(base ? base : host);
}

static bool blocks(const char *site)
{
    return !g_ptr_array_find_with_equal_func(blocker.sites, site, g_str_equal, NULL);
}

static GVariant *blocker_sites(void)
{
    return g_variant_new_strv((const char *const *)blocker.sites->pdata, blocker.sites->len);
}

static void blocker_start(WebKitWebContext *context, gpointer data)
{
    (void)data;
    g_autofree char *table = g_build_filename(blocker.folder, BLOCKER_TABLE, NULL);
    webkit_web_context_set_web_process_extensions_directory(context, blocker.folder);
    webkit_web_context_set_web_process_extensions_initialization_user_data(context,
        g_variant_new("(s@as)", table, blocker_sites()));
}

static void blocker_open(WebKitWebContext *context, const char *data_dir)
{
    const char *folder = g_getenv("OPENFLIP_WEB_BLOCKER");
    g_autofree char *table = g_build_filename(folder ? folder : BLOCKER_FOLDER, BLOCKER_TABLE, NULL), *text = NULL;
    GMappedFile *file = data_dir ? g_mapped_file_new(table, FALSE, NULL) : NULL;
    if (!file || !blocklist_open(&blocker.list, g_mapped_file_get_contents(file), g_mapped_file_get_length(file))) return;
    blocker.folder = g_path_get_dirname(table);
    blocker.file = g_build_filename(data_dir, "ads-allowed", NULL);
    blocker.sites = g_ptr_array_new_with_free_func(g_free);
    if (g_file_get_contents(blocker.file, &text, NULL, NULL)) {
        g_auto(GStrv) lines = g_strsplit(text, "\n", 0);
        for (char **line = lines; *line; line++)
            if (**line && blocker.sites->len < 1000 && g_str_is_ascii(*line)) g_ptr_array_add(blocker.sites, g_strdup(*line));
    }
    g_signal_connect(context, "initialize-web-process-extensions", G_CALLBACK(blocker_start), NULL);
}

// The name of the page's site if the lists count there, and how long its .com is.
static char *listed_site(const char *uri, size_t *ending)
{
    g_autoptr(GUri) parsed = blocker.sites && uri ? g_uri_parse(uri, SOUP_HTTP_URI_FLAGS, NULL) : NULL;
    const char *host = parsed ? g_uri_get_host(parsed) : NULL, *base = host ? soup_tld_get_base_domain(host, NULL) : NULL;
    const char *dot = base && blocks(base) ? strchr(base, '.') : NULL;
    *ending = dot ? strlen(dot) : 0;
    return g_strdup(dot ? host : "");
}

static void hide_collect(const char *selector, void *data)
{
    GHashTable **rules = data;      // what to hide, and what not
    if (*selector == '=') return;   // see answer_ahead()
    bool not = *selector == '-';
    g_hash_table_add(rules[not], (char *)selector + not);
}

// What the lists hide on this one site, such as the box that an ad leaves empty.
static void hide_ads(const char *uri)
{
    size_t ending;
    g_autofree char *site = listed_site(uri, &ending);
    if (!blocker.sites || !g_strcmp0(site, blocker.site)) return;
    WebKitUserContentManager *content = webkit_web_view_get_user_content_manager(web);
    g_free(blocker.site);
    blocker.site = g_strdup(site);
    if (blocker.sheet) webkit_user_content_manager_remove_style_sheet(content, blocker.sheet);
    g_clear_pointer(&blocker.sheet, webkit_user_style_sheet_unref);
    if (!*site) return;
    GHashTable *rules[] = { g_hash_table_new(g_str_hash, g_str_equal), g_hash_table_new(g_str_hash, g_str_equal) };
    blocklist_hides(&blocker.list, site, ending, hide_collect, rules);
    g_autoptr(GString) css = g_string_new(NULL);
    GHashTableIter all;
    const char *selector;
    g_hash_table_iter_init(&all, rules[0]);
    while (!g_hash_table_contains(rules[1], "*") && g_hash_table_iter_next(&all, (void **)&selector, NULL)) {
        int length = (int)strcspn(selector, "\t");
        // One rule each, so that one with a mistake doesn't spoil the others.
        if (!g_hash_table_contains(rules[1], selector))
            g_string_append_printf(css, "%.*s{%s}\n", length, selector, selector[length] ? selector + length + 1 : "display:none!important");
    }
    g_hash_table_unref(rules[0]);
    g_hash_table_unref(rules[1]);
    if (!css->len) return;
    blocker.sheet = webkit_user_style_sheet_new(css->str, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME, WEBKIT_USER_STYLE_LEVEL_USER, NULL, NULL);
    webkit_user_content_manager_add_style_sheet(content, blocker.sheet);
}

// YouTube sends its ads together with the film, so there a script takes them out.
static void clean_youtube(void)
{
    static const char *const pages[] = { "https://*.youtube.com/*", "https://*.youtube-nocookie.com/*", NULL };
    static WebKitUserScript *script;
    WebKitUserContentManager *content = webkit_web_view_get_user_content_manager(web);
    bool wanted = blocker.sites && blocks("youtube.com");
    if (wanted == (script != NULL)) return;
    if (wanted) {
        script = webkit_user_script_new(web_youtube_ads_script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
                                        WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, pages, NULL);
        webkit_user_content_manager_add_script(content, script);
    } else {
        webkit_user_content_manager_remove_script(content, script);
        g_clear_pointer(&script, webkit_user_script_unref);
    }
}

#define WORLD "openflip"        // where the host's own scripts run, out of the page's sight

static void answer_collect(const char *text, void *data)
{
    if (*text == '=') g_string_append_printf(data, "%s,", text + 1);
}

// Many sites don't even ask if they find what their own "no" leaves behind, a cookie or an entry in the page's
// storage. The lists know it for some of them. What is there already stays as it is.
static void answer_ahead(const char *uri)
{
    static char *last;
    static WebKitUserScript *script;
    WebKitUserContentManager *content = webkit_web_view_get_user_content_manager(web);
    size_t ending;
    g_autofree char *site = listed_site(uri, &ending);
    if (!g_strcmp0(site, last)) return;
    g_free(last);
    last = g_strdup(site);
    if (script) webkit_user_content_manager_remove_script(content, script);
    g_clear_pointer(&script, webkit_user_script_unref);
    g_autoptr(GString) answers = g_string_new(NULL);
    if (*site) blocklist_hides(&blocker.list, site, ending, answer_collect, answers);
    if (!answers->len) return;
    g_autofree char *code = g_strdup_printf(
        "for (const [kind, name, value] of [%s]) try {"
        " if (kind === 'l') localStorage.getItem(name) ?? localStorage.setItem(name, value);"
        " else if (!document.cookie.split('; ').some(c => c.startsWith(name + '='))) document.cookie = `${name}=${value};path=/;max-age=31536000`;"
        " } catch {}", answers->str);
    script = webkit_user_script_new_for_world(code, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
                                              WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, WORLD, NULL, NULL);
    webkit_user_content_manager_add_script(content, script);
}

// Says no to cookies, on the same sites. Called before a page begins, because
// a script can't join one that has.
static void decline_cookies(const char *uri)
{
    static WebKitUserScript *script;
    static WebKitUserStyleSheet *sheet;
    static bool on;
    WebKitUserContentManager *content = webkit_web_view_get_user_content_manager(web);
    g_autofree char *site = owned_site(uri);
    bool wanted = site && (!blocker.sites || blocks(site));
    if (!script) {
        script = webkit_user_script_new_for_world(web_consent_script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
                                                  WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_END, WORLD, NULL, NULL);
        sheet = webkit_user_style_sheet_new(web_consent_style, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
                                            WEBKIT_USER_STYLE_LEVEL_USER, NULL, NULL);
    }
    if (wanted == on) return;
    on = wanted;
    if (on) {
        webkit_user_content_manager_add_script(content, script);
        webkit_user_content_manager_add_style_sheet(content, sheet);
    } else {
        webkit_user_content_manager_remove_script(content, script);
        webkit_user_content_manager_remove_style_sheet(content, sheet);
    }
}

static void blocker_save(void)
{
    g_autoptr(GString) text = g_string_new(NULL);
    for (guint i = 0; i < blocker.sites->len; i++) g_string_append_printf(text, "%s\n", (char *)blocker.sites->pdata[i]);
    g_file_set_contents(blocker.file, text->str, text->len, NULL);
    clean_youtube();
    webkit_web_context_send_message_to_all_extensions(webkit_web_view_get_context(web),
                                                      webkit_user_message_new(BLOCKER_SITES, blocker_sites()));
}

static bool blocker_set(bool on)
{
    g_autofree char *site = owned_site(webkit_web_view_get_uri(web));
    guint at;
    if (!blocker.sites) return false;
    if (!site || blocks(site) == on) return true;
    if (!on) g_ptr_array_add(blocker.sites, g_strdup(site));
    else if (g_ptr_array_find_with_equal_func(blocker.sites, site, g_str_equal, &at)) g_ptr_array_remove_index(blocker.sites, at);
    blocker_save();
    webkit_web_view_reload(web);
    return true;
}

static void tell_page(void)
{
    const char *uri = webkit_web_view_get_uri(web), *title = webkit_web_view_get_title(web);
    WebKitBackForwardListItem *now = webkit_back_forward_list_get_current_item(webkit_web_view_get_back_forward_list(web));
    if (!committed || !uri || !browser_address(uri) || profile == &saved) return;
    if (blocker.sites) {
        g_autofree char *site = owned_site(uri);
        int now_on = site && blocks(site);
        if (now_on != blocker.told) tell(g_strdup_printf("j%d", blocker.told = now_on));
    }
    // In a window somebody may type a password or pay. Without a title the shell heads it with its site. Back closes it.
    g_autofree char *cut = title && !below.view ? g_utf8_substring(title, 0, MIN(g_utf8_strlen(title, -1), 120)) : NULL;
    tell(g_strdup_printf("u%d%d\n%s\n%s", below.view || (now != first && webkit_web_view_can_go_back(web)),
                         webkit_web_view_can_go_forward(web), uri, cut ? cut : ""));
}

static void check_tell(void);
static void problem(char code, const char *uri)
{
    g_clear_handle_id(&slow_timer, g_source_remove);
    if (ahead.quiet) committed = false;
    bool checked = check.on, say_so = ahead_failed();
    if (checked) check_tell();
    if (say_so) tell(g_strdup_printf("x%c\n%s", code, uri ? uri : ""));
}

// One question at a time. Its owner gets the answer, or -1.
static void (*answered)(int);
static void answer(int choice)
{
    void (*done)(int) = answered;
    answered = NULL;
    if (done) done(choice);
}

static void ask(char *text, void (*done)(int))
{
    answer(-1);
    answered = done;
    tell(text);
    if (ahead.quiet) answer(-1);
}

#include "download.h"

// What WebKit tells an input method is enough to mirror the focused line in
// the phone's own editor. No script runs, and passwords stay in the page. A page
// and the window over it each have a field of their own, and the phone has the
// one in front.
struct field { bool in; char kind, *line; int top, bottom, caret; bool more; };
typedef struct { WebKitInputMethodContext parent; struct field field; } KeypadInput;
typedef struct { WebKitInputMethodContextClass parent; } KeypadInputClass;
G_DEFINE_TYPE(KeypadInput, keypad_input, WEBKIT_TYPE_INPUT_METHOD_CONTEXT)
static struct field *field;
static struct field *field_of(WebKitInputMethodContext *context) { return &((KeypadInput *)context)->field; }
enum { LINE_BEFORE = 400, LINE_AFTER = 200 };

static void step_next(void);

static gboolean tell_field(gpointer unused)
{
    (void)unused;
    field_timer = 0;
    if (!keypad.field) tell(g_strdup("e"));
    else tell(g_strdup_printf("e%c %d %d %d %d\n%s", field->kind, field->top, field->bottom, field->caret, field->more,
                              field->line ? field->line : ""));
    step_next();
    return G_SOURCE_REMOVE;
}

// Several notices come with each change. Send the result once.
static void field_changed(void)
{
    if (!field_timer) field_timer = g_timeout_add(10, tell_field, NULL);
}

static void describe(WebKitInputMethodContext *context)
{
    WebKitInputHints hints = webkit_input_method_context_get_input_hints(context);
    struct field *own = field_of(context);
    switch (webkit_input_method_context_get_input_purpose(context)) {
    case WEBKIT_INPUT_PURPOSE_PASSWORD: own->kind = 's'; break;
    case WEBKIT_INPUT_PURPOSE_EMAIL: own->kind = 'm'; break;
    case WEBKIT_INPUT_PURPOSE_NUMBER: case WEBKIT_INPUT_PURPOSE_DIGITS: case WEBKIT_INPUT_PURPOSE_PHONE:
        own->kind = 'n'; break;
    case WEBKIT_INPUT_PURPOSE_FREE_FORM:
        own->kind = hints & WEBKIT_INPUT_HINT_LOWERCASE ? 't' : 'T'; break; // as other phones do
    default: own->kind = 't';
    }
    if (own == field && keypad.field) field_changed();
}

static void focused(WebKitInputMethodContext *context)
{
    struct field *own = field_of(context);
    own->in = true;
    g_clear_pointer(&own->line, g_free);
    own->caret = own->more = 0;
    if (own == field) keypad.field = true;
    describe(context);
}

static void field_left(void)
{
    keypad.field = false;
    // Say so at once. The next field may follow within a moment.
    g_clear_handle_id(&field_timer, g_source_remove);
    tell_field(NULL);
}

static void unfocused(WebKitInputMethodContext *context)
{
    struct field *own = field_of(context);
    own->in = false;
    g_clear_pointer(&own->line, g_free);
    if (own == field) field_left();
}

static void caret_moved(WebKitInputMethodContext *context, int x, int y, int width, int rows)
{
    (void)x; (void)width;
    struct field *own = field_of(context);
    if (own->top == y && own->bottom == y + rows) return;
    own->top = y;
    own->bottom = y + rows;
    if (own == field && keypad.field) field_changed();
}

static void surrounding(WebKitInputMethodContext *context, const char *text, guint length, guint caret, guint selection)
{
    (void)selection;
    struct field *own = field_of(context);
    if (!own->in || own->kind == 's' || caret > length || !g_utf8_validate(text, length, NULL)) return;
    const char *at = text + caret, *from = at, *to = at, *end = text + length;
    while (from > text && from[-1] != '\n' && at - from < LINE_BEFORE) --from;
    while (to < end && *to != '\n' && *to && to - at < LINE_AFTER) ++to;
    while (from < at && ((guchar)*from & 0xc0) == 0x80) ++from;
    while (to < end && to > at && ((guchar)*to & 0xc0) == 0x80) --to;
    g_free(own->line);
    own->line = g_strndup(from, (gsize)(to - from));
    own->caret = (int)(at - from);
    own->more = from > text;
    if (own == field && keypad.field) field_changed();
}

static void purpose_changed(WebKitInputMethodContext *context, GParamSpec *pspec, gpointer data)
{
    (void)pspec; (void)data;
    if (field_of(context)->in) describe(context);
}

static void keypad_input_finalize(GObject *input)
{
    g_free(((KeypadInput *)input)->field.line);
    G_OBJECT_CLASS(keypad_input_parent_class)->finalize(input);
}

static void keypad_input_class_init(KeypadInputClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = keypad_input_finalize;
    klass->parent.notify_focus_in = focused;
    klass->parent.notify_focus_out = unfocused;
    klass->parent.notify_cursor_area = caret_moved;
    klass->parent.notify_surrounding = surrounding;
}

static void keypad_input_init(KeypadInput *input)
{
    g_signal_connect(input, "notify::input-purpose", G_CALLBACK(purpose_changed), NULL);
    g_signal_connect(input, "notify::input-hints", G_CALLBACK(purpose_changed), NULL);
}

// A hidden view may survive a short trip elsewhere. Check the aggregate
// service charge, including WebKit's child processes.
static bool follows;            // a ride goes on, and the page knows how
static bool warm_budget(void)
{
    g_autofree char *group = NULL;
    if (sd_pid_get_cgroup(0, &group) < 0) return false;
    g_autofree char *path = g_build_filename("/sys/fs/cgroup", group, "memory.current", NULL);
    g_autofree char *charge = NULL;
    if (!g_file_get_contents(path, &charge, NULL, NULL)) return false;
    guint64 bytes = g_ascii_strtoull(charge, NULL, 10);
    FILE *info = fopen("/proc/meminfo", "re");
    if (!info) return false;
    char row[128];
    unsigned available_kib = 0, swap_kib = 0;
    while (fgets(row, sizeof row, info)) {
        sscanf(row, "MemAvailable: %u kB", &available_kib);
        sscanf(row, "SwapFree: %u kB", &swap_kib);
    }
    fclose(info);
    return may_wait(bytes, available_kib, swap_kib, follows || fetch.item);
}

// WebKit gives the page one key event at a time, the next when it is done with
// the last. Scripts and taps don't wait for those, so the end of a word could
// come too late for its field. As many round trips as there were key events
// show that all of them have arrived.
static int strokes;

static void stroke_done(GObject *view, GAsyncResult *result, gpointer data)
{
    (void)data;
    g_autoptr(JSCValue) value = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(view), result, NULL);
    strokes = value ? strokes - 1 : 0;
    if (strokes) webkit_web_view_evaluate_javascript(web, "0", -1, WORLD, NULL, NULL, stroke_done, NULL);
    else step_next();
}

static void stroked(int keys)
{
    if (!strokes && keys) webkit_web_view_evaluate_javascript(web, "0", -1, WORLD, NULL, NULL, stroke_done, NULL);
    strokes += keys * 2;                // down and up
}

static void type(const char *text)
{
    web_keypad_type(surface(), text, milliseconds());
    stroked((int)g_utf8_strlen(text, -1));
}

static void key_press(enum handset_key key)
{
    if (web_keypad_press(&keypad, surface(), key, milliseconds())) stroked(1);
}

static gboolean check_budget(gpointer unused)
{
    (void)unused;
    if (warm_budget()) return G_SOURCE_CONTINUE;
    budget_timer = 0;
    stop(false);
    return G_SOURCE_REMOVE;
}

static void film_want(void), picture_back(void);
static void show(bool visible)
{
    if (hidden == !visible) return;
    hidden = !visible;
    shown_rows = 0;
#ifdef OPENFLIP_PLAYBACK
    webkit_web_view_set_is_muted(web, hidden);
#endif
    wpe_view_set_visible(surface(), visible);
    picture_back();
    film_want();
    g_clear_handle_id(&budget_timer, g_source_remove);
    if (hidden) budget_timer = g_timeout_add_seconds(3, check_budget, NULL);
}

// Where the phone is, as the shell says. A page waits for an answer no longer
// than this. If the place is found later, the page hears of it then.
enum { PLACE_WAIT_S = 20 };
static WebKitGeolocationManager *places;
static WebKitGeolocationPosition *place;
static guint place_timer;

static gboolean place_missing(gpointer unused)
{
    (void)unused;
    place_timer = 0;
    webkit_geolocation_manager_failed(places, "Not found yet");
    return G_SOURCE_REMOVE;
}

static gboolean place_wanted(WebKitGeolocationManager *manager, gpointer data)
{
    (void)data;
    if (place) webkit_geolocation_manager_update_position(manager, place);
    else if (!place_timer) place_timer = g_timeout_add_seconds(PLACE_WAIT_S, place_missing, NULL);
    return TRUE;
}

static void place_unwanted(WebKitGeolocationManager *manager, gpointer data)
{
    (void)manager; (void)data;
    g_clear_handle_id(&place_timer, g_source_remove);
}

static bool place_set(const char *text)
{
    double at[3];
    if (!place_parse(text, at)) return false;
    g_clear_pointer(&place, webkit_geolocation_position_free);
    place = webkit_geolocation_position_new(at[0], at[1], at[2]);
    g_clear_handle_id(&place_timer, g_source_remove);
    webkit_geolocation_manager_update_position(places, place);
    return true;
}

static void wait_for_answer(void);
static void cleared(GObject *manager, GAsyncResult *result, gpointer data)
{
    (void)data;
    webkit_website_data_manager_clear_finish(WEBKIT_WEBSITE_DATA_MANAGER(manager), result, NULL);
}

static void film_full(GObject *view, GAsyncResult *result, gpointer data)
{
    (void)data;
    g_autoptr(JSCValue) value = webkit_web_view_call_async_javascript_function_finish(WEBKIT_WEB_VIEW(view), result, NULL);
    // If the page doesn't let it, the page itself gets the whole screen.
    if (!value || !jsc_value_is_boolean(value) || !jsc_value_to_boolean(value)) tell(g_strdup("f1"));
}

static bool code_open;      // a QR code of the page fills the screen: see code.js
static void code_gone(void)
{
    if (code_open) tell(g_strdup("f0"));
    code_open = false;
}

static void close_window(void);
static bool perform(const char *word)
{
    if (!strcmp(word, "back")) {
        WebKitBackForwardListItem *now = webkit_back_forward_list_get_current_item(webkit_web_view_get_back_forward_list(web));
        if (below.view && (now == first || !webkit_web_view_can_go_back(web))) close_window();
        else webkit_web_view_go_back(web);
    }
    else if (!strcmp(word, "forward")) webkit_web_view_go_forward(web);
    else if (!strcmp(word, "reload")) webkit_web_view_reload(web);
    else if (!strcmp(word, "stop")) webkit_web_view_stop_loading(web);
    else if (!strcmp(word, "window") && code_open)
        webkit_web_view_evaluate_javascript(web, "openflipCode.close()", -1, WORLD, NULL, NULL, NULL, NULL);
    else if (!strcmp(word, "window")) wpe_toplevel_unfullscreen(wpe_view_get_toplevel(surface()));
    else if (!strcmp(word, "film"))
        webkit_web_view_call_async_javascript_function(web, "return openflipFilm.full()", -1, NULL, WORLD, NULL, NULL, film_full, NULL);
    else if (!strcmp(word, "nofile")) fetch_end(false);
    else if (!strcmp(word, "subtitles"))
        webkit_web_view_evaluate_javascript(web, "openflipFilm.subtitles()", -1, WORLD, NULL, NULL, NULL, NULL);
    else if (!strcmp(word, "clear")) {
        close_window();
        committed = painted = false;
        webkit_web_view_load_html(web, "", NULL);
        webkit_website_data_manager_clear(
            webkit_network_session_get_website_data_manager(webkit_web_view_get_network_session(web)),
            WEBKIT_WEBSITE_DATA_ALL, 0, NULL, cleared, NULL);
        if (blocker.sites) {
            g_ptr_array_set_size(blocker.sites, 0);
            blocker_save();
        }
    } else return false;
    return true;
}

static void progress(WebKitWebView *view, GParamSpec *property, gpointer data);


static bool plain;              // the name that the page knows this browser by. See plain_page.
static void page_load(const char *uri)
{
    if (plain != plain_page(uri)) {
        static struct utsname system;
        static char *name;
        WebKitSettings *settings = webkit_web_view_get_settings(web);
        plain = !plain;
        if (!name && !uname(&system)) name = plain_name(webkit_settings_get_user_agent(settings), &system);
        webkit_settings_set_user_agent(settings, plain ? name : NULL);
    }
    webkit_web_view_load_uri(web, uri);
}
static bool page_loading(void) { return webkit_web_view_is_loading(web); }

static bool page_empty(void)
{
    const char *now = webkit_web_view_get_uri(web);
    return !now || !strcmp(now, "about:blank");
}

static char *page_lacks;        // the site's words for it, if the page came without what it's for
static void page_show(void)
{
    if (!first) g_set_object(&first, webkit_back_forward_list_get_current_item(webkit_web_view_get_back_forward_list(web)));
    // Its pictures were thrown away, so it has to draw once more.
    if (!hidden) {
        wpe_view_set_visible(surface(), FALSE);
        wpe_view_set_visible(surface(), TRUE);
    }
    progress(web, NULL, NULL);
    tell_page();
    if (check.on) tell(g_strdup("c1"));
    if (page_lacks) tell(g_strconcat("n1", page_lacks, NULL));
}

static bool page_leads(const char *uri)
{
    const char *from = webkit_web_view_get_uri(web);
    return profile->leads && committed && !page_lacks && plain == plain_page(uri) && from && g_str_has_prefix(uri, profile->leads) &&
           !strncmp(from, uri, (size_t)(strchr(uri + strlen("https://"), '/') - uri) + 1);
}

// ahead.js says whether the page went along.
static void page_went(GObject *view, GAsyncResult *result, gpointer data)
{
    g_autofree char *uri = data;
    g_autoptr(JSCValue) value = webkit_web_view_call_async_javascript_function_finish(WEBKIT_WEB_VIEW(view), result, NULL);
    ahead_gone(uri, value && jsc_value_is_boolean(value) && jsc_value_to_boolean(value));
}

static void page_go(const char *uri, bool over)
{
    GVariantDict to;
    g_variant_dict_init(&to, NULL);
    g_variant_dict_insert(&to, "to", "s", uri);
    g_variant_dict_insert(&to, "how", "s", over ? "replaceState" : "pushState");
    webkit_web_view_call_async_javascript_function(web, web_ahead_script, -1, g_variant_dict_end(&to), WORLD, NULL, NULL,
                                                   page_went, g_strdup(uri));
}

// False ends the session: the shell never sends anything else.
static bool command(const char *text)
{
    const char *value = text + 1;
    char *end;
    long number = strtol(value, &end, 10);
    if (strchr("ovzd", *text)) shown_rows = 0;
    switch (*text) {
    case 'o':
        close_window();
        g_clear_object(&first);
        fetch.refused = 0;
        painted = false;
        filled = -1;
        if (profile == &saved) {
            webkit_web_view_load_html(web, portal, NULL);
            return true;
        }
        if (!allowed(value) || !strcmp(value, "about:blank")) return false;
        open_asked(value, profile->login != NULL);
        return true;
    case 'w':
        if (profile == &saved || !allowed(value) || !strcmp(value, "about:blank")) return false;
        open_early(value);
        return true;
    case 'v':
        if (strcmp(value, WEB_PAGE_SIZE) && strcmp(value, WEB_SHORT_SIZE) && strcmp(value, WEB_TURNED_SIZE) &&
            strcmp(value, "240x320")) return false;
        height = atoi(strchr(value, 'x') + 1);
        // False if it has this size already, as for each page after the first.
        wpe_toplevel_resize(wpe_view_get_toplevel(surface()), web_width(height), height);
        return true;
    case 'z':
        if (*end || number < 50 || number > 200) return false;
        webkit_web_view_set_zoom_level(web, number / 100.0);
        return true;
    case 't': type(value); return true;
    case 'i': {
        int x, y;
        if (!*value || !strchr("mprl", *value) || sscanf(value + 1, "%d %d", &x, &y) != 2 || x < 0 || y < 0 || x >= WEB_WIDTH || y >= height) return false;
        web_keypad_point(surface(), *value, x, y, milliseconds());
        return true;
    }
    case 'a':
        if (*end || number < -1) return false;
        answer((int)number);
        return true;
    case 'd': return perform(value);
    case 'j':
        if (*end || (number != 0 && number != 1)) return false;
        return blocker_set(number);
    case 'g': return place_set(value);
    default: return false;
    }
}

// What the arrow keys and OK do depends on the page, so each waits for the
// answer to the one before it. The number keys wait with them: after a tap on a
// field they are letters. Some presses may queue while a page is busy.
static struct {
    struct { uint8_t key; uint32_t at; } keys[16];
    int count;
    bool busy, tapped;
} steps;

static void step_done(void)
{
    steps.busy = steps.tapped = false;
    if (hidden) steps.count = 0;
    // The shell forgot about the field when it sent the key.
    if (keypad.field) field_changed();
    step_next();
}

static void landed(GObject *view, GAsyncResult *result, gpointer data)
{
    (void)data;
    // An error means that the tap led to another page.
    g_autoptr(JSCValue) value = webkit_web_view_call_async_javascript_function_finish(WEBKIT_WEB_VIEW(view), result, NULL);
    step_done();
}

static void tell_key(int key, uint32_t age)
{
    tell(g_strdup_printf("k%d %u", key, age));
}

// On a map 2, 4, 6 and 8 pull in what lies there, 5 goes to where the phone is,
// and * and # zoom. If the map fills the page, so do the arrows and OK.
static struct { double x, y, dx, dy; int step; } drag;
static gboolean drag_on(gpointer unused)
{
    (void)unused;
    if (web_keypad_drag(surface(), drag.x, drag.y, drag.dx, drag.dy, drag.step++, milliseconds())) return G_SOURCE_CONTINUE;
    step_done();
    return G_SOURCE_REMOVE;
}

// A script of the page can run for many seconds, and nothing else happens then.
// The shell says so and lets Back end the page. WebKit watches what goes to the
// page by itself, and this watches the steps of the highlight.
enum { HUNG_MS = 2000 };
static guint hung_timer;
static bool hung;
static void tell_hung(bool now)
{
    if (hung != now) tell(g_strdup_printf("h%d", hung = now));
}

static gboolean step_late(gpointer unused)
{
    (void)unused;
    hung_timer = 0;
    tell_hung(true);
    return G_SOURCE_REMOVE;
}

static void responsive(GObject *view, GParamSpec *property, gpointer data)
{
    (void)property; (void)data;
    if (view == G_OBJECT(web)) tell_hung(!webkit_web_view_get_is_web_process_responsive(WEBKIT_WEB_VIEW(view)));
}

// A tool with a bar says what its keys do, which depends on what the page shows.
// Results come a while after the address changes, so look a few times.
static guint look_timer;
static int looks;
static void looked(GObject *view, GAsyncResult *result, gpointer data)
{
    (void)data;
    g_autoptr(JSCValue) value = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(view), result, NULL);
    if (!value || !jsc_value_is_boolean(value) || filled == jsc_value_to_boolean(value)) return;
    tell(g_strdup_printf("b%d", filled = jsc_value_to_boolean(value)));
}

static gboolean look(gpointer unused)
{
    (void)unused;
    if (!hidden) webkit_web_view_evaluate_javascript(web, "openflip.filled()", -1, WORLD, NULL, NULL, looked, NULL);
    if (--looks > 0) return G_SOURCE_CONTINUE;
    look_timer = 0;
    return G_SOURCE_REMOVE;
}

static void look_soon(int times)
{
    if (!profile->bar) return;
    looks = MAX(looks, times);
    if (!look_timer) look_timer = g_timeout_add(600, look, NULL);
}

static void stepped(GObject *view, GAsyncResult *result, gpointer data)
{
    look_soon(2);
    g_clear_handle_id(&hung_timer, g_source_remove);
    tell_hung(false);
    enum handset_key key = GPOINTER_TO_INT(data);
    g_autoptr(JSCValue) value = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(view), result, NULL);
    g_autofree char *answer = value && jsc_value_is_string(value) ? jsc_value_to_string(value) : NULL;
    double x, y, foot = 0, zoom = webkit_web_view_get_zoom_level(WEBKIT_WEB_VIEW(view));
    bool point = answer && sscanf(answer, "%lf %lf %lf", &x, &y, &foot) >= 2;
    if (hidden) ;
    else if (key == HS_STAR || key == HS_HASH) {
        if (point) web_keypad_wheel(surface(), x * zoom, y * zoom, key == HS_HASH, milliseconds());
        else tell_key(key, 0);
    }
    else if (key != HS_OK && key != HS_DIGIT_5 && point) {
        drag.x = x * zoom;
        drag.y = y * zoom;
        drag.dx = drag.dy = 0;
        if (key == HS_DIGIT_4 || key == HS_LEFT) drag.dx = WEB_WIDTH / 3;
        else if (key == HS_DIGIT_6 || key == HS_RIGHT) drag.dx = -WEB_WIDTH / 3;
        else if (key == HS_DIGIT_2 || key == HS_UP) drag.dy = WEB_WIDTH / 3;
        else drag.dy = -WEB_WIDTH / 3;
        drag.step = 0;
        tell(g_strdup_printf("s%d %d 0 %d", -(int)drag.dx, -(int)drag.dy, (int)lround(CLAMP(foot * zoom, 0, height))));
        g_timeout_add(16, drag_on, NULL);
        return;
    }
    else if (point) {
        web_keypad_tap(surface(), x * zoom, y * zoom, milliseconds());
        steps.tapped = true;
        webkit_web_view_call_async_javascript_function(WEBKIT_WEB_VIEW(view), "return openflip.landed()", -1,
                                                       NULL, WORLD, NULL, NULL, landed, NULL);
        return;
    }
    else if (answer && sscanf(answer, "pointer %lf %lf", &x, &y) == 2) tell(g_strdup_printf("d%.0f %.0f", x * zoom, y * zoom));
    else if (answer && !strcmp(answer, "tab")) {
        web_keypad_tab(surface(), key == HS_UP || key == HS_LEFT, milliseconds());
        stroked(1);
    }
    // Nothing to go to. The page may still know what to do, as a map does.
    else if (!value || !jsc_value_is_boolean(value) || !jsc_value_to_boolean(value)) {
        if (key == HS_LEFT_SOFT) tell_key(key, 0);
        else key_press(key);
    }
    step_done();
}

static void step_next(void)
{
    static const char *const script[] = {
        [HS_UP] = "openflip.move(0,-1)", [HS_DOWN] = "openflip.move(0,1)",
        [HS_LEFT] = "openflip.move(-1,0)", [HS_RIGHT] = "openflip.move(1,0)", [HS_OK] = "openflip.target()",
        [HS_LEFT_SOFT] = "openflip.foot()",
        [HS_DIGIT_2] = "openflip.pan(0,-1)", [HS_DIGIT_4] = "openflip.pan(-1,0)", [HS_DIGIT_6] = "openflip.pan(1,0)",
        [HS_DIGIT_8] = "openflip.pan(0,1)", [HS_HOLD_2] = "openflip.end(-1)", [HS_HOLD_8] = "openflip.end(1)",
        [HS_DIGIT_5] = "openflip.locate()", [HS_STAR] = "openflip.drag()", [HS_HASH] = "openflip.drag()"
    };
    while (steps.count) {
        int key = steps.keys[0].key;
        // In a field the number keys are letters. Most fields have the focus
        // before the tap on them is over.
        bool letter = keypad.field && key >= HS_DIGIT_0 && key != HS_STAR && key != HS_HASH;
        if (steps.busy && !(letter && steps.tapped)) return;
        // The shell has to hear of the field before it gets a key for it.
        if (letter ? field_timer != 0 : strokes != 0) return;
        uint32_t age = milliseconds() - steps.keys[0].at;
        memmove(steps.keys, steps.keys + 1, (size_t)--steps.count * sizeof *steps.keys);
        if (letter && online()) tell_key(key, age);
        else if (letter || key >= (int)G_N_ELEMENTS(script) || !script[key]) key_press(key);
        else {
            steps.busy = true;
            if (!hung_timer) hung_timer = g_timeout_add(HUNG_MS, step_late, NULL);
            webkit_web_view_evaluate_javascript(web, script[key], -1, WORLD, NULL, NULL, stepped, GINT_TO_POINTER(key));
        }
    }
}

static void press(enum handset_key key)
{
    if (steps.count == G_N_ELEMENTS(steps.keys)) return;
    steps.keys[steps.count].key = (uint8_t)key;
    steps.keys[steps.count++].at = milliseconds();
    step_next();
}

// A site's own script says that the page has come without what it's for, or that this is no longer so
static void site_says(JSCValue *value)
{
    if (profile == &browser || !profile->site_count) return;    // what any page says isn't the phone's word
    g_free(page_lacks);
    page_lacks = jsc_value_is_string(value) ? jsc_value_to_string(value) : NULL;
    if (!ahead.quiet) tell(page_lacks ? g_strconcat("n1", page_lacks, NULL) : g_strdup("n0"));
    else if (page_lacks) ahead_useless();
}

// The ride that the page follows, or an empty text if there is none
static void live_says(JSCValue *value)
{
    if (profile == &browser || !profile->site_count) return;
    g_autofree char *said = jsc_value_to_string(value);
    follows = *said != 0;
    char *line = g_strconcat("l", said, NULL);
    if (online()) say(STDIN_FILENO, line);      // also from a page that nobody has asked for yet
    else g_free(line);
}

// Some sites take only a real press on their "no". consent.js found the button, and says where.
static void consent_press(JSCValue *value)
{
    if (hidden || ahead.quiet || !jsc_value_is_array(value)) return;
    g_autoptr(JSCValue) x = jsc_value_object_get_property_at_index(value, 0), y = jsc_value_object_get_property_at_index(value, 1);
    double zoom = webkit_web_view_get_zoom_level(web);
    web_keypad_tap(surface(), jsc_value_to_double(x) * zoom, jsc_value_to_double(y) * zoom, milliseconds());
}

// How far a key scrolled the page, for the shell to move the picture: see glide.h. Further than a screen is a jump.
static void scrolled(JSCValue *value)
{
    if (hidden || !jsc_value_is_array(value)) return;
    double by[4];       // across, down, and the bars above and below
    for (guint i = 0; i < G_N_ELEMENTS(by); ++i) {
        g_autoptr(JSCValue) one = jsc_value_object_get_property_at_index(value, i);
        by[i] = jsc_value_to_double(one) * webkit_web_view_get_zoom_level(web);
        if (!(fabs(by[i]) < (i ? height : web_width(height)))) return;
    }
    tell(g_strdup_printf("s%d %d %d %d", (int)lround(by[0]), (int)lround(by[1]), (int)lround(by[2]), (int)lround(by[3])));
}

// A QR code of the page fills the screen, or no longer does.
static void code_says(JSCValue *value)
{
    code_open = jsc_value_to_boolean(value);
    tell(g_strdup(code_open ? "f1" : "f0"));
}

static void add_focus(WebKitWebView *view)
{
    // Many sites hide where the focus is. Without a pointer that is all there
    // is to go by, so this frame wins over theirs, also inside frames. White
    // around it shows on dark pages, and the tint where a box cuts the frame off.
    // WebKit's shadow in a link that goes over two lines reaches out of it, and
    // a film's own is what it shows through: see film_clear.
    static const char css[] = "[data-keypad],:focus-visible:not([role=listbox],[role=dialog],[role=menu],main){outline:5px solid #06f!important;outline-offset:-1px!important}"
        "[data-keypad]:not(video,[data-keypad=lines]){box-shadow:inset 0 0 0 100vmax rgb(0 102 255/.25),0 0 0 6px #fff!important}"
        "[data-keypad=lines]{background-color:rgb(0 102 255/.25)!important;box-shadow:0 0 0 6px #fff!important}"
        // WebKit's bar beside a page fades out over a second, which took 20 pictures for each key that scrolled.
        "::-webkit-scrollbar{display:none!important}";
    WebKitUserContentManager *content = webkit_web_view_get_user_content_manager(view);
    WebKitUserStyleSheet *sheet = webkit_user_style_sheet_new(css, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
                                                              WEBKIT_USER_STYLE_LEVEL_USER, NULL, NULL);
    WebKitUserScript *script = webkit_user_script_new_for_world(web_focus_script, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
        WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, WORLD, NULL, NULL);
    WebKitUserScript *code = webkit_user_script_new_for_world(web_code_script, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
        WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_END, WORLD, NULL, NULL);
    webkit_user_content_manager_add_script(content, code);
    webkit_user_script_unref(code);
    webkit_user_content_manager_add_style_sheet(content, sheet);
    webkit_user_content_manager_add_script(content, script);
    webkit_user_style_sheet_unref(sheet);
    webkit_user_script_unref(script);
}

// To find out why a site goes wrong on the phone: tests/web/diary.js, which says no more than it has to. Only
// somebody with root can ask for it, and the service throws away what the host prints unless they change that too.
static void diary_says(JSCValue *value)
{
    g_autofree char *line = jsc_value_to_string(value);
    g_printerr("OPENFLIP_WEB_DIARY %s\n", g_strdelimit(line, "\r\n", ' '));
}

static void add_diary(WebKitWebView *view)
{
    g_autofree char *text = NULL;
    const char *path = g_getenv("OPENFLIP_WEB_DIARY");
    if (!path || !g_file_get_contents(path, &text, NULL, NULL)) return;
    WebKitUserContentManager *content = webkit_web_view_get_user_content_manager(view);
    WebKitUserScript *script = webkit_user_script_new_for_world(text, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
        WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, WORLD, NULL, NULL);
    webkit_user_content_manager_add_script(content, script);
    webkit_user_script_unref(script);
}

// YouTube needs a word before it starts. That also goes to Browser, and to its
// films in frames of other sites.
static void add_youtube_script(WebKitWebView *view)
{
    static const char *const sites[] = { "https://*.youtube.com/*", "https://*.youtube-nocookie.com/*", NULL };
    WebKitUserScript *script = webkit_user_script_new(web_youtube_script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
                                                      WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, sites, NULL);
    webkit_user_content_manager_add_script(webkit_web_view_get_user_content_manager(view), script);
    webkit_user_script_unref(script);
}

// A page can't see or change its style. Its script is part of it, as if the site had sent it.
// The owner can turn the styles off. A tool keeps its scripts then, as its screens need them.
static void fit_sites(WebKitWebView *view)
{
    WebKitUserContentManager *content = webkit_web_view_get_user_content_manager(view);
    for (int i = 0; i < profile->site_count; ++i) {
        const struct web_site *site = profile->sites + i;
        if (site->style && !phone.plain) {
            WebKitUserStyleSheet *sheet = webkit_user_style_sheet_new(site->style, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
                                                                      WEBKIT_USER_STYLE_LEVEL_USER, site->pages, NULL);
            webkit_user_content_manager_add_style_sheet(content, sheet);
            webkit_user_style_sheet_unref(sheet);
        }
        if (site->script) {
            WebKitUserScript *script = webkit_user_script_new(site->script, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
                                                              WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, site->pages, NULL);
            webkit_user_content_manager_add_script(content, script);
            webkit_user_script_unref(script);
        }
    }
}

static gboolean input(gint fd, GIOCondition condition, gpointer data)
{
    (void)data;
    if (condition & DISCONNECTED) {
        input_watch = 0;
        stop((condition & G_IO_NVAL) != 0);
        return G_SOURCE_REMOVE;
    }
    char packet[COMMAND_MAX + 1];
    ssize_t n = receive(fd, (uint8_t *)packet, COMMAND_MAX);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return G_SOURCE_CONTINUE;
    bool valid = false;
    if (n > 0 && *packet != 'g') hurry();
    if (n == 1) {
        uint8_t key = (uint8_t)*packet;
        valid = permitted_key(key);
        if (key == WEB_SHOW || key == WEB_HIDE) show(key == WEB_SHOW);
        else if (valid && !hidden) press(key);
    } else if (n > 1 && online() && !memchr(packet, 0, (size_t)n)) {
        packet[n] = 0;
        valid = command(packet);
    }
    if (valid) return G_SOURCE_CONTINUE;
    input_watch = 0;
    if (n > 0) errno = EPROTO;
    stop(n != 0);
    return G_SOURCE_REMOVE;
}

static void progress(WebKitWebView *view, GParamSpec *property, gpointer data)
{
    (void)property; (void)data;
    static int told = -1;
    if (view != web) return;
    if (ahead.quiet) { told = -1; return; }
    int percent = webkit_web_view_is_loading(view) ? MIN((int)(webkit_web_view_get_estimated_load_progress(view) * 100), 99) : 100;
    if (percent == told || (percent < 100 && percent > told && percent - told < 5)) return;
    told = percent;
    tell(g_strdup_printf("p%d", percent));
}

static void playing(WebKitWebView *view, GParamSpec *property, gpointer data)
{
    (void)property; (void)data;
    if (view == web) tell(g_strdup_printf("m%d", webkit_web_view_is_playing_audio(view)));
}

static void changed(WebKitWebView *view, GParamSpec *property, gpointer data)
{
    (void)property; (void)data;
    if (view != web) return;
    look_soon(6);
    tell_page();
}

// A page starts as a blank sheet. Keep the phone's own opening screen until it
// has drawn something, or has finished with nothing to draw.
static bool blank_page(int rows)
{
    for (int i = 1; i < rows * web_width(rows); ++i)
        if (frame[i] != frame[0]) return false;
    return true;
}

static uint16_t shown_frame[WEB_PIXELS];
enum { FRAME_US = 50000 };

// The film of the page: see film.h. Its pictures and the page's own share the
// screen, so they also share its pace. A page that is busy for seconds keeps
// none of them waiting.
static struct film *film;
static struct film_box film_box;
static bool film_wide;      // it's larger across the screen
static guint film_watch, film_timer;
static int film_page;       // rows of the page in shown_frame
static uint8_t film_shows[WEB_PIXELS];     // and how clear it is in each pixel
static gint64 film_sent, film_asked;

static gboolean film_send(gpointer unused)
{
    (void)unused;
    film_timer = 0;
    if (hidden || !painted || film_page != height) return G_SOURCE_REMOVE;
    film_sent = g_get_monotonic_time();
    memcpy(frame, shown_frame, (size_t)(height * web_width(height)) * sizeof *frame);
    film_lay(film, &film_box, frame, film_shows, height);
    publish(STDIN_FILENO, height);
    return G_SOURCE_REMOVE;
}

static void film_next(gint64 wait)
{
    if (film_timer) return;
    if (wait <= 0) film_send(NULL);
    else film_timer = g_timeout_add((guint)(wait / 1000) + 1, film_send, NULL);
}

// The next process of the page draws without the GPU. The user loads the page
// again, as after any other crash, so nothing is sent twice by itself.
static void leave_gpu(void)
{
    dma = false;
    gpu_failed = true;
    web_acceleration(webkit_web_view_get_settings(web), FALSE);
}

static void rendered(WPEView *view, WPEBuffer *buffer, gpointer data)
{
    (void)view;
    if (data != web) return;
    int w = wpe_buffer_get_width(buffer), h = wpe_buffer_get_height(buffer);
    if (w != web_width(height) || h != height || hidden || ahead.quiet) return;
    static uint8_t clear[WEB_PIXELS];
    if (h != film_page) frame_rows = 0;         // the last one of another size is no use now
    if (!web_read_frame(buffer, dma, frame, film ? clear : NULL, WEB_PIXELS, h)) {
        if (dma) webkit_web_view_terminate_web_process(web);
        else stop(true);
        return;
    }
    frame_top = 0;      // one that had begun to leave has just been replaced
    if (!painted && online() && (!committed || (webkit_web_view_is_loading(web) && blank_page(h)))) return;
    painted = true;
    // Many pages draw the same again and again. The phone has that already.
    size_t count = (size_t)(h * w), size = count * sizeof *frame;
    if (film) film_clear(frame, clear, count);
    if (!frame_rows && shown_rows == h && !memcmp(frame, shown_frame, size) && !memcmp(clear, film_shows, count)) return;
    memcpy(shown_frame, frame, size);
    memcpy(film_shows, clear, count);
    shown_rows = film_page = h;
    if (!film_box.fit) {
        publish(STDIN_FILENO, h);
        return;
    }
    // The shell may still have to fetch this one.
    if (frame_rows) film_lay(film, &film_box, frame, film_shows, h);
    film_next(film_sent + FRAME_US - g_get_monotonic_time());
}

static gboolean film_arrived(gint pipe, GIOCondition condition, gpointer unused)
{
    (void)condition; (void)unused;
    char many[64];
    while (read(pipe, many, sizeof many) == (ssize_t)sizeof many);
    gint64 now = g_get_monotonic_time();
    if (film_box.fit) film_next(film_sent + FRAME_US - now);
    else if (!hidden && now - film_asked > G_USEC_PER_SEC) {
        film_asked = now;
        webkit_web_view_evaluate_javascript(web, "openflipFilm.find()", -1, WORLD, NULL, NULL, NULL, NULL);
    }
    return G_SOURCE_CONTINUE;
}

// What the page's menu can do for the film: see link.h.
static void film_tell(int words)
{
    static int told;
    if (words != told) tell(g_strdup_printf("v%d", told = words));
}

static void film_want(void)
{
    if (film) atomic_store(&film->wanted, film_box.fit && !hidden ? film_size(&film_box, height) : 0);
}

static void film_placed(JSCValue *value)
{
    g_autofree char *place = jsc_value_to_string(value);
    // An empty one ends the film, and the page is whole again.
    int words = 0, wide = 0;
    if (!film_box_parse(place, webkit_web_view_get_zoom_level(web), &film_box)) film_box.fit = 0;
    else if (sscanf(place, "%*s %*s %*s %*s %*s %d %d", &words, &wide) < 1 || words < 1 || words > 3) words = 1;
    film_wide = wide == 1;
    film_tell(words);
    film_want();
    // The page mostly draws itself anew when its film moves. Let it go first.
    film_next(FRAME_US);
}

static void film_end(void)
{
    if (!film) return;
    film_box.fit = 0;
    film_wide = false;
    film_tell(0);
    atomic_store(&film->owner, 0);
    atomic_store(&film->count, 0);
    film_want();
}

// Only with the plugin. Without it WebKit paints films itself.
static void film_start(WebKitWebContext *context)
{
    // YouTube keeps its page busy for seconds. With WPE's own 0.2 seconds of film ready the film stops meanwhile.
    g_setenv("WPE_MSE_QUEUE_SECONDS", "10", FALSE);
    static const char *const folders[] = { "GST_PLUGIN_PATH_1_0", "GST_PLUGIN_SYSTEM_PATH_1_0" };
    bool there = false;
    for (size_t i = 0; i < G_N_ELEMENTS(folders) && !there; i++) {
        g_autofree char *plugin = g_build_filename(g_getenv(folders[i]) ? g_getenv(folders[i]) : "/", FILM_PLUGIN, NULL);
        there = !access(plugin, R_OK);
    }
    g_autofree char *path = g_build_filename(g_get_user_runtime_dir(), "film", NULL), *pipe = g_strconcat(path, FILM_PIPE, NULL);
    int wake;
    if (!there || !(film = film_open(path, &wake))) return;
    g_setenv(FILM_ENV, path, TRUE);
    g_setenv("WEBKIT_GST_HOLE_PUNCH_QUIRK", "westeros", TRUE);
    webkit_web_context_add_path_to_sandbox(context, path, FALSE);
    webkit_web_context_add_path_to_sandbox(context, pipe, FALSE);
    film_watch = g_unix_fd_add(wake, G_IO_IN, film_arrived, NULL);
}

static void film_follow(WebKitWebView *view)
{
    WebKitUserContentManager *content = webkit_web_view_get_user_content_manager(view);
    // WebKit on other machines only leaves the film out. It leaves a background out
    // with it, but not a shadow. See film_clear.
    WebKitUserStyleSheet *sheet = webkit_user_style_sheet_new("video{box-shadow:inset 0 0 0 9999px #000!important}"
        // And a film that film.js made full screen is as large as that, whatever the site's own size for it is.
        "[openflip-full],[openflip-full] [data-keypad]{outline:0!important}"
        "video[openflip-full]{position:fixed!important;inset:0!important;width:100%!important;height:100%!important;min-width:0!important;"
        "min-height:0!important;max-width:none!important;max-height:none!important;margin:0!important;border:0!important;"
        "padding:0!important;background:#000!important;transform:none!important;object-fit:contain!important}"
        // WebKit's own size for subtitles would be 5 dots on the page.
        "video::cue{font-size:calc(13*var(--openflip-dot,1px))!important}"
        "video[openflip-full]::cue{font-size:calc(17*var(--openflip-dot,1px))!important}",
        WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_STYLE_LEVEL_USER, NULL, NULL);
    WebKitUserScript *script = webkit_user_script_new_for_world(web_film_script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
        WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, WORLD, NULL, NULL);
    webkit_user_content_manager_add_style_sheet(content, sheet);
    webkit_user_content_manager_add_script(content, script);
    webkit_user_style_sheet_unref(sheet);
    webkit_user_script_unref(script);
}

// What our own scripts tell the host. A window has the same content manager as the page below it, because WebKit
// takes that from the page that opens it, and WebKit doesn't say which of the two a message is from. So the script
// that comes first puts the document's name on each one. Once there was a window the host asks the view in front
// for that name, and throws away what another one said: a shop could otherwise press a button in PayPal's window,
// or lay a film over it. Only a ride goes on below a window. How far a page scrolled is the answer to a key, which
// only the one in front gets, and it has to be there before the picture.
static const struct word { const char *name; void (*act)(JSCValue *); enum { FRONT, BOTTOM, ANY } from; } words[] = {
    { "site", site_says, FRONT }, { "live", live_says, BOTTOM }, { "press", consent_press, FRONT },
    { "code", code_says, FRONT }, { "film", film_placed, FRONT }, { "scroll", scrolled, ANY }, { "diary", diary_says, ANY }
};
struct said { const struct word *word; JSCValue *value; char *page; };

static WebKitWebView *speaker(const struct word *word) { return word->from == BOTTOM && below.view ? below.view : web; }

static void said_by(GObject *view, GAsyncResult *result, gpointer data)
{
    struct said *said = data;
    g_autoptr(JSCValue) page = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(view), result, NULL);
    g_autofree char *name = page ? jsc_value_to_string(page) : NULL;
    if (view == G_OBJECT(speaker(said->word)) && !g_strcmp0(name, said->page)) said->word->act(said->value);
    g_object_unref(said->value);
    g_free(said->page);
    g_free(said);
}

static void heard(WebKitUserContentManager *content, JSCValue *value, gpointer data)
{
    (void)content;
    const struct word *word = data;
    g_autoptr(JSCValue) page = jsc_value_object_get_property_at_index(value, 0), what = jsc_value_object_get_property_at_index(value, 1);
    if (!below.opened || word->from == ANY) {
        word->act(what);
        return;
    }
    struct said *said = g_new(struct said, 1);
    *said = (struct said){ word, g_steal_pointer(&what), jsc_value_to_string(page) };
    webkit_web_view_evaluate_javascript(speaker(word), "openflipPage", -1, WORLD, NULL, NULL, said_by, said);
}

// Before any other script, as that one names the document for them.
static void listen_to(WebKitWebView *view)
{
    static const char name[] = "{ const all = UserMessageHandler.prototype, post = all.postMessage, page = globalThis.openflipPage = String(Math.random());"
                               " all.postMessage = function (what) { return post.call(this, [page, what]); }; }";
    WebKitUserContentManager *content = webkit_web_view_get_user_content_manager(view);
    WebKitUserScript *script = webkit_user_script_new_for_world(name, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
        WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, WORLD, NULL, NULL);
    webkit_user_content_manager_add_script(content, script);
    webkit_user_script_unref(script);
    for (size_t i = 0; i < G_N_ELEMENTS(words); ++i) {
        g_autofree char *signal = g_strconcat("script-message-received::", words[i].name, NULL);
        g_signal_connect(content, signal, G_CALLBACK(heard), (gpointer)(words + i));
        webkit_user_content_manager_register_script_message_handler(content, words[i].name, WORLD);
    }
}

// The panel shows about 20 pictures a second, and each one costs the processor
// as much as a good deal of script. So WebKit gets the next buffer only when it
// is time for another picture. That is soon after a key or while sound plays.
// A page that loads, or moves by itself, has to do with fewer. The first change
// after a pause is never delayed.
enum { LOADING_US = 250000, ALONE_US = 200000, TOUCHED_US = 1500000 };
static gboolean (*present)(WPEView *, WPEBuffer *, const WPERectangle *, guint, GError **);
static WPEBuffer *held;
static guint pace_timer;
static gint64 presented;

static gint64 frame_gap(gint64 now)
{
    if (now - touched < TOUCHED_US || webkit_web_view_is_playing_audio(web)) return FRAME_US;
    return webkit_web_view_is_loading(web) ? LOADING_US : ALONE_US;
}

static gboolean present_held(gpointer view)
{
    g_autoptr(WPEBuffer) buffer = g_steal_pointer(&held);
    pace_timer = 0;
    presented = g_get_monotonic_time();
    present(view, buffer, NULL, 0, NULL);
    return G_SOURCE_REMOVE;
}

static gboolean present_paced(WPEView *view, WPEBuffer *buffer, const WPERectangle *damage,
                              guint count, GError **error)
{
    // One from the page below a window, which drew it before it was hidden
    if (view != surface()) return present(view, buffer, damage, count, error);
    gint64 now = g_get_monotonic_time(), wait = presented + frame_gap(now) - now;
    if (wait <= 0 && !pace_timer) {
        presented = now;
        return present(view, buffer, damage, count, error);
    }
    g_set_object(&held, buffer);
    if (!pace_timer) pace_timer = g_timeout_add((guint)(wait / 1000) + 1, present_held, view);
    return TRUE;
}

// Somebody presses a key, so show what comes of it at once.
static void hurry(void)
{
    touched = g_get_monotonic_time();
    if (!pace_timer) return;
    g_source_remove(pace_timer);
    present_held(surface());
}

// Where a dedicated tool may not go, the shell offers Browser. It has its own
// profile, so the other site never sees this tool's session.
static void offered(int choice) { (void)choice; }
static void offer(const char *uri)
{
    if (browser_address(uri) && strcmp(uri, "about:blank") && strlen(uri) < WEB_URL_MAX)
        ask(g_strdup_printf("ql%s", uri), offered);
}

static void follow(const char *uri)
{
    if (allowed(uri)) webkit_web_view_load_uri(web, uri);
    else if (profile == &browser && g_str_has_prefix(uri, "http://")) {
        // Browser is HTTPS only. Most sites that still link to http answer.
        g_autofree char *secure = g_strconcat("https://", uri + 7, NULL);
        if (browser_address(secure)) webkit_web_view_load_uri(web, secure);
    } else if (profile != &browser) offer(uri);
}

// Cloudflare marks the page that runs its check. Smaller headings bring the box that it may want ticked
// onto the screen. The shell says how long this takes.
static void check_tell(void)
{
    static const char css[] = ".main-content{margin:0!important;padding:10px 16px!important}"
        ".main-content h1{font-size:18px!important}.main-content h2{font-size:16px!important;margin:4px 0!important}"
        ".main-content p{font-size:15px!important}.main-content>*{margin-top:4px!important;margin-bottom:4px!important}";
    static WebKitUserStyleSheet *sheet;
    static bool styled;
    tell(g_strdup_printf("c%d", check.on));
    if (styled == check.on) return;
    WebKitUserContentManager *content = webkit_web_view_get_user_content_manager(web);
    if (!sheet) sheet = webkit_user_style_sheet_new(css, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME, WEBKIT_USER_STYLE_LEVEL_USER, NULL, NULL);
    ((styled = check.on) ? webkit_user_content_manager_add_style_sheet : webkit_user_content_manager_remove_style_sheet)(content, sheet);
}

static void checks(WebKitURIResponse *response)
{
    SoupMessageHeaders *headers = webkit_uri_response_get_http_headers(response);
    bool was = check.on;
    check.on = headers && !g_strcmp0(soup_message_headers_get_one(headers, "cf-mitigated"), "challenge");
    // The shell forgets about a check with each page that somebody opens, so it hears of the next one again.
    if (was || check.on) check_tell();
}

// Whether somebody is signed in, as the site's script in native/web/sites found out
static void account(GObject *view, GAsyncResult *result, gpointer data)
{
    (void)data;
    g_autoptr(JSCValue) value = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(view), result, NULL);
    // The start screen wants to know too, so this isn't for the page alone.
    if (!value || !jsc_value_is_boolean(value)) return;
    char *text = g_strdup_printf("i%d", jsc_value_to_boolean(value));
    say(STDIN_FILENO, text);
}

static gboolean decide(WebKitWebView *view, WebKitPolicyDecision *decision,
                       WebKitPolicyDecisionType type, gpointer data)
{
    (void)data;
    bool use = false, front = view == web;
    if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE) {
        WebKitResponsePolicyDecision *response = WEBKIT_RESPONSE_POLICY_DECISION(decision);
        const char *uri = webkit_uri_request_get_uri(webkit_response_policy_decision_get_request(response));
        bool top = webkit_response_policy_decision_is_main_frame_main_resource(response);
        bool readable = webkit_response_policy_decision_is_mime_type_supported(response);
        if (online() && (!readable || fetch_meant(webkit_response_policy_decision_get_response(response), top))) {
            if (fetch_may(top && front)) webkit_policy_decision_download(decision);
            else webkit_policy_decision_ignore(decision);
            return TRUE;
        }
        use = readable && (!top || allowed(uri));
        if (!front) ;                   // the page below a window only goes where it may
        else if (top && !allowed(uri)) offer(uri);
        else if (top && !readable) problem('k', NULL);
        else if (top && !plain && plain_page(uri)) {
            // From a site with the other name back to the tool's own page
            use = false;
            page_load(uri);
        }
        else if (top) {
            answer_ahead(uri);
            decline_cookies(uri);
            checks(webkit_response_policy_decision_get_response(response));
        }
    } else {
        WebKitNavigationAction *action = webkit_navigation_policy_decision_get_navigation_action(
            WEBKIT_NAVIGATION_POLICY_DECISION(decision));
        const char *uri = webkit_uri_request_get_uri(webkit_navigation_action_get_request(action));
        bool gesture = webkit_navigation_action_is_user_gesture(action);
        // A file that the page's script made
        if (online() && gesture && g_str_has_prefix(uri, "blob:")) {
            webkit_policy_decision_download(decision);
            return TRUE;
        }
        if (type == WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) {
            // Links go on here. A form that wants a window gets one, or what it sends would be lost.
            if (front && !below.view && !g_strcmp0(webkit_uri_request_get_http_method(webkit_navigation_action_get_request(action)), "POST"))
                use = gesture && allowed(uri);
            else if (front && online() && gesture) follow(uri);
        } else if (allowed(uri)) use = true;
        else if (!online()) use = false;
        else if (local_frame(uri)) use = true;
        else if (webkit_navigation_action_get_navigation_type(action) == WEBKIT_NAVIGATION_TYPE_LINK_CLICKED ||
                 g_str_has_prefix(uri, "http://")) {
            if (front && (gesture || profile == &browser)) follow(uri);
        } else
            // Sign-in checks and payment forms live in frames from other
            // sites. The response tells a frame from the page itself.
            use = browser_address(uri);
    }
    if (use) webkit_policy_decision_use(decision);
    else webkit_policy_decision_ignore(decision);
    return TRUE;
}

static gboolean slow(gpointer unused)
{
    (void)unused;
    tell(g_strdup("xt\n"));
    return G_SOURCE_CONTINUE;
}

static void wait_for_answer(void)
{
    g_clear_handle_id(&slow_timer, g_source_remove);
    slow_timer = g_timeout_add_seconds(45, slow, NULL);
}

static void loaded(WebKitWebView *view, WebKitLoadEvent event, gpointer data)
{
    (void)data;
    const char *uri = webkit_web_view_get_uri(view);
    bool blank = !g_strcmp0(uri, "about:blank");
    if (view != web) return;        // the page below a window
    if (event == WEBKIT_LOAD_STARTED) {
        keypad = (struct web_keypad){0};
        committed = false;
        g_clear_pointer(&page_lacks, g_free);
        if (!blank) wait_for_answer();
    } else if (event == WEBKIT_LOAD_COMMITTED) {
        g_clear_handle_id(&slow_timer, g_source_remove);
        // Verify redirects before anything of the page is shown.
        if (!allowed(uri) && !blank) {
            webkit_web_view_stop_loading(view);
            offer(uri);
            return;
        }
        committed = true;
        if (ahead_checked()) return;
        hide_ads(uri);
        film_end();
        code_gone();
        // Where a window goes by itself, before its owner does anything, is where it begins.
        if (!first || (below.view && touched < below.opened)) g_set_object(&first, webkit_back_forward_list_get_current_item(webkit_web_view_get_back_forward_list(view)));
        tell_page();
    } else if (event == WEBKIT_LOAD_FINISHED) {
        look_soon(6);
        g_clear_handle_id(&slow_timer, g_source_remove);
        tell_page();
        if (profile->login)
            webkit_web_view_evaluate_javascript(view, "({ in: true, out: false })[document.documentElement.dataset.openflipAccount]",
                                                -1, WORLD, NULL, NULL, account, NULL);
        if (ahead.next) ahead_go();
    }
}

static void picture_back(void)
{
    if (!below.picture || below.view || hidden) return;
    if (below.rows == height && !painted) {
        memcpy(frame, below.picture, sizeof frame);
        memcpy(shown_frame, frame, sizeof frame);
        painted = true;
        shown_rows = film_page = height;
        publish(STDIN_FILENO, height);
    }
    g_clear_pointer(&below.picture, g_free);
}

// Puts the other view in front, without anything that was only about the one before.
static void bring(WebKitWebView *view)
{
    double zoom = webkit_web_view_get_zoom_level(web);
    answer(-1);
    film_end();
    code_gone();
    g_clear_handle_id(&slow_timer, g_source_remove);
    // WebKit draws no more in a view until its last picture was taken.
    if (pace_timer) {
        g_source_remove(pace_timer);
        present_held(surface());
    }
    if (keypad.field) field_left();
    keypad = (struct web_keypad){0};
    wpe_view_set_visible(surface(), FALSE);
    web = view;
    field = field_of(webkit_web_view_get_input_method_context(web));
    if ((keypad.field = field->in)) field_changed();
    painted = false;
    shown_rows = 0;
    filled = -1;
    webkit_web_view_set_zoom_level(web, zoom);
    wpe_toplevel_resize(wpe_view_get_toplevel(surface()), web_width(height), height);
    wpe_view_set_visible(surface(), !hidden);
}

static void close_window(void)
{
    if (!below.view) return;
    WebKitWebView *window = web;
    g_signal_handlers_disconnect_by_data(surface(), window);
    g_signal_handlers_disconnect_by_data(window, &profile);
    bring(g_steal_pointer(&below.view));
    g_clear_object(&first);
    first = g_steal_pointer(&below.first);
    committed = !page_empty();
    hide_ads(webkit_web_view_get_uri(web));
    progress(web, NULL, NULL);
    tell_page();
    picture_back();
    // It may be one of its own signals that ends it. The page below then hears that its window is closed.
    g_idle_add_once(g_object_unref, window);
}

static void window_closed(WebKitWebView *view, gpointer data)
{
    (void)data;
    if (below.view && view == web) close_window();
}

// So that the shell shows the page below with what went wrong, which is where another try begins.
static bool window_failed(void)
{
    bool window = below.view;
    close_window();
    return window;
}

static gboolean load_failed(WebKitWebView *view, WebKitLoadEvent event, const char *uri,
                            GError *error, gpointer data)
{
    (void)data;
    // What is on the screen already stays. A film with an address of its own gets here while it plays, when
    // its player takes over from the page that loads it.
    if (event == WEBKIT_LOAD_COMMITTED || view != web) return TRUE;
    if (g_error_matches(error, WEBKIT_NETWORK_ERROR, WEBKIT_NETWORK_ERROR_CANCELLED) ||
        g_error_matches(error, WEBKIT_POLICY_ERROR, WEBKIT_POLICY_ERROR_FRAME_LOAD_INTERRUPTED_BY_POLICY_CHANGE)) {
        g_clear_handle_id(&slow_timer, g_source_remove);
        return TRUE;
    }
    if (!online()) stop(true);
    else problem(error->domain == G_RESOLVER_ERROR ? 'd' : 'n', window_failed() ? NULL : uri);
    return TRUE;
}

static gboolean tls_failed(WebKitWebView *view, const char *uri, GTlsCertificate *certificate,
                           GTlsCertificateFlags errors, gpointer data)
{
    (void)certificate; (void)data;
    if (view != web) return TRUE;
    problem(errors & (G_TLS_CERTIFICATE_EXPIRED | G_TLS_CERTIFICATE_NOT_ACTIVATED) ? 'c' : 's', window_failed() ? NULL : uri);
    return TRUE;
}

static void terminated(WebKitWebView *view, WebKitWebProcessTerminationReason reason, gpointer data)
{
    (void)data;
    // A window shares the page's process as a rule, and then the page reports it too.
    bool window = below.view && view == web;
    close_window();
    if (window) return;
    keypad = (struct web_keypad){0};
    film_end();
    answer(-1);
    if (dma && reason != WEBKIT_WEB_PROCESS_EXCEEDED_MEMORY_LIMIT) leave_gpu();
    if (!online()) stop(true);
    else problem(reason == WEBKIT_WEB_PROCESS_EXCEEDED_MEMORY_LIMIT ? 'm' : 'e', NULL);
}

static gboolean full_screen(WebKitWebView *view, gpointer data)
{
    (void)data;
    if (view == web) tell(g_strdup(film_wide ? "f2" : "f1"));
    return FALSE;
}

static gboolean small_screen(WebKitWebView *view, gpointer data)
{
    (void)data;
    if (view == web) tell(g_strdup("f0"));
    return FALSE;
}

static void follow_view(WebKitWebView *view);

// Shops open PayPal in a window of its own and talk with it until somebody has paid. Only a press of the owner's
// opens one, there is one at a time, and it may go where the page may.
static WebKitWebView *open_window(WebKitWebView *view, WebKitNavigationAction *action, gpointer data)
{
    (void)data;
    const char *uri = webkit_uri_request_get_uri(webkit_navigation_action_get_request(action));
    bool blank = !uri || !*uri || !strcmp(uri, "about:blank");
    if (!online() || hidden || view != web || !webkit_navigation_action_is_user_gesture(action)) return NULL;
    if (below.view || !(blank || allowed(uri))) {
        if (!blank) follow(uri);
        return NULL;
    }
    WebKitWebView *window = g_object_new(WEBKIT_TYPE_WEB_VIEW, "related-view", view, "settings", webkit_web_view_get_settings(view),
                                         "user-content-manager", webkit_web_view_get_user_content_manager(view), NULL);
    follow_view(window);
    below.first = g_steal_pointer(&first);
    below.opened = g_get_monotonic_time();
    below.view = view;
    g_free(below.picture);
    below.picture = g_memdup2(shown_frame, sizeof shown_frame);
    below.rows = shown_rows;
    bring(window);
    committed = false;
    wait_for_answer();
    return window;
}

static WebKitPermissionRequest *locating;

static void located_done(int choice)
{
    g_autoptr(WebKitPermissionRequest) request = g_steal_pointer(&locating);
    located.yes = !choice;
    if (located.yes) webkit_permission_request_allow(request);
    else webkit_permission_request_deny(request);
}

static gboolean permission(WebKitWebView *view, WebKitPermissionRequest *request, gpointer data)
{
    (void)data;
    g_autofree char *site = origin(webkit_web_view_get_uri(view));
    enum consent consent = view == web && WEBKIT_IS_GEOLOCATION_PERMISSION_REQUEST(request) ? may_locate(site) : REFUSE;
    if (consent == ALLOW) webkit_permission_request_allow(request);
    else if (consent == REFUSE) webkit_permission_request_deny(request);
    else {
        answer(-1);
        g_free(located.site);
        located.site = g_steal_pointer(&site);
        located.yes = false;
        locating = g_object_ref(request);
        ask(g_strdup("qp"), located_done);
    }
    return TRUE;
}

static gboolean permission_query(WebKitWebView *view, WebKitPermissionStateQuery *query, gpointer data)
{
    (void)view; (void)data;
    bool where = !g_strcmp0(webkit_permission_state_query_get_name(query), "geolocation");
    g_autofree char *site = webkit_security_origin_to_string(webkit_permission_state_query_get_security_origin(query));
    enum consent consent = where ? may_locate(site) : REFUSE;
    webkit_permission_state_query_finish(query, consent == ALLOW ? WEBKIT_PERMISSION_STATE_GRANTED :
        consent == ASK ? WEBKIT_PERMISSION_STATE_PROMPT : WEBKIT_PERMISSION_STATE_DENIED);
    return TRUE;
}

static gboolean deny_auth(WebKitWebView *view, WebKitAuthenticationRequest *request, gpointer data)
{
    (void)view; (void)data;
    webkit_authentication_request_cancel(request);
    return TRUE;
}

static gboolean deny_file(WebKitWebView *view, WebKitFileChooserRequest *request, gpointer data)
{
    (void)view; (void)data;
    webkit_file_chooser_request_cancel(request);
    return TRUE;
}

// Scripts wait for the answer. Closing the question counts as Cancel.
static WebKitScriptDialog *dialog;
static void dialog_done(int choice)
{
    WebKitScriptDialog *last = g_steal_pointer(&dialog);
    WebKitScriptDialogType type = webkit_script_dialog_get_dialog_type(last);
    if (type == WEBKIT_SCRIPT_DIALOG_CONFIRM || type == WEBKIT_SCRIPT_DIALOG_BEFORE_UNLOAD_CONFIRM)
        webkit_script_dialog_confirm_set_confirmed(last, choice == 0);
    webkit_script_dialog_close(last);
    webkit_script_dialog_unref(last);
}

static gboolean script_dialog(WebKitWebView *view, WebKitScriptDialog *next, gpointer data)
{
    (void)data;
    WebKitScriptDialogType type = webkit_script_dialog_get_dialog_type(next);
    // A prompt needs text that no form asked for, and a question from below a window would seem to come from that.
    // Unanswered, it is a cancel.
    if (!online() || view != web || type == WEBKIT_SCRIPT_DIALOG_PROMPT) return TRUE;
    char kind = type == WEBKIT_SCRIPT_DIALOG_ALERT ? 'a' : type == WEBKIT_SCRIPT_DIALOG_CONFIRM ? 'c' : 'u';
    const char *message = webkit_script_dialog_get_message(next);
    g_autofree char *cut = message ? g_utf8_substring(message, 0, MIN(g_utf8_strlen(message, -1), 600)) : NULL;
    answer(-1);
    dialog = webkit_script_dialog_ref(next);
    ask(g_strdup_printf("q%c%s", kind, cut ? cut : ""), dialog_done);
    return TRUE;
}

// Drop-down lists. WebKit owns the items, the phone draws them.
static WebKitOptionMenu *options;
static void options_closed(WebKitOptionMenu *menu, gpointer data);
static void options_done(int choice)
{
    g_autoptr(WebKitOptionMenu) menu = g_steal_pointer(&options);
    g_signal_handlers_disconnect_by_func(menu, options_closed, NULL);
    if (choice >= 0 && choice < (int)webkit_option_menu_get_n_items(menu))
        webkit_option_menu_activate_item(menu, (guint)choice);
    webkit_option_menu_close(menu);
}

static void options_closed(WebKitOptionMenu *menu, gpointer data)
{
    (void)data;
    if (menu != options || answered != options_done) return;
    tell(g_strdup("q"));
    answer(-1);
}

static gboolean show_options(WebKitWebView *view, WebKitOptionMenu *menu, WebKitRectangle *area, gpointer data)
{
    (void)area; (void)data;
    guint count = webkit_option_menu_get_n_items(menu), selected = 0;
    if (!online() || view != web || !count) return FALSE;
    GString *text = g_string_new(NULL);
    for (guint i = 0; i < count; ++i) {
        WebKitOptionMenuItem *item = webkit_option_menu_get_item(menu, i);
        if (webkit_option_menu_item_is_selected(item)) selected = i;
        bool use = webkit_option_menu_item_is_enabled(item) && !webkit_option_menu_item_is_group_label(item);
        const char *label = webkit_option_menu_item_get_label(item);
        g_autofree char *line = g_strdelimit(g_strdup(label ? label : ""), "\r\n\t", ' ');
        g_string_append_printf(text, "\n%c%s", use ? ' ' : '-', line);
    }
    g_autofree char *start = g_strdup_printf("qo%u", selected);
    g_string_prepend(text, start);
    answer(-1);
    options = g_object_ref(menu);
    g_signal_connect(menu, "close", G_CALLBACK(options_closed), NULL);
    ask(g_string_free(text, FALSE), options_done);
    return TRUE;
}

static gboolean deny_notification(WebKitWebView *view, WebKitNotification *notification, gpointer data)
{
    (void)view; (void)notification; (void)data;
    return TRUE;
}

// What both the page and a window that it opens need
static void follow_view(WebKitWebView *view)
{
    g_autoptr(WebKitInputMethodContext) im = g_object_new(keypad_input_get_type(), NULL);
    webkit_web_view_set_input_method_context(view, im);
    g_signal_connect(webkit_web_view_get_wpe_view(view), "buffer-rendered", G_CALLBACK(rendered), view);
    g_signal_connect(view, "decide-policy", G_CALLBACK(decide), &profile);
    g_signal_connect(view, "load-changed", G_CALLBACK(loaded), &profile);
    g_signal_connect(view, "notify::estimated-load-progress", G_CALLBACK(progress), &profile);
    g_signal_connect(view, "notify::is-loading", G_CALLBACK(progress), &profile);
    g_signal_connect(view, "notify::is-playing-audio", G_CALLBACK(playing), &profile);
    g_signal_connect(view, "notify::is-web-process-responsive", G_CALLBACK(responsive), &profile);
    g_signal_connect(view, "notify::uri", G_CALLBACK(changed), &profile);
    g_signal_connect(view, "notify::title", G_CALLBACK(changed), &profile);
    g_signal_connect(view, "enter-fullscreen", G_CALLBACK(full_screen), &profile);
    g_signal_connect(view, "leave-fullscreen", G_CALLBACK(small_screen), &profile);
    g_signal_connect(view, "close", G_CALLBACK(window_closed), &profile);
    g_signal_connect(view, "load-failed", G_CALLBACK(load_failed), &profile);
    g_signal_connect(view, "load-failed-with-tls-errors", G_CALLBACK(tls_failed), &profile);
    g_signal_connect(view, "web-process-terminated", G_CALLBACK(terminated), &profile);
    g_signal_connect(view, "create", G_CALLBACK(open_window), &profile);
    g_signal_connect(view, "permission-request", G_CALLBACK(permission), &profile);
    g_signal_connect(view, "query-permission-state", G_CALLBACK(permission_query), &profile);
    g_signal_connect(view, "authenticate", G_CALLBACK(deny_auth), &profile);
    g_signal_connect(view, "run-file-chooser", G_CALLBACK(deny_file), &profile);
    g_signal_connect(view, "script-dialog", G_CALLBACK(script_dialog), &profile);
    g_signal_connect(view, "show-option-menu", G_CALLBACK(show_options), &profile);
    g_signal_connect(view, "show-notification", G_CALLBACK(deny_notification), &profile);
}

// One web service owns about 250 MB. Let each page tidy up well before that,
// and end a page that will not, so the phone can say why.
static WebKitWebContext *new_context(void)
{
    g_autoptr(WebKitMemoryPressureSettings) memory = webkit_memory_pressure_settings_new();
    // Tidying up costs time, and the page then decodes its pictures again, so it
    // starts late. WebKit shall never end a page for its size, since the service
    // has the last word. For 0 an engine without our change takes 90 % of the phone's
    // memory, so name a size that no page here can have. Strict goes first, or WebKit
    // refuses the other one.
    webkit_memory_pressure_settings_set_memory_limit(memory, 280);
    webkit_memory_pressure_settings_set_strict_threshold(memory, 0.75);
    webkit_memory_pressure_settings_set_conservative_threshold(memory, 0.5);
    webkit_memory_pressure_settings_set_kill_threshold(memory, 10);
    webkit_memory_pressure_settings_set_poll_interval(memory, 10);
    WebKitWebContext *context = g_object_new(WEBKIT_TYPE_WEB_CONTEXT, "memory-pressure-settings", memory,
                                             "time-zone-override", *phone.zone ? phone.zone : NULL, NULL);
    const char *reads[3];
    languages(reads, phone.language, phone.zone);
    webkit_web_context_set_preferred_languages(context, reads);
    webkit_web_context_set_cache_model(context, WEBKIT_CACHE_MODEL_DOCUMENT_BROWSER);
    places = webkit_web_context_get_geolocation_manager(context);
    g_signal_connect(places, "start", G_CALLBACK(place_wanted), NULL);
    g_signal_connect(places, "stop", G_CALLBACK(place_unwanted), NULL);
    return context;
}

// A folder for what the page's process would otherwise work out anew at each visit. The sandbox
// hides every other one. Each tool has its own, so one site can't leave another a program.
static char *keep_work(WebKitWebContext *context, const char *name)
{
    const char *cache = getenv("CACHE_DIRECTORY");
    g_autofree char *dir = cache && online() ? profile_dir(cache) : NULL;
    g_autofree char *path = dir ? g_build_filename(dir, name, NULL) : NULL;
    if (!path || (mkdir(path, 0700) && errno != EEXIST)) return NULL;
    webkit_web_context_add_path_to_sandbox(context, path, FALSE);
    return g_steal_pointer(&path);
}

static void keep_works(WebKitWebContext *context)
{
    // A program for each new effect takes this phone's processor many milliseconds.
    g_autofree char *gpu = dma ? keep_work(context, "gpu") : NULL;
    if (gpu) {
        g_setenv("MESA_SHADER_CACHE_DIR", gpu, FALSE);
        g_setenv("MESA_SHADER_CACHE_MAX_SIZE", "4M", FALSE);
    }
    // The page's scripts as WebKit translated them. Browser shows many sites, which would share them.
    g_autofree char *scripts = profile != &browser ? keep_work(context, "scripts") : NULL;
    if (scripts) g_setenv("WEBKIT_SCRIPT_BYTECODE_DIR", scripts, FALSE);
    // WebKit opens the folder of GStreamer's list to the page. So if there is no list yet, its
    // place mustn't be the one with the host's own files.
    g_autofree char *dir = g_build_filename(g_get_user_runtime_dir(), "gst", NULL), *list = g_build_filename(dir, "registry.bin", NULL);
    bool made = !access(PLUGINS_LIST, R_OK);
    if (!made) mkdir(dir, 0700);
    g_setenv("GST_REGISTRY", made ? PLUGINS_LIST : list, TRUE);
}

// What YouTube's own "Reject all" leaves behind. Its question comes with the page, so answer_ahead() would be too late,
// and covers all of it. Only for a new set of cookies: what is there already stays as it is. This is the cookie as
// YouTube set it on 2 January 2027. The first number in it is 1 for a no and 2 for a yes.
#define YOUTUBE_NO "CAESFwgDEgoxMDUwNTA2NDEzGgVlbi1HQiABGgYIgPzg2QY"
static void decline_youtube(WebKitCookieManager *cookies)
{
    if (!allowed("https://m.youtube.com/")) return;
    SoupCookie *no = soup_cookie_new("SOCS", YOUTUBE_NO, ".youtube.com", "/", 395 * 24 * 3600);
    soup_cookie_set_secure(no, TRUE);
    webkit_cookie_manager_add_cookie(cookies, no, NULL, NULL, NULL);
    soup_cookie_free(no);
}

static WebKitNetworkSession *new_session(void)
{
    const char *state = getenv("STATE_DIRECTORY"), *cache = getenv("CACHE_DIRECTORY");
    if (profile == &offline || profile == &saved) return webkit_network_session_new_ephemeral();
    if (!state || !cache || !strcmp(state, cache)) return NULL;
    g_autofree char *data_dir = profile_dir(state);
    g_autofree char *cache_dir = profile_dir(cache);
    if (!data_dir || !cache_dir) return NULL;
    WebKitNetworkSession *session = webkit_network_session_new(data_dir, cache_dir);
    if (!session) return NULL;
    g_autofree char *cookies = web_cookie_path(data_dir);
    WebKitCookieManager *manager = webkit_network_session_get_cookie_manager(session);
    bool first = !g_file_test(cookies, G_FILE_TEST_EXISTS);
    webkit_cookie_manager_set_persistent_storage(manager, cookies, WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
    if (first) decline_youtube(manager);
    return session;
}

static bool service_environment(void)
{
    uid_t uid, euid, suid;
    gid_t gid, egid, sgid;
    struct __user_cap_header_struct header = { .version = _LINUX_CAPABILITY_VERSION_3 };
    struct __user_cap_data_struct caps[_LINUX_CAPABILITY_U32S_3];
    struct rlimit no_core = { 0, 0 };
    if (getresuid(&uid, &euid, &suid) || !uid || uid != euid || uid != suid ||
        getresgid(&gid, &egid, &sgid) || !gid || gid != egid || gid != sgid ||
        syscall(SYS_capget, &header, caps) || setrlimit(RLIMIT_CORE, &no_core) ||
        prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) ||
        getenv("WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS") ||
        getenv("WEBKIT_INSPECTOR_SERVER") || getenv("WEBKIT_INSPECTOR_HTTP_SERVER")) return false;
    for (size_t i = 0; i < G_N_ELEMENTS(caps); i++)
        if (caps[i].effective || caps[i].permitted || caps[i].inheritable) return false;
    umask(0077);
    // No URLs, console messages, credentials or rendered content in logs.
    int null = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (null < 0 || dup2(null, STDOUT_FILENO) < 0 || dup2(null, STDERR_FILENO) < 0)
        return false;
    if (null > STDERR_FILENO) close(null);
    return true;
}

// Off: the first two start one more web process each beside the page's, and a tool has
// one page and no windows. Service workers keep copies for offline use and wake for
// notifications, which the host refuses. The opener policy parts a page from the
// window that opened it.
// A site may not have pages fetched that nobody has asked for, as that costs data and
// memory, nor have clicks on its ads reported.
// On: our engine has WebAssembly's SIMD for this processor, but leaves it off until
// somebody has timed it on a phone. Pages ask for it and take their faster build.
// A page that waits behind another screen gets its timers once a second and its
// animations stand still. Otherwise both would go on at full speed.
static void choose_features(WebKitSettings *settings)
{
    static const char *const off[] = { "ServiceWorkers", "CrossOriginOpenerPolicy", "SpeculationRulesPrefetch", "PrivateClickMeasurement", NULL };
    static const char *const on[] = { "WasmSIMD", "HiddenPageDOMTimerThrottling", "HiddenPageCSSAnimationSuspension", NULL };
    WebKitFeatureList *all = webkit_settings_get_all_features();
    for (gsize i = 0; i < webkit_feature_list_get_length(all); i++) {
        WebKitFeature *feature = webkit_feature_list_get(all, i);
        const char *name = webkit_feature_get_identifier(feature);
        if (g_strv_contains(off, name) || g_strv_contains(on, name))
            webkit_settings_set_feature_enabled(settings, feature, g_strv_contains(on, name));
    }
    webkit_feature_list_unref(all);
}

int main(int argc, char **argv)
{
    (void)argv;
    if (argc != 1 || !service_environment()) return 2;
    profile = handshake(STDIN_FILENO);
    if (!profile || (profile != &offline && !allowed(profile->url))) return 2;
    // Only test images have the saved page. One without a network shows it for
    // Wikipedia. It never gets a live origin, stored data or the network.
    if (g_getenv("OPENFLIP_OFFLINE_TRIAL") && !strcmp(profile->id, "wikipedia")) profile = &saved;
    gsize bytes;
    const char *page = g_getenv("OPENFLIP_SAVED_PAGE");     // from native/probe/web-speed.c
    if (!page) page = "/usr/share/openflip/wikipedia.html";
    if (profile == &saved && (!g_file_get_contents(page, &portal, &bytes, NULL) ||
                              !bytes || bytes > 1048576 || !g_utf8_validate(portal, bytes, NULL))) return 1;

    uint64_t interval = 0;
    int guarded = sd_watchdog_enabled(1, &interval);
    if (guarded < 0 || (guarded && sd_notify(0, "WATCHDOG=1") <= 0)) return 1;

    // WPE 2.0 enables the WebKit process sandbox on construction.
    const char *node = g_getenv("OPENFLIP_WEB_RENDER_NODE");
    g_autoptr(WPEDisplay) display = web_display(node);
    dma = node && display;
    gpu_failed = node && !display;
    if (gpu_failed) display = web_display(NULL);
    g_autoptr(WebKitNetworkSession) session = new_session();
    if (!display || !session) return 1;
    webkit_network_session_set_tls_errors_policy(session, WEBKIT_TLS_ERRORS_POLICY_FAIL);
    webkit_network_session_set_persistent_credential_storage_enabled(session, FALSE);
    fetch_clean();                              // What an earlier one left
    g_signal_connect(session, "download-started", G_CALLBACK(fetch_started), NULL);

    g_autoptr(WebKitSettings) settings = webkit_settings_new();
#ifdef OPENFLIP_PLAYBACK
    bool media = profile == &browser || profile->media;
    webkit_settings_set_enable_media(settings, media);
    webkit_settings_set_enable_mediasource(settings, media);
    webkit_settings_set_media_playback_requires_user_gesture(settings, TRUE);
    webkit_settings_set_media_playback_allows_inline(settings, TRUE);
#endif
    webkit_settings_set_enable_tabs_to_links(settings, TRUE);
    webkit_settings_set_javascript_can_open_windows_automatically(settings, FALSE);
    webkit_settings_set_javascript_can_access_clipboard(settings, FALSE);
    webkit_settings_set_enable_write_console_messages_to_stdout(settings, FALSE);
    // One picture for each press instead of five on the way there.
    webkit_settings_set_enable_smooth_scrolling(settings, FALSE);
    if (!web_acceleration(settings, dma)) return 1;
    // No tool needs 3D drawings. Uber has its map in one, two fingers high, and that
    // took as much memory as all the rest of the page.
    webkit_settings_set_enable_webgl(settings, profile == &browser);
    // Visited pages are fetched again instead of being kept in memory.
    webkit_settings_set_enable_page_cache(settings, FALSE);
    choose_features(settings);
    g_autoptr(WebKitWebContext) context = new_context();
    if (profile == &browser || profile->media) film_start(context);
    keep_works(context);
    g_autofree char *data_dir = profile_dir(getenv("STATE_DIRECTORY"));
    blocker_open(context, data_dir);
    g_autoptr(WebKitWebView) view = g_object_new(WEBKIT_TYPE_WEB_VIEW, "display", display,
        "web-context", context, "network-session", session, "settings", settings, NULL);
    web = view;
    listen_to(view);
    add_focus(view);
    add_youtube_script(view);
    clean_youtube();
    if (film) film_follow(view);
    if (online()) fit_sites(view);
    add_diary(view);
    WPEView *surface = webkit_web_view_get_wpe_view(view);
    if (!surface || wpe_view_get_display(surface) != display ||
        !wpe_toplevel_resize(wpe_view_get_toplevel(surface), WEB_WIDTH, height) ||
        wpe_view_get_width(surface) != WEB_WIDTH || wpe_view_get_height(surface) != height)
        return 1;
    WPEViewClass *view_class = WPE_VIEW_GET_CLASS(surface);
    present = view_class->render_buffer;
    view_class->render_buffer = present_paced;

    loop = g_main_loop_new(NULL, FALSE);
    guint guard = guarded ? g_timeout_add((guint)CLAMP(interval / 3000, 1, G_MAXUINT), heartbeat, NULL) : 0;
    follow_view(view);
    field = field_of(webkit_web_view_get_input_method_context(view));
    input_watch = g_unix_fd_add(STDIN_FILENO, G_IO_IN | DISCONNECTED, input, view);
    if (profile == &offline) webkit_web_view_load_html(view, form, NULL);
    else tell(g_strdup("r")); // The shell sends the address when there is one.
    // Most tools open with a screen of ours, where people type or choose first. The page's
    // process needs a second of work before it can do anything, so it does that now. It
    // takes the first address, whatever that is, and WebKit only starts it when asked.
    if (online()) webkit_web_view_evaluate_javascript(view, "0", -1, NULL, NULL, NULL, NULL, NULL);
    if (!stopped) g_main_loop_run(loop);

    close_window();
    g_clear_handle_id(&guard, g_source_remove);
    g_clear_handle_id(&budget_timer, g_source_remove);
    g_clear_handle_id(&field_timer, g_source_remove);
    g_clear_handle_id(&input_watch, g_source_remove);
    g_clear_handle_id(&output_watch, g_source_remove);
    g_clear_handle_id(&slow_timer, g_source_remove);
    g_clear_handle_id(&hung_timer, g_source_remove);
    g_clear_handle_id(&look_timer, g_source_remove);
    g_clear_handle_id(&pace_timer, g_source_remove);
    g_clear_handle_id(&film_timer, g_source_remove);
    g_clear_handle_id(&film_watch, g_source_remove);
    g_clear_object(&held);
    answer(-1);
    fetch_end(false);
    g_signal_handlers_disconnect_by_data(surface, view);
    g_signal_handlers_disconnect_by_data(view, &profile);
    webkit_web_view_set_input_method_context(view, NULL);
    g_clear_object(&first);
    g_clear_object(&view);
    g_main_loop_unref(loop);
    if (failed) sd_journal_print(LOG_ERR, "The browser host gave up: %s", g_strerror(reason));
    return failed ? 1 : gpu_failed ? GPU_FAILED : 0;
}
#endif
