// Offline WPE 2.0 integration probe. No URL, filesystem or input-event API.
#include <unistd.h>
#include "render.h"

// Embed the fixed form, so the web process needs no extra sandbox paths.
static const char form[] =
#include "host-form.h"
;

static GMainLoop *loop;
static const char *failure;
static gboolean passed;
static bool dma;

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

// A successful script alone is insufficient: both states must reach the
// same size and pixel format used by the native display owner.
static gboolean loaded_form, started, submitted, form_ok, saw_before, saw_after;
static gboolean resume_trial;
static guint resume_timer;
static char *resume_token;
static uint16_t frame[WEB_PIXELS];

static void finish_if_rendered(void)
{
    if (form_ok && saw_after && !failure) {
        passed = TRUE;
        g_main_loop_quit(loop);
    }
}

static void result(GObject *view, GAsyncResult *async, gpointer data)
{
    (void)data;
    g_autoptr(GError) error = NULL;
    g_autoptr(JSCValue) value = resume_trial
        ? webkit_web_view_call_async_javascript_function_finish(WEBKIT_WEB_VIEW(view), async, &error)
        : webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(view), async, &error);
    if (!value || !jsc_value_is_boolean(value) || !jsc_value_to_boolean(value)) {
        fail(error ? "javascript" : (resume_trial ? "resume-state-or-wasm" : "form-or-wasm"));
        return;
    }
    form_ok = TRUE;
    finish_if_rendered();
}

// The headless backend maps synchronously. Its document receives visibility
// events later over IPC, so let the page signal its return before submitting.
static gboolean resume_form(gpointer data)
{
    WebKitWebView *view = WEBKIT_WEB_VIEW(data);
    WPEView *surface = webkit_web_view_get_wpe_view(view);
    resume_timer = 0;
    if (wpe_view_get_mapped(surface) || wpe_view_get_visible(surface)) {
        fail("resume-early-map");
        return G_SOURCE_REMOVE;
    }
    wpe_view_set_visible(surface, TRUE);
    if (!wpe_view_get_mapped(surface)) {
        fail("resume-map");
        return G_SOURCE_REMOVE;
    }

    static const char script[] =
        "const s = window.openflipTrial;"
        "if (!s || s.token !== expected) return false;"
        "await s.returned;"
        "const f = document.forms[0], field = f.querySelector('input');"
        "if (document.hidden || s.events.join(',') !== 'hidden,visible'"
        "    || field !== s.field || field.value !== '19' || f.querySelector('output').value)"
        "    return false;"
        "field.focus(); f.requestSubmit();"
        "return location.href === 'about:blank' && document.activeElement === field"
        "    && f.querySelector('output').value === '42';";
    GVariantBuilder args;
    g_variant_builder_init(&args, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&args, "{sv}", "expected", g_variant_new_string(resume_token));
    submitted = TRUE;
    webkit_web_view_call_async_javascript_function(view, script, -1, g_variant_builder_end(&args),
                                                  NULL, NULL, NULL, result, NULL);
    return G_SOURCE_REMOVE;
}

static void prepared(GObject *object, GAsyncResult *async, gpointer data)
{
    (void)data;
    WebKitWebView *view = WEBKIT_WEB_VIEW(object);
    g_autoptr(GError) error = NULL;
    g_autoptr(JSCValue) value = webkit_web_view_evaluate_javascript_finish(view, async, &error);
    WPEView *surface = webkit_web_view_get_wpe_view(view);
    if (!value || !jsc_value_is_string(value) || !wpe_view_get_mapped(surface)) {
        fail("resume-prepare");
        return;
    }
    resume_token = jsc_value_to_string(value);
    wpe_view_set_visible(surface, FALSE);
    if (wpe_view_get_mapped(surface) || wpe_view_get_visible(surface)) {
        fail("resume-hide");
        return;
    }
    resume_timer = g_timeout_add(15000, resume_form, view);
}

