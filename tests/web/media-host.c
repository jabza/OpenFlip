// Offline HTML video test for the playback engine. Only an embedded clip.
// A page event alone is not a pass: the moving bars must reach the RGB565 frame.
#include <unistd.h>
#include "../../native/web/render.h"

static const char page[] =
#include "media-page.h"
;
static const struct { const char *name; bool video; } trials[] = {
    { "formats", false }, { "file", true }, { "stream", true }, { "sound", true },
};
static GMainLoop *loop;
static const char *failure;
static unsigned trial, seen;
static uint16_t frame[WEB_PIXELS];
static gint64 started;

static void fail(const char *reason)
{
    if (!failure) failure = reason;
    g_main_loop_quit(loop);
}

static gboolean timeout(gpointer view)
{
    const char *step = webkit_web_view_get_title(view);
    g_printerr("OPENFLIP_WPE_MEDIA stopped at step=%s positions=%u ms=%d\n", step ? step : "none",
               (unsigned)__builtin_popcount(seen), (int)((g_get_monotonic_time() - started) / 1000));
    fail(trial < G_N_ELEMENTS(trials) ? trials[trial].name : "timeout");
    return G_SOURCE_REMOVE;
}

static void terminated(WebKitWebView *view, WebKitWebProcessTerminationReason reason, gpointer data)
{
    (void)view; (void)reason; (void)data;
    fail("web-process");
}

// Classify one saturated bar. Allow for range and rounding differences.
static int bar(uint16_t pixel)
{
    unsigned r = pixel >> 11, g = (pixel >> 6) & 31, b = pixel & 31;
    if (r > 24 && g > 24 && b > 24) return 3;
    if (r > 24 && g < 8 && b < 8) return 0;
    if (r < 8 && g > 24 && b < 8) return 1;
    if (r < 8 && g < 8 && b > 24) return 2;
    return -1;
}

static void rendered(WPEView *surface, WPEBuffer *buffer, gpointer data)
{
    (void)surface; (void)data;
    if (wpe_buffer_get_width(buffer) != WEB_WIDTH || wpe_buffer_get_height(buffer) != WEB_HEIGHT) return;
    if (!web_read_frame(buffer, false, frame, NULL, WEB_PIXELS, WEB_HEIGHT)) {
        fail("buffer-layout");
        return;
    }
    int first = bar(frame[72 * WEB_WIDTH + 30]);
    if (first < 0) return;
    for (int i = 1; i < 4; ++i)
        if (bar(frame[72 * WEB_WIDTH + 30 + 60 * i]) != (first + i) % 4) return;
    seen |= 1u << first;
}

static void next(WebKitWebView *view);

static void finished(GObject *object, GAsyncResult *async, gpointer data)
{
    (void)data;
    g_autoptr(GError) error = NULL;
    g_autoptr(JSCValue) value = webkit_web_view_call_async_javascript_function_finish(
        WEBKIT_WEB_VIEW(object), async, &error);
    g_autofree char *text = value && jsc_value_is_string(value) ? jsc_value_to_string(value) : NULL;
    unsigned positions = (unsigned)__builtin_popcount(seen);
    g_print("OPENFLIP_WPE_MEDIA %s %s positions=%u ms=%d\n", trials[trial].name,
            text ? text : "javascript", positions, (int)((g_get_monotonic_time() - started) / 1000));
    // Two different bar positions show that the picture moved on screen.
    if (!text || !g_str_has_prefix(text, "ok") || (trials[trial].video && positions < 2)) {
        fail(trials[trial].name);
        return;
    }
    ++trial;
    next(WEBKIT_WEB_VIEW(object));
}

static void next(WebKitWebView *view)
{
    if (trial == G_N_ELEMENTS(trials)) {
        g_main_loop_quit(loop);
        return;
    }
    seen = 0;
    started = g_get_monotonic_time();
    g_autofree char *script = g_strdup_printf("return await trials.%s();", trials[trial].name);
    webkit_web_view_call_async_javascript_function(view, script, -1, NULL, NULL, NULL, NULL,
                                                   finished, NULL);
}

static void loaded(WebKitWebView *view, WebKitLoadEvent event, gpointer data)
{
    (void)data;
    if (event == WEBKIT_LOAD_FINISHED) next(view);
}

int main(void)
{
    if (!geteuid() || g_getenv("WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS")) {
        g_printerr("OPENFLIP_WPE_MEDIA_FAIL environment\n");
        return 2;
    }
    g_autoptr(WPEDisplay) display = web_display(NULL);
    g_autoptr(WebKitNetworkSession) session = webkit_network_session_new_ephemeral();
    g_autoptr(WebKitSettings) settings = webkit_settings_new();
    webkit_settings_set_enable_media(settings, TRUE);
    webkit_settings_set_enable_mediasource(settings, TRUE);
    webkit_settings_set_enable_write_console_messages_to_stdout(settings, TRUE);
    webkit_settings_set_media_playback_requires_user_gesture(settings, FALSE);
    webkit_settings_set_media_playback_allows_inline(settings, TRUE);
    if (!display || !web_acceleration(settings, false)) {
        g_printerr("OPENFLIP_WPE_MEDIA_FAIL display\n");
        return 1;
    }
    g_autoptr(WebKitWebView) view = g_object_new(WEBKIT_TYPE_WEB_VIEW,
        "display", display, "network-session", session, "settings", settings, NULL);
    WPEView *surface = webkit_web_view_get_wpe_view(view);
    if (!surface || !wpe_toplevel_resize(wpe_view_get_toplevel(surface), WEB_WIDTH, WEB_HEIGHT)) {
        g_printerr("OPENFLIP_WPE_MEDIA_FAIL headless\n");
        return 1;
    }
    loop = g_main_loop_new(NULL, FALSE);
    g_signal_connect(surface, "buffer-rendered", G_CALLBACK(rendered), view);
    g_signal_connect(view, "web-process-terminated", G_CALLBACK(terminated), NULL);
    g_signal_connect(view, "load-changed", G_CALLBACK(loaded), NULL);
    guint timer = g_timeout_add_seconds(75, timeout, view);
    // Sites have a real origin. WebKit refuses a Media Source URL in an opaque one.
    webkit_web_view_load_html(view, page, "https://media.openflip.invalid/");
    if (!failure) g_main_loop_run(loop);
    if (!failure) g_source_remove(timer);
    g_signal_handlers_disconnect_by_data(surface, view);
    g_clear_object(&view);
    g_main_loop_unref(loop);
    if (failure) {
        g_printerr("OPENFLIP_WPE_MEDIA_FAIL %s\n", failure);
        return 1;
    }
    g_print("OPENFLIP_WPE_MEDIA_OK\n");
    return 0;
}
