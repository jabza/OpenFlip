// Offline WPE 2.0 integration probe. No URL, filesystem or input-event API.
#include <unistd.h>
#include <wpe/webkit.h>
#include <wpe/headless/wpe-headless.h>

// Embed the fixed form, so the web process needs no extra sandbox paths.
static const char form[] =
#include "host-form.h"
;

static GMainLoop *loop;
static const char *failure;
static gboolean passed;

static void fail(const char *reason)
{
    if (!failure) failure = reason;
    g_main_loop_quit(loop);
}

static gboolean timeout(gpointer unused)
{
    (void)unused;
    fail("timeout");
    return G_SOURCE_REMOVE;
}

static gboolean load_failed(WebKitWebView *view, WebKitLoadEvent event,
                            const char *uri, GError *error, gpointer data)
{
    (void)view; (void)event; (void)uri; (void)error; (void)data;
    fail("load");
    return TRUE;
}

static void terminated(WebKitWebView *view, WebKitWebProcessTerminationReason reason, gpointer data)
{
    (void)view; (void)reason; (void)data;
    fail("web-process");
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
        request = webkit_response_policy_decision_get_request(WEBKIT_RESPONSE_POLICY_DECISION(decision));
    }
    if (request && !g_strcmp0(webkit_uri_request_get_uri(request), "about:blank"))
        webkit_policy_decision_use(decision);
    else {
        webkit_policy_decision_ignore(decision);
        fail("navigation");
    }
    return TRUE;
}

static void result(GObject *view, GAsyncResult *async, gpointer data)
{
    (void)data;
    g_autoptr(GError) error = NULL;
    g_autoptr(JSCValue) value = webkit_web_view_evaluate_javascript_finish(
        WEBKIT_WEB_VIEW(view), async, &error);
    if (!value || !jsc_value_is_boolean(value) || !jsc_value_to_boolean(value)) {
        fail(error ? "javascript" : "form-or-wasm");
        return;
    }
    passed = TRUE;
    g_main_loop_quit(loop);
}

static void loaded(WebKitWebView *view, WebKitLoadEvent event, gpointer data)
{
    (void)data;
    if (event != WEBKIT_LOAD_FINISHED || failure) return;
    // Exercise real HTML submission in the main world. No synthetic pointer.
    static const char script[] =
        "(() => {"
        " const f = document.forms[0], field = f.querySelector('input');"
        " field.focus(); field.value = '19';"
        " f.requestSubmit();"
        " return location.href === 'about:blank' && document.activeElement === field"
        "   && f.querySelector('output').value === '42';"
        "})()";
    webkit_web_view_evaluate_javascript(view, script, -1, NULL, NULL, NULL, result, NULL);
}

int main(void)
{
    // The 2022 GLib API enables WebKit's process sandbox on construction.
    if (!geteuid() || g_getenv("WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS") ||
        g_getenv("WEBKIT_INSPECTOR_SERVER") || g_getenv("WEBKIT_INSPECTOR_HTTP_SERVER")) {
        g_printerr("OPENFLIP_WPE_HOST_FAIL environment\n");
        return 2;
    }
    g_autoptr(WPEDisplay) display = wpe_display_headless_new();
    g_autoptr(WebKitNetworkSession) session = webkit_network_session_new_ephemeral();
    g_autoptr(WebKitWebView) view = g_object_new(WEBKIT_TYPE_WEB_VIEW,
        "display", display, "network-session", session, NULL);
    WPEView *surface = webkit_web_view_get_wpe_view(view);
    if (!surface || wpe_view_get_display(surface) != display ||
        !wpe_toplevel_resize(wpe_view_get_toplevel(surface), 240, 320) ||
        wpe_view_get_width(surface) != 240 || wpe_view_get_height(surface) != 320) {
        g_printerr("OPENFLIP_WPE_HOST_FAIL headless\n");
        return 1;
    }
    loop = g_main_loop_new(NULL, FALSE);
    g_signal_connect(view, "decide-policy", G_CALLBACK(decide), NULL);
    g_signal_connect(view, "load-failed", G_CALLBACK(load_failed), NULL);
    g_signal_connect(view, "web-process-terminated", G_CALLBACK(terminated), NULL);
    g_signal_connect(view, "load-changed", G_CALLBACK(loaded), NULL);
    g_autoptr(GSource) timer = g_timeout_source_new_seconds(45);
    g_source_set_callback(timer, timeout, NULL, NULL);
    g_source_attach(timer, NULL);
    webkit_web_view_load_html(view, form, NULL);
    if (!failure && !passed) g_main_loop_run(loop);
    g_source_destroy(timer);
    g_clear_object(&view);
    g_main_loop_unref(loop);
    if (failure || !passed) {
        g_printerr("OPENFLIP_WPE_HOST_FAIL %s\n", failure ? failure : "incomplete");
        return 1;
    }
    g_print("OPENFLIP_WPE_HOST_OK\n");
    return 0;
}