static void submit_if_ready(WebKitWebView *view)
{
    if (!loaded_form || !saw_before || started || failure) return;
    started = TRUE;
    if (resume_trial) {
        static const char prepare[] =
            "(() => {"
            " if (document.hidden || window.openflipTrial) return false;"
            " const field = document.forms[0].querySelector('input');"
            " field.focus(); field.value = '19';"
            " const token = crypto.getRandomValues(new Uint32Array(4)).join('-');"
            " const events = [];"
            " const returned = new Promise(resolve => {"
            "   document.addEventListener('visibilitychange', () => {"
            "     events.push(document.visibilityState);"
            "     if (!document.hidden) resolve();"
            "   });"
            " });"
            " window.openflipTrial = { token, field, events, returned };"
            " return token;"
            "})()";
        webkit_web_view_evaluate_javascript(view, prepare, -1, NULL, NULL, NULL, prepared, NULL);
        return;
    }
    submitted = TRUE;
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

static void loaded(WebKitWebView *view, WebKitLoadEvent event, gpointer data)
{
    (void)data;
    if (event == WEBKIT_LOAD_FINISHED) {
        loaded_form = TRUE;
        submit_if_ready(view);
    }
}

static gboolean painted(uint16_t expected)
{
    // Sample a region inside the solid lower margin, clear of controls.
    for (int y = 280; y < 300; ++y)
        for (int x = 20; x < 220; x += 5)
            if (frame[y * WEB_WIDTH + x] != expected) return FALSE;
    return TRUE;
}

static void rendered(WPEView *surface, WPEBuffer *buffer, gpointer data)
{
    (void)surface;
    // A pending frame can predate our initial resize.
    int width = wpe_buffer_get_width(buffer), height = wpe_buffer_get_height(buffer);
    if (width != WEB_WIDTH || height != WEB_HEIGHT) return;
    if (!web_read_frame(buffer, dma, frame, NULL, WEB_PIXELS, WEB_HEIGHT)) {
        fail("buffer-layout");
        return;
    }
    if (!saw_before && painted(0x1082)) { // #101010
        saw_before = TRUE;
        submit_if_ready(WEBKIT_WEB_VIEW(data));
    } else if (submitted && painted(0x0408)) { // #008040
        saw_after = TRUE;
        finish_if_rendered();
    }
}

int main(void)
{
    // The 2022 GLib API enables WebKit's process sandbox on construction.
    if (!geteuid() || g_getenv("WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS") ||
        g_getenv("WEBKIT_INSPECTOR_SERVER") || g_getenv("WEBKIT_INSPECTOR_HTTP_SERVER")) {
        g_printerr("OPENFLIP_WPE_HOST_FAIL environment\n");
        return 2;
    }
    const char *node = g_getenv("OPENFLIP_WEB_RENDER_NODE");
    dma = node != NULL;
    g_autoptr(WPEDisplay) display = web_display(node);
    if (!display) {
        g_printerr("OPENFLIP_WPE_HOST_FAIL display\n");
        return 1;
    }
    g_autoptr(WebKitNetworkSession) session = webkit_network_session_new_ephemeral();
    g_autoptr(WebKitSettings) settings = webkit_settings_new();
    if (!web_acceleration(settings, dma)) {
        g_printerr("OPENFLIP_WPE_HOST_FAIL acceleration\n");
        return 1;
    }
    g_autoptr(WebKitWebView) view = g_object_new(WEBKIT_TYPE_WEB_VIEW,
        "display", display, "network-session", session, "settings", settings, NULL);
    WPEView *surface = webkit_web_view_get_wpe_view(view);
    if (!surface || wpe_view_get_display(surface) != display ||
        !wpe_toplevel_resize(wpe_view_get_toplevel(surface), 240, 320) ||
        wpe_view_get_width(surface) != 240 || wpe_view_get_height(surface) != 320) {
        g_printerr("OPENFLIP_WPE_HOST_FAIL headless\n");
        return 1;
    }
    loop = g_main_loop_new(NULL, FALSE);
    g_signal_connect(surface, "buffer-rendered", G_CALLBACK(rendered), view);
    g_signal_connect(view, "decide-policy", G_CALLBACK(decide), NULL);
    g_signal_connect(view, "load-failed", G_CALLBACK(load_failed), NULL);
    g_signal_connect(view, "web-process-terminated", G_CALLBACK(terminated), NULL);
    g_signal_connect(view, "load-changed", G_CALLBACK(loaded), NULL);
    resume_trial = !g_strcmp0(g_getenv("OPENFLIP_RESUME_TRIAL"), "1");
    g_autoptr(GSource) timer = g_timeout_source_new_seconds(resume_trial ? 60 : 45);
    g_source_set_callback(timer, timeout, NULL, NULL);
    g_source_attach(timer, NULL);
    webkit_web_view_load_html(view, form, NULL);
    if (!failure && !passed) g_main_loop_run(loop);
    g_source_destroy(timer);
    if (resume_timer) g_source_remove(resume_timer);
    g_free(resume_token);
    g_signal_handlers_disconnect_by_data(surface, view);
    g_clear_object(&view);
    g_main_loop_unref(loop);
    if (failure || !passed) {
        g_printerr("OPENFLIP_WPE_HOST_FAIL %s\n", failure ? failure : "incomplete");
        return 1;
    }
    if (resume_trial) g_print("OPENFLIP_WPE_RESUME_OK\n");
    if (dma) g_print("OPENFLIP_WPE_DMABUF_OK\n");
    g_print("OPENFLIP_WPE_PAINT_OK\n");
    g_print("OPENFLIP_WPE_HOST_OK\n");
    return 0;
}
