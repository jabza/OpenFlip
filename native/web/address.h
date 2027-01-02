// Addresses typed or chosen on the phone. Browser opens HTTPS only, and the
// host checks every address again before it asks the network for anything.
#pragma once
#include "link.h"
#include "../tools/places.h"
#include "../tools/trains.h"
#include "../when.h"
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

// What an address from tools.json may take. See tool.h. A place that isn't there
// leaves its marks empty.
struct address_fill { const char *language, *text; const struct spot *here, *to; const struct journey *journey; };

// Adds text as a part of an address.
static inline void address_add(char *out, size_t size, size_t *n, const char *text)
{
    for (const unsigned char *c = (const unsigned char *)text; *c; ++c) {
        if (*n + 4 > size) { *n = size; return; }
        if (isalnum(*c) || strchr("-._~", *c)) out[(*n)++] = (char)*c;
        else *n += (size_t)snprintf(out + *n, size - *n, "%%%02X", *c);
    }
}

// Uber's addresses hold JSON. A quote would end the string that the name is in.
static inline void address_plain(char *text)
{
    for (; *text; ++text) if (*text == '"' || *text == '\\' || (unsigned char)*text < ' ') *text = '-';
}

// Uber Eats packs the place into one word: JSON with its signs encoded, in Base64.
static inline void address_feed(char *out, size_t size, size_t *n, const struct spot *at)
{
    static const char sign[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char json[900], text[900], word[1300];
    char plain[sizeof at->address];
    size_t m = 0, w = 0;
    strcpy(plain, at->address);
    address_plain(plain);
    address_add(text, sizeof text, &m, plain);
    if (m >= sizeof text) m = 0;
    text[m] = 0;
    int length = snprintf(json, sizeof json, "%%7B%%22address%%22%%3A%%22%s%%22%%2C%%22latitude%%22%%3A%.6f%%2C%%22longitude%%22%%3A%.6f%%7D",
                          text, at->latitude, at->longitude);
    if (length < 0 || (size_t)length >= sizeof json) { *n = size; return; }
    for (int i = 0; i < length; i += 3) {
        unsigned bits = (unsigned)(unsigned char)json[i] << 16;
        if (i + 1 < length) bits |= (unsigned)(unsigned char)json[i + 1] << 8;
        if (i + 2 < length) bits |= (unsigned char)json[i + 2];
        for (int j = 0; j < 4; ++j) word[w++] = i + j > length ? '=' : sign[bits >> (18 - 6*j) & 63];
    }
    word[w] = 0;
    address_add(out, size, n, word);
}

// 2027-01-31T17:05:00, in the time of the place as timetables are
static inline void address_time(char *out, size_t size, int day, int minute)
{
    struct tm t = when_date(day);
    snprintf(out, size, "%04d-%02d-%02dT%02d:%02d:00", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, minute / 60 % 24, minute % 60);
}

// Who travels, in Trainline's words: a day of birth for each, and the railcards. The day only says who pays as a child.
static inline void address_who(char *out, size_t size, size_t *n, const struct journey *j)
{
    int people = j->who.adults + j->who.children;
    for (int i = 0; i < people + (*j->who.card ? j->who.cards : 0) && *n < size; ++i) {
        int room = (int)(size - *n), child_born = when_date(j->day).tm_year + 1900 - 10;
        int used = i < people ? snprintf(out + *n, (size_t)room, "%spassengers%%5B%%5D=%d-01-01", i ? "&" : "", i < j->who.adults ? 1990 : child_born)
                              : snprintf(out + *n, (size_t)room, "&passengerDiscountCards%%5B%%5D=urn%%3Atrainline%%3Aatoc%%3Acard%%3A%s", j->who.card);
        *n += (size_t)used;
    }
    if (*n > size) *n = size;
}

// Fills in an address from tools.json. False if it gets too long.
static inline bool address_fill(char *out, size_t size, const char *pattern, const struct address_fill *with)
{
    static const struct spot nowhere;
    static const struct journey none;
    const struct spot *here = with->here ? with->here : &nowhere, *to = with->to ? with->to : &nowhere;
    const struct journey *journey = with->journey ? with->journey : &none;
    char line[sizeof to->name + sizeof to->address + 2];
    size_t n = 0;
    while (*pattern && n + 1 < size) {
        size_t mark = *pattern == '{' ? strcspn(pattern, "}") + 1 : 0;
        #define MARK(name) (mark == sizeof name - 1 && !strncmp(pattern, name, mark))
        if (!mark) { out[n++] = *pattern++; continue; }
        *line = 0;
        if (MARK("{lat}")) snprintf(line, sizeof line, "%.6f", here->latitude);
        else if (MARK("{lon}")) snprintf(line, sizeof line, "%.6f", here->longitude);
        else if (MARK("{tolat}")) snprintf(line, sizeof line, "%.6f", to->latitude);
        else if (MARK("{tolon}")) snprintf(line, sizeof line, "%.6f", to->longitude);
        else if (MARK("{from}")) snprintf(line, sizeof line, "%s", here->address);
        else if (MARK("{to}")) snprintf(line, sizeof line, "%s%s%s", to->name, *to->address ? ", " : "", to->address);
        else if (MARK("{origin}")) snprintf(line, sizeof line, "%s", journey->from);
        else if (MARK("{destination}")) snprintf(line, sizeof line, "%s", journey->to);
        else if (MARK("{when}")) address_time(line, sizeof line, journey->day, journey->minute);
        else if (MARK("{back}")) address_time(line, sizeof line, journey->back, journey->back_minute);
        address_plain(line);
        if (MARK("{lang}")) address_add(out, size, &n, with->language);
        else if (MARK("{text}")) address_add(out, size, &n, with->text ? with->text : "");
        else if (MARK("{who}")) address_who(out, size, &n, journey);
        else if (MARK("{feed}")) address_feed(out, size, &n, here);
        else address_add(out, size, &n, line);
        #undef MARK
        pattern += mark;
    }
    if (n + 1 >= size || *pattern) return false;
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
