// A file that a page gives instead of showing it. The owner is asked first, with its name
// and size. It comes into a folder of the host's own, and then the shell gets it open.
// One at a time.
#pragma once

enum { FETCH_TELL_US = 300000, GIVEN_US = 10000000 };
static struct { WebKitDownload *item; guint64 size; gint64 told, refused; } fetch;

static char *fetch_path(void)
{
    const char *cache = getenv("CACHE_DIRECTORY");
    return cache && *cache == '/' ? g_build_filename(cache, "download", NULL) : NULL;
}

// Also the name that WebKit gives it until it's whole
static void fetch_clean(void)
{
    g_autofree char *path = fetch_path();
    g_autofree char *part = path ? g_strconcat(path, ".wkdownload", NULL) : NULL;
    if (!path) return;
    unlink(path);
    unlink(part);
}

// WebKit crashes if one that is over gets cancelled.
static void fetch_end(bool over)
{
    g_autoptr(WebKitDownload) item = g_steal_pointer(&fetch.item);
    if (!item) return;
    g_signal_handlers_disconnect_by_data(item, &fetch);
    if (!over) webkit_download_cancel(item);
    fetch_clean();
}

// 1 for no room, 2 for anything else
static void fetch_fail(int why, bool over)
{
    fetch_end(over);
    say(STDIN_FILENO, g_strdup_printf("g-%d", why));
}

static bool fetch_fits(guint64 size)
{
    struct statvfs disk;
    const char *cache = getenv("CACHE_DIRECTORY");
    return cache && !statvfs(cache, &disk) && file_fits((guint64)disk.f_bavail * disk.f_frsize, size);
}

static void fetch_answer(int choice)
{
    if (!fetch.item) return;
    if (choice) {
        fetch.refused = g_get_monotonic_time();
        fetch_end(false);
    }
    else {
        g_autofree char *path = fetch_path();
        fetch_clean();
        webkit_download_set_allow_overwrite(fetch.item, TRUE);
        webkit_download_set_destination(fetch.item, path);
    }
}

static void close_window(void);

// True: the answer comes later.
static gboolean fetch_named(WebKitDownload *item, const char *suggested, gpointer data)
{
    (void)data;
    WebKitURIResponse *response = webkit_download_get_response(item);
    const char *uri = webkit_uri_request_get_uri(webkit_download_get_request(item)), *mime = response ? webkit_uri_response_get_mime_type(response) : NULL;
    if (below.view && !committed) close_window();       // It was only opened for the file.
    // What a page makes itself has no site of its own.
    g_autofree char *site = origin(uri);
    if (!site) site = origin(webkit_web_view_get_uri(web));
    g_autofree char *name = g_utf8_make_valid(suggested ? suggested : "", -1);
    g_strdelimit(name, "\n", ' ');
    fetch.size = response ? webkit_uri_response_get_content_length(response) : 0;
    if (!site || ahead.quiet) fetch_end(false);
    else if (!fetch_fits(fetch.size)) fetch_fail(1, false);
    else ask(g_strdup_printf("qd%" G_GUINT64_FORMAT " %s\n%.400s\n%s/", fetch.size, mime && !strchr(mime, '\n') ? mime : "", name, site), fetch_answer);
    return TRUE;
}

static void fetch_data(WebKitDownload *item, guint64 more, gpointer data)
{
    (void)more; (void)data;
    guint64 got = webkit_download_get_received_data_length(item);
    gint64 now = g_get_monotonic_time();
    if (now - fetch.told < FETCH_TELL_US) return;
    fetch.told = now;
    // What is still to come, and the shell's copy
    if (!fetch_fits(fetch.size > got ? fetch.size - got / 2 : got / 2)) fetch_fail(1, false);
    else say(STDIN_FILENO, g_strdup_printf("g%" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT, got / 1000, fetch.size / 1000));
}

static void fetch_failed(WebKitDownload *item, GError *error, gpointer data)
{
    (void)item; (void)error; (void)data;
    fetch_fail(2, true);
}

static void fetch_finished(WebKitDownload *item, gpointer data)
{
    (void)item; (void)data;
    g_autofree char *path = fetch_path();
    int file = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (file < 0) fetch_fail(2, true);
    else {
        fetch_end(true);                        // It stays for as long as somebody has it open.
        say_file(STDIN_FILENO, file);
    }
}

static void fetch_started(WebKitNetworkSession *session, WebKitDownload *item, gpointer data)
{
    (void)session; (void)data;
    g_autofree char *path = fetch_path();
    if (fetch.item || !path || !online()) {
        webkit_download_cancel(item);
        return;
    }
    fetch.item = g_object_ref(item);
    fetch.size = 0;
    fetch.told = 0;
    g_signal_connect(item, "decide-destination", G_CALLBACK(fetch_named), &fetch);
    g_signal_connect(item, "received-data", G_CALLBACK(fetch_data), &fetch);
    g_signal_connect(item, "failed", G_CALLBACK(fetch_failed), &fetch);
    g_signal_connect(item, "finished", G_CALLBACK(fetch_finished), &fetch);
}

// The page itself may give one, but not ask again and again. One in a frame needs a key
// that led to it, so that an advertisement can't ask.
static bool fetch_may(bool top)
{
    return touched >= fetch.refused && (top || g_get_monotonic_time() - touched < GIVEN_US);
}

// Whether the site says that it's to keep, and not to look at. A PDF is for Files in
// any case, also where WebKit was built with its own viewer.
static bool fetch_meant(WebKitURIResponse *response, bool top)
{
    const char *mime = webkit_uri_response_get_mime_type(response);
    if (top && mime && !g_ascii_strcasecmp(mime, "application/pdf")) return true;
    SoupMessageHeaders *headers = webkit_uri_response_get_http_headers(response);
    const char *how = headers ? soup_message_headers_get_one(headers, "Content-Disposition") : NULL;
    return how && !g_ascii_strncasecmp(how + strspn(how, " \t"), "attachment", 10);
}
