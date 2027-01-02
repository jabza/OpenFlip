// Addresses typed or chosen on the phone. Browser opens HTTPS only, and the
// host checks every address again before it asks the network for anything.
#pragma once
#include "link.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

// The site's name, without www. Empty for anything that isn't HTTPS.
static inline const char *address_site(const char *url, char *out, size_t size)
{
    *out = 0;
    if (strncmp(url, "https://", 8)) return out;
    url += 8;
    if (!strncmp(url, "www.", 4)) url += 4;
    size_t n = strcspn(url, "/?#");
    // The end of a long name says who owns it.
    if (n < size) snprintf(out, size, "%.*s", (int)n, url);
    else snprintf(out, size, "...%.*s", (int)(size - 4), url + n - (size - 4));
    return out;
}

// Appends ?key=text. False if it doesn't fit.
static inline bool address_query(char *out, size_t size, const char *url, const char *key, const char *text)
{
    int n = snprintf(out, size, "%s%c%s=", url, strchr(url, '?') ? '&' : '?', key);
    if (n < 0 || (size_t)n >= size) return false;
    for (const unsigned char *c = (const unsigned char *)text; *c; ++c) {
        if ((size_t)n + 4 > size) return false;
        if (isalnum(*c) || strchr("-._~", *c)) out[n++] = (char)*c;
        else if (*c == ' ') out[n++] = '+';
        else n += snprintf(out + n, size - (size_t)n, "%%%02X", *c);
    }
    out[n] = 0;
    return true;
}

// Puts a place and typed words into an address from tools.json. False if they
// don't fit.
static inline bool address_here(char *out, size_t size, const char *pattern, double latitude, double longitude, const char *text)
{
    char words[WEB_URL_MAX], *query = words;
    if (!address_query(words, sizeof words, "", "", text)) return false;
    query += 2;                                     // ?=
    size_t n = 0;
    while (*pattern && n < size) {
        int more = 1;
        const char *end = *pattern == '{' ? strchr(pattern, '}') : NULL;
        if (!strncmp(pattern, "{text}", 6)) more = snprintf(out + n, size - n, "%s", query);
        else if (end) more = snprintf(out + n, size - n, "%.6f", pattern[2] == 'a' ? latitude : longitude);
        else out[n] = *pattern;
        pattern = (end ? end : pattern) + 1;
        n += (size_t)more;
    }
    if (n >= size) return false;
    out[n] = 0;
    return true;
}

// Words become a search and bbc.co.uk becomes an address. Anything with login
// details or another scheme is refused instead of being sent to a search site.
static inline bool address_typed(char *out, size_t size, const char *text)
{
    while (isspace((unsigned char)*text)) ++text;
    size_t n = strlen(text);
    while (n && isspace((unsigned char)text[n-1])) --n;
    char word[WEB_URL_MAX];
    if (!n || n >= sizeof word) return false;
    memcpy(word, text, n);
    word[n] = 0;
    const char *rest = word;
    bool named = !strncasecmp(word, "https://", 8) || !strncasecmp(word, "http://", 7);
    if (named) rest = strchr(word, ':') + 3;
    size_t host = strcspn(rest, "/?#");
    bool spaced = strpbrk(word, " \t\n") != NULL;
    const char *dot = memchr(rest, '.', host), *colon = memchr(rest, ':', host);
    if (named || (!spaced && dot && dot != rest && rest[host-1] != '.')) {
        if (!host || spaced || memchr(rest, '@', host) || strchr(rest, '\\')) return false;
        for (size_t i = 0; i < host; ++i)
            if (!isalnum((unsigned char)rest[i]) && !strchr(".-:", rest[i])) return false;
        int length = snprintf(out, size, "https://%s%s", rest, rest[host] ? "" : "/");
        return length > 0 && (size_t)length < size;
    }
    if (strchr(word, '@') || (colon && !spaced)) return false;
    return address_query(out, size, "https://html.duckduckgo.com/html/", "q", word);
}

// International form without + or 00, as WhatsApp links want it.
static inline bool address_phone(char out[20], const char *text)
{
    int n = 0;
    if (!strncmp(text, "00", 2)) text += 2;
    for (; *text; ++text) {
        if (!isdigit((unsigned char)*text)) continue;
        if (n >= 15) return false;
        out[n++] = *text;
    }
    out[n] = 0;
    return n >= 7 && *out != '0';
}
