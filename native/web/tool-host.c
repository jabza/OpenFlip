// One foreground Web Tool per socket activation. The socket unit restricts
// admission. The caller supplies a manifest ID and key events, never a URL.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <limits.h>
#include <linux/capability.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "browser.h"
#include "tool.h"
#include "web-tools.h"

enum { ID_LIMIT = 32, FRAME_SIZE = WEB_PIXELS * sizeof(uint16_t) };
static const struct web_tool browser = { .id = "browser", .url = "about:blank" };
static const struct web_tool offline = { .id = "offline" };
static const struct web_tool *profile;
static bool snapshot;

static const struct web_tool *lookup(const uint8_t *packet, size_t length)
{
    if (!length || length > ID_LIMIT) return NULL;
    if (length == strlen(browser.id) && !memcmp(packet, browser.id, length))
        return &browser;
    if (length == strlen(offline.id) && !memcmp(packet, offline.id, length))
        return &offline;
    for (size_t i = 0; i < G_N_ELEMENTS(web_tools); i++)
        if (strlen(web_tools[i].id) == length && !memcmp(packet, web_tools[i].id, length))
            return &web_tools[i];
    return NULL;
}

// These are canonical WebKit document URLs. Match the entire authority,
// including the slash boundary. Normal site subresources stay under WebKit's
// same-origin, TLS and content-security policies.
static bool allowed(const char *uri)
{
    if (!uri || !profile) return false;
    if (profile == &browser) return browser_address(uri, NULL);
    if (profile == &offline || snapshot) return !strcmp(uri, "about:blank");
    for (const char *const *origin = profile->origins; *origin; ++origin) {
        size_t n = strlen(*origin);
        if (!strncmp(uri, *origin, n) && uri[n] == '/') return true;
    }
    return false;
}

static bool permitted_key(uint8_t key)
{
    return (profile == &browser && (key == HS_RIGHT_SOFT || key == HS_LEFT_SOFT)) ||
           (key >= HS_HOLD_0 && key <= HS_HOLD_9) ||
           (key >= HS_UP && key <= HS_BACK) || (key >= HS_DIGIT_0 && key <= HS_HASH);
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
    // A complete frame must fit a *single* seqpacket. Kernel limits can
    // silently cap the buffer, so check the effective size after setting it.
    int capacity = FRAME_SIZE;
    len = sizeof(capacity);
    if (setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &capacity, sizeof(capacity)) ||
        getsockopt(fd, SOL_SOCKET, SO_SNDBUF, &capacity, &len) || capacity < FRAME_SIZE + 32 ||
        fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) return NULL;

    struct pollfd p = { .fd = fd, .events = POLLIN };
    if (poll(&p, 1, 5000) != 1 || !(p.revents & POLLIN) ||
        (p.revents & (POLLERR | POLLHUP | POLLNVAL))) return NULL;
    uint8_t id[ID_LIMIT];
    ssize_t n = receive(fd, id, sizeof(id));
    return n > 0 ? lookup(id, (size_t)n) : NULL;
}

#include "profile.h"

static char *profile_dir(const char *base)
{
    if (!profile || profile == &offline) return NULL;
    return web_profile_dir(base, profile->id);
}

static GMainLoop *loop;
static bool stopped, failed;
static uint16_t frame[WEB_PIXELS];
static guint output_watch;
#define DISCONNECTED (G_IO_HUP | G_IO_ERR | G_IO_NVAL)

static void stop(bool error)
{
    failed |= error;
    stopped = true;
    g_main_loop_quit(loop);
}

static gboolean send_frame(gint fd, GIOCondition condition, gpointer unused)
{
    (void)unused;
    if (!(condition & DISCONNECTED)) {
        ssize_t n;
        do n = send(fd, frame, sizeof(frame), MSG_NOSIGNAL | MSG_DONTWAIT);
        while (n < 0 && errno == EINTR);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return G_SOURCE_CONTINUE;
        if (n != (ssize_t)sizeof(frame)) stop(n >= 0 || (errno != EPIPE && errno != ECONNRESET));
    } else stop((condition & G_IO_NVAL) != 0);
    output_watch = 0;
    return G_SOURCE_REMOVE;
}

