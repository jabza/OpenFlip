// One anonymous, headless document load. No links, account actions or input.
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const char whatsapp[] = "https://web.whatsapp.com/";
static const char wikipedia[] = "https://www.wikipedia.org/";
static const char *target;
enum outcome {
    PENDING, OFFLINE, USAGE, ENVIRONMENT, HEADLESS, NAVIGATION, TLS, HTTP,
    LOAD, PROCESS, TIMEOUT, AUTH, UNSUPPORTED, LOADED, PAINT
};

static enum outcome request(int argc, char **argv)
{
    target = NULL;
    if (argc == 1) return OFFLINE;
    if (argc != 2) return USAGE;
    if (!strcmp(argv[1], "--wikipedia")) target = wikipedia;
    else if (!strcmp(argv[1], "--whatsapp")) target = whatsapp;
    else return USAGE;
    return PENDING;
}

static int allowed(const char *uri, const char *method)
{
    // Include the trailing slash so credentials, ports and suffix hosts fail.
    return target && uri && method && !strcmp(method, "GET") &&
           !strncmp(uri, target, strlen(target));
}

static enum outcome response(unsigned status, const char *mime, int supported)
{
    if (status == 426) return UNSUPPORTED;
    if (status != 200) return HTTP;
    if (!supported || !mime || strcmp(mime, "text/html")) return LOAD;
    return PENDING;
}

static const char *const notices[] = {
    "unsupported browser", "browser is not supported", "browser is no longer supported",
    "WhatsApp works with", "WhatsApp Web works with", "please update your browser"
};

static enum outcome notice(unsigned queried, unsigned matches)
{
    if (matches) return UNSUPPORTED;
    return queried == sizeof(notices) / sizeof(notices[0]) ? LOADED : PENDING;
}

static int report(int fd, enum outcome result)
{
    static const char *const labels[] = {
        "error-incomplete", "offline", "error-arguments", "error-environment",
        "error-headless", "error-navigation", "error-tls", "error-http",
        "error-load", "error-process", "error-timeout", "error-auth",
        "unsupported", "loaded", "error-paint"
    };
    if (dprintf(fd, "OPENFLIP_SITE %s\n", labels[result]) < 0) return 1;
    if (result == OFFLINE || result == LOADED) return 0;
    if (result == USAGE) return 2;
    return result == UNSUPPORTED ? 3 : 1;
}

#ifndef SITE_PROBE_TEST
#include "render.h"

static GMainLoop *loop;
static enum outcome result;
static gboolean main_html;
static guint settle, query;
static bool dma, painted;

static void finish(enum outcome reason)
{
    if (result != PENDING) return;
    result = reason;
    g_main_loop_quit(loop);
}

static gboolean decide(WebKitWebView *view, WebKitPolicyDecision *decision,
                       WebKitPolicyDecisionType type, gpointer data)
{
    (void)view; (void)data;
    enum outcome reason = NAVIGATION;
    if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION) {
        WebKitNavigationAction *action = webkit_navigation_policy_decision_get_navigation_action(
            WEBKIT_NAVIGATION_POLICY_DECISION(decision));
        WebKitURIRequest *r = webkit_navigation_action_get_request(action);
        if (allowed(webkit_uri_request_get_uri(r), webkit_uri_request_get_http_method(r)))
            reason = PENDING;
    } else if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE) {
        WebKitResponsePolicyDecision *policy = WEBKIT_RESPONSE_POLICY_DECISION(decision);
        WebKitURIResponse *r = webkit_response_policy_decision_get_response(policy);
        if (webkit_response_policy_decision_is_main_frame_main_resource(policy) &&
            allowed(webkit_uri_response_get_uri(r), "GET")) {
            reason = response(webkit_uri_response_get_status_code(r),
                              webkit_uri_response_get_mime_type(r),
                              webkit_response_policy_decision_is_mime_type_supported(policy));
            main_html = reason == PENDING;
        }
    }
    if (reason == PENDING && result == PENDING)
        webkit_policy_decision_use(decision);
    else {
        finish(reason);
        webkit_policy_decision_ignore(decision);
    }
    return TRUE;
}

