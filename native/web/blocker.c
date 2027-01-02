// Loaded into the page's own process. It sees each request before it leaves and
// drops ads and trackers, so they cost no network, memory or processor time.
#include <libsoup/soup.h>
#include <wpe/webkit-web-process-extension.h>

#include "blocker.h"
#include "blocklist.h"

static struct blocklist list;
static char **allowed;      // sites where the owner turned it off

// The part of a name that somebody owns, such as trainline.co.uk
static const char *owner(const char *host)
{
    const char *base = host && *host ? soup_tld_get_base_domain(host, NULL) : NULL;
    return base ? base : host ? host : "";
}

static char *host_of(const char *uri)
{
    g_autoptr(GUri) parsed = uri ? g_uri_parse(uri, SOUP_HTTP_URI_FLAGS, NULL) : NULL;
    const char *host = parsed ? g_uri_get_host(parsed) : NULL;
    return g_ascii_strdown(host ? host : "", -1);
}

static enum blocklist_kind kind(WebKitURIRequest *request)
{
    SoupMessageHeaders *headers = webkit_uri_request_get_http_headers(request);
    const char *accept = headers ? soup_message_headers_get_one(headers, "Accept") : NULL;
    if (!accept) return BLOCK_OTHER;
    return g_str_has_prefix(accept, "text/html") ? BLOCK_FRAME : g_str_has_prefix(accept, "text/css") ? BLOCK_STYLE :
           g_str_has_prefix(accept, "image/") ? BLOCK_IMAGE : BLOCK_OTHER;
}

// Browser's search has a style of ours that shows no small pictures. The site's own one comes from a second server,
// and the results stayed white until it had.
static bool spare(const char *site, const char *host, enum blocklist_kind kind)
{
    return !strcmp(site, "html.duckduckgo.com") &&
           (kind == BLOCK_STYLE || !strcmp(host, "external-content.duckduckgo.com") || !strcmp(host, "i.duckduckgo.com"));
}

static gboolean send_request(WebKitWebPage *view, WebKitURIRequest *request, WebKitURIResponse *from, gpointer data)
{
    (void)data;
    const char *uri = webkit_uri_request_get_uri(request), *page = webkit_web_page_get_uri(view);
    // Never the page itself, also not on its way from one address to the next.
    if (!page || !g_str_has_prefix(uri, "http") || !strcmp(uri, page) ||
        (from && !strcmp(webkit_uri_response_get_uri(from), page))) return FALSE;
    g_autofree char *site = host_of(page), *host = host_of(uri), *small = g_ascii_strdown(uri, -1);
    if (!*site || !*host) return FALSE;
    if (spare(site, host, kind(request))) return TRUE;
    g_autofree char *mine = g_strdup(owner(site));
    if (allowed && g_strv_contains((const char *const *)allowed, mine)) return FALSE;
    return blocklist_blocks(&list, small, site, strcmp(mine, owner(host)) != 0, kind(request));
}

static void message(WebKitWebProcessExtension *extension, WebKitUserMessage *text, gpointer data)
{
    (void)extension, (void)data;
    GVariant *sites = webkit_user_message_get_parameters(text);
    if (strcmp(webkit_user_message_get_name(text), BLOCKER_SITES) || !sites ||
        !g_variant_is_of_type(sites, G_VARIANT_TYPE_STRING_ARRAY)) return;
    g_strfreev(allowed);
    allowed = g_variant_dup_strv(sites, NULL);
}

static void page_created(WebKitWebProcessExtension *extension, WebKitWebPage *page, gpointer data)
{
    (void)extension, (void)data;
    g_signal_connect(page, "send-request", G_CALLBACK(send_request), NULL);
}

G_MODULE_EXPORT void webkit_web_process_extension_initialize_with_user_data(WebKitWebProcessExtension *extension,
                                                                            const GVariant *data);
G_MODULE_EXPORT void webkit_web_process_extension_initialize_with_user_data(WebKitWebProcessExtension *extension,
                                                                            const GVariant *data)
{
    const char *path;
    g_variant_get((GVariant *)data, "(&s^as)", &path, &allowed);
    // Mapped for as long as the process lives.
    GMappedFile *file = g_mapped_file_new(path, FALSE, NULL);
    if (!file || !blocklist_open(&list, g_mapped_file_get_contents(file), g_mapped_file_get_length(file))) return;
    g_signal_connect(extension, "page-created", G_CALLBACK(page_created), NULL);
    g_signal_connect(extension, "user-message-received", G_CALLBACK(message), NULL);
}