// WebKit and G_IO_OUT run on the same GLib context. While the peer is
// blocked the next render overwrites our sole pending frame in place.
static void publish(int fd)
{
    if (!stopped && !output_watch && send_frame(fd, G_IO_OUT, NULL) == G_SOURCE_CONTINUE)
        output_watch = g_unix_fd_add(fd, G_IO_OUT | DISCONNECTED, send_frame, NULL);
}

#ifndef OPENFLIP_TOOL_HOST_TEST
#include "keypad.h"
#include <systemd/sd-daemon.h>
#include <systemd/sd-login.h>
#include <stdio.h>
#include "render.h"

static bool dma;

static const char form[] =
#include "host-form.h"
;

static const char start_page[] =
#include "browser-start.h"
;
static char address[BROWSER_COLS + 1] = "BROWSER";
static bool page_painted;
static struct web_keypad keypad;
static guint tap_timer, load_timer, input_watch;

// Only the GLib thread that owns the shell socket can signal liveness.
// A network wait or an idle screen should not require a fresh frame.
static gboolean heartbeat(gpointer unused)
{
    (void)unused;
    if (sd_notify(0, "WATCHDOG=1") <= 0) stop(true);
    return G_SOURCE_CONTINUE;
}

static uint32_t milliseconds(void) { return (uint32_t)(g_get_monotonic_time() / 1000); }

static void reset_mode(enum web_keypad_mode mode)
{
    g_clear_handle_id(&tap_timer, g_source_remove);
    web_keypad_reset(&keypad, mode);
}

// Observe editable focus through WPE, without injecting scripts or reading
// any field values. Return normal key events to WebKit for text dispatch.
typedef struct { WebKitInputMethodContext parent; } KeypadInput;
typedef struct { WebKitInputMethodContextClass parent; } KeypadInputClass;
G_DEFINE_TYPE(KeypadInput, keypad_input, WEBKIT_TYPE_INPUT_METHOD_CONTEXT)

static void focused(WebKitInputMethodContext *context)
{
    WebKitInputPurpose p = webkit_input_method_context_get_input_purpose(context);
    reset_mode(p == WEBKIT_INPUT_PURPOSE_NUMBER || p == WEBKIT_INPUT_PURPOSE_DIGITS ||
               p == WEBKIT_INPUT_PURPOSE_PHONE ? WEB_KEYPAD_NUMBER : WEB_KEYPAD_TEXT);
}

static void unfocused(WebKitInputMethodContext *context)
{
    (void)context;
    reset_mode(WEB_KEYPAD_BROWSE);
    keypad.anchored = true;
}

static void reset_edit(WebKitInputMethodContext *context)
{
    (void)context;
    reset_mode(keypad.mode);
}

static void purpose_changed(WebKitInputMethodContext *context, GParamSpec *pspec, gpointer data)
{
    (void)pspec; (void)data;
    if (keypad.mode != WEB_KEYPAD_BROWSE) focused(context);
}

static void keypad_input_class_init(KeypadInputClass *klass)
{
    klass->parent.notify_focus_in = focused;
    klass->parent.notify_focus_out = unfocused;
    klass->parent.reset = reset_edit;
}

static void keypad_input_init(KeypadInput *input)
{
    g_signal_connect(input, "notify::input-purpose", G_CALLBACK(purpose_changed), NULL);
}

static gboolean commit_tap(gpointer data)
{
    tap_timer = 0;
    web_keypad_tick(&keypad, WPE_VIEW(data), milliseconds());
    return G_SOURCE_REMOVE;
}