// Inspect a single public landing page. Discard pixels after checking that
// WebKit painted something other than a blank background at handset size.
static void rendered(WPEView *surface, WPEBuffer *buffer, gpointer data)
{
    (void)surface; (void)data;
    if (!main_html || painted || result != PENDING ||
        wpe_buffer_get_width(buffer) != WEB_WIDTH || wpe_buffer_get_height(buffer) != WEB_HEIGHT)
        return;
    g_autofree uint16_t *pixels = g_new(uint16_t, WEB_PIXELS);
    if (!web_read_frame(buffer, dma, pixels, NULL, WEB_PIXELS, WEB_HEIGHT)) {
        finish(PAINT);
        return;
    }
    for (int i = 1; i < WEB_PIXELS; ++i)
        if (pixels[i] != pixels[0]) { painted = true; break; }
}

// Count only. No DOM access, JavaScript injection, screenshots or saved text.
// English notices are a heuristic. A clean load says nothing about sign-in.
static void counted(WebKitFindController *find, guint matches, gpointer data)
{
    (void)data;
    if (result != PENDING) return;
    if (target == wikipedia) {
        finish(!matches ? LOAD : painted ? LOADED : PAINT);
        return;
    }
    enum outcome outcome = notice(query, matches);
    if (outcome != PENDING) finish(outcome);
    else webkit_find_controller_count_matches(find, notices[query++],
                                              WEBKIT_FIND_OPTIONS_CASE_INSENSITIVE, 1);
}

static gboolean inspect(gpointer view)
{
    settle = 0;
    WebKitFindController *find = webkit_web_view_get_find_controller(view);
    if (target == wikipedia)
        webkit_find_controller_count_matches(find, "Wikipedia", WEBKIT_FIND_OPTIONS_CASE_INSENSITIVE, 1);
    else
        counted(find, 0, NULL);
    return G_SOURCE_REMOVE;
}

static void loaded(WebKitWebView *view, WebKitLoadEvent event, gpointer data)
{
    (void)data;
    if (result != PENDING) return;
    if (event == WEBKIT_LOAD_STARTED) {
        if (settle || query) finish(NAVIGATION);
        main_html = FALSE;
        painted = false;
    }
    if (event != WEBKIT_LOAD_FINISHED) return;
    GTlsCertificateFlags errors = 0;
    if (!main_html || !allowed(webkit_web_view_get_uri(view), "GET")) finish(LOAD);
    else if (!webkit_web_view_get_tls_info(view, NULL, &errors) || errors) finish(TLS);
    else settle = g_timeout_add(2500, inspect, view);
}

static gboolean failed(WebKitWebView *v, WebKitLoadEvent e, const char *u, GError *err, gpointer d)
{
    (void)v; (void)e; (void)u; (void)err; (void)d;
    finish(LOAD);
    return TRUE;
}

static gboolean tls_failed(WebKitWebView *v, const char *u, GTlsCertificate *cert,
                           GTlsCertificateFlags errors, gpointer d)
{
    (void)v; (void)u; (void)cert; (void)errors; (void)d;
    finish(TLS);
    return TRUE;
}

static void terminated(WebKitWebView *v, WebKitWebProcessTerminationReason reason, gpointer d)
{
    (void)v; (void)reason; (void)d;
    finish(PROCESS);
}

static gboolean deny(WebKitWebView *v, WebKitPermissionRequest *permission, gpointer d)
{
    (void)v; (void)d;
    webkit_permission_request_deny(permission);
    return TRUE;
}

static gboolean authenticate(WebKitWebView *v, WebKitAuthenticationRequest *auth, gpointer d)
{
    (void)v; (void)d;
    finish(AUTH);
    webkit_authentication_request_cancel(auth);
    return TRUE;
}

static void download(WebKitNetworkSession *session, WebKitDownload *item, gpointer data)
{
    (void)session; (void)data;
    finish(NAVIGATION);
    webkit_download_cancel(item);
}

static gboolean timeout(gpointer data)
{
    (void)data;
    finish(TIMEOUT);
    return G_SOURCE_REMOVE;
}

static enum outcome probe(void)
{
    // The pinned 2022 GLib API enables its sandbox at context construction.
    // Exclude the container and environment exceptions in WTF/glib/Sandbox.cpp.
    if (!getuid() || !geteuid() || getuid() != geteuid() ||
        g_getenv("WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS") ||
        g_getenv("WEBKIT_INSPECTOR_SERVER") || g_getenv("WEBKIT_INSPECTOR_HTTP_SERVER") ||
        g_getenv("WEBKIT_EXEC_PATH") || g_getenv("WEBKIT_INJECTED_BUNDLE_PATH") ||
        g_getenv("SSLKEYLOGFILE") ||
        g_getenv("SNAP") || !access("/.flatpak-info", F_OK) || !access("/run/.containerenv", F_OK) ||
        access("/usr/bin/bwrap", X_OK) || access("/usr/bin/xdg-dbus-proxy", X_OK))
        return ENVIRONMENT;

