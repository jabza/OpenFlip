#pragma once

#include <glib.h>
#include <stdbool.h>
#include <string.h>

// Where the general browser may go: HTTPS with a plain host, and no login
// details in the address. WebKit supplies canonical document URLs. An empty
// view is about:blank.
static inline bool browser_address(const char *uri)
{
    if (!uri) return false;
    if (!strcmp(uri, "about:blank")) return true;
    if (!g_str_has_prefix(uri, "https://") || strpbrk(uri, "\\ \r\n\t")) return false;
    g_autoptr(GUri) url = g_uri_parse(uri, G_URI_FLAGS_ENCODED, NULL);
    if (!url || g_uri_get_userinfo(url)) return false;
    const char *host = g_uri_get_host(url);
    if (!host || !*host) return false;
    for (const char *p = host; *p; ++p)
        if (!g_ascii_isalnum(*p) && !strchr(".-:", *p)) return false;
    return true;
}