// One hidden view may survive a short trip through native Tools. Check
// the aggregate service charge, including WebKit's child processes.
static guint warm_timer;
static gint64 warm_until;
static bool warm_budget(void)
{
    g_autofree char *group = NULL;
    if (sd_pid_get_cgroup(0, &group) < 0) return false;
    g_autofree char *path = g_build_filename("/sys/fs/cgroup", group, "memory.current", NULL);
    g_autofree char *charge = NULL;
    if (!g_file_get_contents(path, &charge, NULL, NULL)) return false;
    guint64 bytes = g_ascii_strtoull(charge, NULL, 10);
    if (!bytes || bytes >= 160 * 1024 * 1024) return false;
    FILE *info = fopen("/proc/meminfo", "re");
    if (!info) return false;
    char row[128];
    unsigned available_kib = 0;
    while (fgets(row, sizeof row, info))
        if (sscanf(row, "MemAvailable: %u kB", &available_kib) == 1) break;
    fclose(info);
    return available_kib >= 128 * 1024;
}

static gboolean check_warm(gpointer unused)
{
    (void)unused;
    if (g_get_monotonic_time() < warm_until && warm_budget()) return G_SOURCE_CONTINUE;
    warm_timer = 0;
    stop(false);
    return G_SOURCE_REMOVE;
}

static gboolean input(gint fd, GIOCondition condition, gpointer data)
{
    if (condition & DISCONNECTED) {
        input_watch = 0;
        stop((condition & G_IO_NVAL) != 0);
        return G_SOURCE_REMOVE;
    }
    uint8_t key;
    ssize_t n = receive(fd, &key, sizeof(key));
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return G_SOURCE_CONTINUE;
    bool control = n == 1 && profile != &offline && (key == WEB_SHOW || key == WEB_HIDE);
    if (n != 1 || (control ? (key == WEB_SHOW) != (warm_timer != 0) :
                           warm_timer || !permitted_key(key))) {
        input_watch = 0;
        stop(n != 0);
        return G_SOURCE_REMOVE;
    }
    WebKitWebView *view = WEBKIT_WEB_VIEW(data);
    WPEView *surface = webkit_web_view_get_wpe_view(view);
    if (control) {
        if (key == WEB_HIDE) {
#ifdef OPENFLIP_PLAYBACK
            webkit_web_view_set_is_muted(view, TRUE);
#endif
            if (!warm_budget()) {
                stop(false);
                return G_SOURCE_CONTINUE;
            }
            g_clear_handle_id(&tap_timer, g_source_remove);
            if (keypad.pending)
                web_keypad_tick(&keypad, surface, milliseconds() + WEB_KEYPAD_TAP_MS);
            g_clear_handle_id(&output_watch, g_source_remove);
            warm_until = g_get_monotonic_time() + WEB_WARM_MS * G_TIME_SPAN_MILLISECOND;
            warm_timer = g_timeout_add(1000, check_warm, NULL);
            wpe_view_set_visible(surface, FALSE);
        } else {
            g_clear_handle_id(&warm_timer, g_source_remove);
            wpe_view_set_visible(surface, TRUE);
#ifdef OPENFLIP_PLAYBACK
            webkit_web_view_set_is_muted(view, FALSE);
#endif
            // A static page may not generate a new buffer on remapping.
            publish(fd);
        }
        return G_SOURCE_CONTINUE;
    }
    if (key == HS_RIGHT_SOFT && profile == &browser) {
        reset_mode(WEB_KEYPAD_BROWSE);
        webkit_web_view_load_html(view, start_page, NULL);
        return G_SOURCE_CONTINUE;
    }
    uint32_t now = milliseconds();
    if (key == HS_LEFT_SOFT || (!web_keypad_press(&keypad, surface, key, now) && key == HS_BACK)) {
        reset_mode(WEB_KEYPAD_BROWSE);
        if (!webkit_web_view_can_go_back(view)) stop(false);
        else webkit_web_view_go_back(view);
    }
    g_clear_handle_id(&tap_timer, g_source_remove);
    if (keypad.pending) {
        uint32_t elapsed = now - keypad.since_ms;
        tap_timer = g_timeout_add(elapsed < WEB_KEYPAD_TAP_MS ? WEB_KEYPAD_TAP_MS - elapsed : 1,
                                  commit_tap, surface);
    }
    return G_SOURCE_CONTINUE;
}