    const char *node = target == wikipedia ? g_getenv("OPENFLIP_WEB_RENDER_NODE") : NULL;
    dma = node != NULL;
    g_autoptr(WPEDisplay) display = web_display(node);
    if (!display) return HEADLESS;
    g_autoptr(WebKitNetworkSession) session = webkit_network_session_new_ephemeral();
    webkit_network_session_set_tls_errors_policy(session, WEBKIT_TLS_ERRORS_POLICY_FAIL);
    webkit_network_session_set_persistent_credential_storage_enabled(session, FALSE);
    webkit_network_session_set_proxy_settings(session, WEBKIT_NETWORK_PROXY_MODE_NO_PROXY, NULL);
    if (!webkit_network_session_is_ephemeral(session) ||
        webkit_network_session_get_persistent_credential_storage_enabled(session) ||
        webkit_network_session_get_tls_errors_policy(session) != WEBKIT_TLS_ERRORS_POLICY_FAIL)
        return ENVIRONMENT;
    g_autoptr(WebKitSettings) settings = webkit_settings_new();
    webkit_settings_set_enable_write_console_messages_to_stdout(settings, FALSE);
    webkit_settings_set_javascript_can_open_windows_automatically(settings, FALSE);
    webkit_settings_set_javascript_can_access_clipboard(settings, FALSE);
    if (!web_acceleration(settings, dma)) return ENVIRONMENT;
    // Keep WPE's standard user agent. The notices above are in English.
    const char *languages[] = { "en", NULL };
    webkit_web_context_set_preferred_languages(webkit_web_context_get_default(), languages);
    g_autoptr(WebKitWebView) view = g_object_new(WEBKIT_TYPE_WEB_VIEW, "display", display,
        "network-session", session, "settings", settings, NULL);
    if (!view || webkit_web_view_get_network_session(view) != session) return ENVIRONMENT;
    WPEView *surface = webkit_web_view_get_wpe_view(view);
    if (!surface || wpe_view_get_display(surface) != display ||
        !wpe_toplevel_resize(wpe_view_get_toplevel(surface), 240, 320) ||
        wpe_view_get_width(surface) != 240 || wpe_view_get_height(surface) != 320)
        return HEADLESS;

    loop = g_main_loop_new(NULL, FALSE);
    if (target == wikipedia)
        g_signal_connect(surface, "buffer-rendered", G_CALLBACK(rendered), NULL);
    g_signal_connect(view, "decide-policy", G_CALLBACK(decide), NULL);
    g_signal_connect(view, "load-failed", G_CALLBACK(failed), NULL);
    g_signal_connect(view, "load-failed-with-tls-errors", G_CALLBACK(tls_failed), NULL);
    g_signal_connect(view, "web-process-terminated", G_CALLBACK(terminated), NULL);
    g_signal_connect(view, "permission-request", G_CALLBACK(deny), NULL);
    g_signal_connect(view, "authenticate", G_CALLBACK(authenticate), NULL);
    g_signal_connect(view, "load-changed", G_CALLBACK(loaded), NULL);
    g_signal_connect(session, "download-started", G_CALLBACK(download), NULL);
    g_signal_connect(webkit_web_view_get_find_controller(view), "counted-matches",
                     G_CALLBACK(counted), NULL);
    g_autoptr(GSource) timer = g_timeout_source_new_seconds(60);
    g_source_set_callback(timer, timeout, NULL, NULL);
    g_source_attach(timer, NULL);
    webkit_web_view_load_uri(view, target);
    if (result == PENDING) g_main_loop_run(loop);
    g_source_destroy(timer);
    if (settle) g_source_remove(settle);
    g_clear_object(&view);
    g_main_loop_unref(loop);
    return result;
}

int main(int argc, char **argv)
{
    enum outcome mode = request(argc, argv);
    if (mode != PENDING) return report(STDOUT_FILENO, mode);
    // No library, console or subprocess diagnostics in the public status stream.
    int fd = fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3);
    int sink = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (fd < 0 || sink < 0 || dup2(sink, STDOUT_FILENO) < 0 ||
        dup2(sink, STDERR_FILENO) < 0) return 1;
    int code = report(fd, probe());
    close(fd);
    return code;
}
#endif