static void progress(WebKitWebView *view, GParamSpec *property, gpointer data)
{
    (void)property; (void)data;
    if (!page_painted || profile != &browser) return;
    if (browser_progress(frame, webkit_web_view_is_loading(view),
                         webkit_web_view_get_estimated_load_progress(view)) && !warm_timer)
        publish(STDIN_FILENO);
}

static void rendered(WPEView *surface, WPEBuffer *buffer, gpointer data)
{
    (void)surface;
    int w = wpe_buffer_get_width(buffer), h = wpe_buffer_get_height(buffer);
    int bar = profile == &browser ? BROWSER_BAR : 0;
    if (w != WEB_WIDTH || h != WEB_HEIGHT - bar) return;
    size_t skip = bar * WEB_WIDTH;
    if (!web_read_frame(buffer, dma, frame + skip, WEB_PIXELS - skip, h)) {
        stop(true);
        return;
    }
    if (bar) {
        WebKitWebView *view = WEBKIT_WEB_VIEW(data);
        browser_bar(frame, address);
        browser_progress(frame, webkit_web_view_is_loading(view),
                         webkit_web_view_get_estimated_load_progress(view));
        page_painted = true;
    }
    if (!warm_timer) publish(STDIN_FILENO);
}

static gboolean decide(WebKitWebView *view, WebKitPolicyDecision *decision,
                       WebKitPolicyDecisionType type, gpointer data)
{
    (void)view; (void)data;
    WebKitURIRequest *request = NULL;
    if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION) {
        WebKitNavigationAction *action = webkit_navigation_policy_decision_get_navigation_action(
            WEBKIT_NAVIGATION_POLICY_DECISION(decision));
        request = webkit_navigation_action_get_request(action);
    } else if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE) {
        WebKitResponsePolicyDecision *response = WEBKIT_RESPONSE_POLICY_DECISION(decision);
        if (webkit_response_policy_decision_is_mime_type_supported(response))
            request = webkit_response_policy_decision_get_request(response);
    }
    if (request && allowed(webkit_uri_request_get_uri(request)))
        webkit_policy_decision_use(decision);
    else
        webkit_policy_decision_ignore(decision);
    return TRUE;
}

static gboolean timeout(gpointer unused)
{
    (void)unused;
    load_timer = 0;
    stop(true);
    return G_SOURCE_REMOVE;
}

static void loaded(WebKitWebView *view, WebKitLoadEvent event, gpointer data)
{
    (void)data;
    if (event == WEBKIT_LOAD_STARTED) {
        reset_mode(WEB_KEYPAD_BROWSE);
        g_clear_handle_id(&load_timer, g_source_remove);
        load_timer = g_timeout_add_seconds(60, timeout, NULL);
    } else if (event == WEBKIT_LOAD_COMMITTED) {
        const char *uri = webkit_web_view_get_uri(view);
        if (profile == &browser ? !browser_address(uri, address) : !allowed(uri))
            stop(true); // Verify redirects before showing the committed host.
    } else if (event == WEBKIT_LOAD_FINISHED)
        g_clear_handle_id(&load_timer, g_source_remove);
}

static gboolean load_failed(WebKitWebView *view, WebKitLoadEvent event, const char *uri,
                            GError *error, gpointer data)
{
    (void)view; (void)event; (void)uri; (void)data;
    if (!g_error_matches(error, WEBKIT_NETWORK_ERROR, WEBKIT_NETWORK_ERROR_CANCELLED) &&
        !g_error_matches(error, WEBKIT_POLICY_ERROR, WEBKIT_POLICY_ERROR_FRAME_LOAD_INTERRUPTED_BY_POLICY_CHANGE))
        stop(true);
    return TRUE;
}

static void terminated(WebKitWebView *view, WebKitWebProcessTerminationReason reason, gpointer data)
{
    (void)view; (void)reason; (void)data;
    stop(true);
}

static void closed(WebKitWebView *view, gpointer data)
{
    (void)view; (void)data;
    stop(false);
}

static WebKitWebView *deny_window(WebKitWebView *view, WebKitNavigationAction *action, gpointer data)
{
    (void)view; (void)action; (void)data;
    return NULL;
}

static gboolean deny_permission(WebKitWebView *view, WebKitPermissionRequest *request, gpointer data)
{
    (void)view; (void)data;
    webkit_permission_request_deny(request);
    return TRUE;
}

static gboolean deny_query(WebKitWebView *view, WebKitPermissionStateQuery *query, gpointer data)
{
    (void)view; (void)data;
    webkit_permission_state_query_finish(query, WEBKIT_PERMISSION_STATE_DENIED);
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

static void deny_download(WebKitNetworkSession *session, WebKitDownload *download, gpointer data)
{
    (void)session; (void)data;
    webkit_download_cancel(download);
}

// Handled synchronously. The default (unanswered) dialogs are dismissed.
static gboolean deny_dialog(WebKitWebView *view, WebKitScriptDialog *dialog, gpointer data)
{
    (void)view; (void)dialog; (void)data;
    return TRUE;
}

static gboolean deny_notification(WebKitWebView *view, WebKitNotification *notification, gpointer data)
{
    (void)view; (void)notification; (void)data;
    return TRUE;
}

static WebKitNetworkSession *new_session(void)
{
    const char *state = getenv("STATE_DIRECTORY"), *cache = getenv("CACHE_DIRECTORY");
    if (profile == &offline || snapshot) return webkit_network_session_new_ephemeral();
    if (!state || !cache || !strcmp(state, cache)) return NULL;
    g_autofree char *data_dir = profile_dir(state);
    g_autofree char *cache_dir = profile_dir(cache);
    if (!data_dir || !cache_dir) return NULL;
    WebKitNetworkSession *session = webkit_network_session_new(data_dir, cache_dir);
    if (!session) return NULL;
    g_autofree char *cookies = web_cookie_path(data_dir);
    webkit_cookie_manager_set_persistent_storage(webkit_network_session_get_cookie_manager(session),
                                                cookies, WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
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

int main(int argc, char **argv)
{
    (void)argv;
    if (argc != 1 || !service_environment()) return 2;
    profile = handshake(STDIN_FILENO);
    if (!profile || (profile != &offline && !allowed(profile->url))) return 2;
    // Only the isolated RAM trial includes a read-only Wikipedia snapshot.
    // Never give the saved page a live origin, persistent state or network access.
    g_autofree char *portal = NULL;
    if (g_getenv("OPENFLIP_OFFLINE_TRIAL")) {
        snapshot = !strcmp(profile->id, "wikipedia");
        if (snapshot) {
            gsize bytes;
            if (!g_file_get_contents("/usr/share/openflip/wikipedia.html", &portal, &bytes, NULL)
                || !bytes || bytes > 1048576 || !g_utf8_validate(portal, bytes, NULL)) return 1;
        } else if (profile != &offline && profile != &browser) return 2;
    }

    uint64_t interval = 0;
    int guarded = sd_watchdog_enabled(1, &interval);
    if (guarded < 0 || (guarded && sd_notify(0, "WATCHDOG=1") <= 0)) return 1;

    // WPE 2.0 enables the WebKit process sandbox on construction.
    const char *node = g_getenv("OPENFLIP_WEB_RENDER_NODE");
    dma = node != NULL;
    g_autoptr(WPEDisplay) display = web_display(node);
    g_autoptr(WebKitNetworkSession) session = new_session();
    if (!display || !session) return 1;
    webkit_network_session_set_tls_errors_policy(session, WEBKIT_TLS_ERRORS_POLICY_FAIL);
    webkit_network_session_set_persistent_credential_storage_enabled(session, FALSE);
    g_signal_connect(session, "download-started", G_CALLBACK(deny_download), NULL);

    g_autoptr(WebKitSettings) settings = webkit_settings_new();
#ifdef OPENFLIP_PLAYBACK
    webkit_settings_set_enable_media(settings, profile == &browser);
    webkit_settings_set_enable_mediasource(settings, profile == &browser);
    webkit_settings_set_media_playback_requires_user_gesture(settings, TRUE);
    webkit_settings_set_media_playback_allows_inline(settings, TRUE);
#endif
    webkit_settings_set_enable_tabs_to_links(settings, TRUE);
    webkit_settings_set_enable_spatial_navigation(settings, TRUE);
    webkit_settings_set_javascript_can_open_windows_automatically(settings, FALSE);
    webkit_settings_set_javascript_can_access_clipboard(settings, FALSE);
    webkit_settings_set_enable_write_console_messages_to_stdout(settings, FALSE);
    if (!web_acceleration(settings, dma)) return 1;
    g_autoptr(WebKitWebView) view = g_object_new(WEBKIT_TYPE_WEB_VIEW,
        "display", display, "network-session", session, "settings", settings, NULL);
    WPEView *surface = webkit_web_view_get_wpe_view(view);
    int height = WEB_HEIGHT - (profile == &browser ? BROWSER_BAR : 0);
    if (!surface || wpe_view_get_display(surface) != display ||
        !wpe_toplevel_resize(wpe_view_get_toplevel(surface), WEB_WIDTH, height) ||
        wpe_view_get_width(surface) != WEB_WIDTH || wpe_view_get_height(surface) != height)
        return 1;
    g_autoptr(WebKitInputMethodContext) im = g_object_new(keypad_input_get_type(), NULL);
    webkit_web_view_set_input_method_context(view, im);

    loop = g_main_loop_new(NULL, FALSE);
    guint guard = guarded ? g_timeout_add((guint)CLAMP(interval / 3000, 1, G_MAXUINT), heartbeat, NULL) : 0;
    g_signal_connect(surface, "buffer-rendered", G_CALLBACK(rendered), view);
    g_signal_connect(view, "decide-policy", G_CALLBACK(decide), &profile);
    g_signal_connect(view, "load-changed", G_CALLBACK(loaded), &profile);
    if (profile == &browser) {
        g_signal_connect(view, "notify::estimated-load-progress", G_CALLBACK(progress), &profile);
        g_signal_connect(view, "notify::is-loading", G_CALLBACK(progress), &profile);
    }
    g_signal_connect(view, "load-failed", G_CALLBACK(load_failed), &profile);
    g_signal_connect(view, "web-process-terminated", G_CALLBACK(terminated), &profile);
    g_signal_connect(view, "close", G_CALLBACK(closed), &profile);
    g_signal_connect(view, "create", G_CALLBACK(deny_window), &profile);
    g_signal_connect(view, "permission-request", G_CALLBACK(deny_permission), &profile);
    g_signal_connect(view, "query-permission-state", G_CALLBACK(deny_query), &profile);
    g_signal_connect(view, "authenticate", G_CALLBACK(deny_auth), &profile);
    g_signal_connect(view, "run-file-chooser", G_CALLBACK(deny_file), &profile);
    g_signal_connect(view, "script-dialog", G_CALLBACK(deny_dialog), &profile);
    g_signal_connect(view, "show-notification", G_CALLBACK(deny_notification), &profile);
    input_watch = g_unix_fd_add(STDIN_FILENO, G_IO_IN | DISCONNECTED, input, view);
    load_timer = g_timeout_add_seconds(60, timeout, NULL);
    if (snapshot) webkit_web_view_load_html(view, portal, NULL);
    else if (profile == &offline) webkit_web_view_load_html(view, form, NULL);
    else if (profile == &browser) webkit_web_view_load_html(view, start_page, NULL);
    else webkit_web_view_load_uri(view, profile->url);
    if (!stopped) g_main_loop_run(loop);

    g_clear_handle_id(&guard, g_source_remove);
    g_clear_handle_id(&warm_timer, g_source_remove);
    g_clear_handle_id(&input_watch, g_source_remove);
    g_clear_handle_id(&output_watch, g_source_remove);
    g_clear_handle_id(&load_timer, g_source_remove);
    reset_mode(WEB_KEYPAD_BROWSE);
    g_signal_handlers_disconnect_by_data(surface, view);
    g_signal_handlers_disconnect_by_data(view, &profile);
    webkit_web_view_set_input_method_context(view, NULL);
    g_clear_object(&view);
    g_main_loop_unref(loop);
    return failed ? 1 : 0;
}
#endif
