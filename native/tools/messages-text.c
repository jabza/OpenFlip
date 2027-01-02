// What a text costs to send, how it reads in our fonts, where its lines end, and which
// web pages it names.
#include "messages.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

enum { JOINER = 0x200d, DAMAGED = 0xfffd, EMOJI = 0x2600 };

// The character at s, which is also copied to c. 0 at the end.
static int letter(const char *s, char c[5])
{
    unsigned char lead = (unsigned char)*s;
    int size = lead < 0xc0 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4, n = 1;
    int code = size == 1 ? lead : lead & 0x7f >> size;
    while (n < size && (s[n] & 0xc0) == 0x80) code = code << 6 | (s[n++] & 0x3f);
    memcpy(c, s, n);
    c[n] = 0;
    return n < size || (lead >= 0x80 && lead < 0xc0) ? DAMAGED : code;
}

// How many places it takes in the 7-bit alphabet of GSM, or 0 if it has none.
// One that isn't there makes the whole text use the larger 16-bit alphabet.
static int places(const char *c)
{
    static const char one[] =
        "@£$¥èéùìòÇ\nØø\rÅåΔ_ΦΓΛΩΠΨΣΘΞÆæßÉ !\"#¤%&'()*+,-./0123456789:;<=>?¡"
        "ABCDEFGHIJKLMNOPQRSTUVWXYZÄÖÑÜ§¿abcdefghijklmnopqrstuvwxyzäöñüà";
    return strstr(one, c) ? 1 : strstr("^{}\\[~]|€", c) ? 2 : 0;
}

struct sms_size sms_size(const char *text)
{
    char c[5];
    bool small = true;
    for (const char *s = text; letter(s, c); s += strlen(c)) small &= places(c) > 0;
    int single = small ? 160 : 70, joined = small ? 153 : 67, all = 0;
    struct sms_size last = { .room = joined, .parts = 1 };
    for (const char *s = text; letter(s, c); s += strlen(c)) {
        int n = small ? places(c) : strlen(c) == 4 ? 2 : 1;
        // A sign that takes two places is never divided between two texts.
        if (last.used + n > joined) {
            ++last.parts;
            last.used = 0;
        }
        last.used += n;
        all += n;
    }
    return all > single ? last : (struct sms_size){ all, single, 1 };
}

void readable(char *text)
{
    // A sign is shown without its skin tone and whatever is joined to it.
    static const struct { int first, last; const char *as; } table[] = {
        { 0x01, 0x09, " " }, { 0x0b, 0x1f, "" }, { 0x7f, 0x9f, "" }, { 0x300, 0x36f, "" },
        { 0x2000, 0x200a, " " }, { 0x200b, 0x200f, "" }, { 0x2010, 0x2011, "-" }, { 0x202a, 0x202e, "" },
        { 0x202f, 0x202f, " " }, { 0x2060, 0x206f, "" }, { 0x20e3, 0x20e3, "" }, { 0xfe00, 0xfe0f, "" },
        { 0x1f3fb, 0x1f3ff, "" }, { 0xe0000, 0xe007f, "" }, { DAMAGED, DAMAGED, "?" }
    };
    char c[5], *out = text;
    int code = 0;
    for (const char *s = text; *s;) {
        bool joined = code == JOINER;
        code = letter(s, c);
        s += strlen(c);
        if (joined && code >= EMOJI) continue;
        for (size_t i = 0; i < sizeof table / sizeof *table; ++i)
            if (code >= table[i].first && code <= table[i].last) strcpy(c, table[i].as);
        size_t n = strlen(c);
        memcpy(out, c, n);
        out += n;
    }
    *out = 0;
}

bool take_line(const char **text, char *line, int size, int room, enum ui_font font)
{
    const char *s = *text;
    int n = 0, space = 0, width = 0;
    if (!*s) return false;
    while (s[n] && s[n] != '\n') {
        char c[5] = { s[n] };
        int bytes = 1;
        while (bytes < 4 && (s[n + bytes] & 0xc0) == 0x80) { c[bytes] = s[n + bytes]; ++bytes; }
        width += ui_width(font, c);
        if ((width > room && *c != ' ') || n + bytes >= size) {
            if (space) n = space;
            break;
        }
        n += bytes;
        if (*c == ' ') space = n;
    }
    *text += n + (s[n] == '\n');
    while (n && s[n - 1] == ' ') --n;
    memcpy(line, s, (size_t)n);
    line[n] = 0;
    return true;
}

// --- links ---

static bool starts(const char *s, int n, const char *with) { return n >= (int)strlen(with) && !strncasecmp(s, with, strlen(with)); }

// Whether a name without https:// means a web page. People often leave out the space after
// a full stop, so an ending that could be a word needs a page behind it, as in t.me/news.
static bool is_site(const char *s, int n, bool page)
{
    static const char *const ends[] = {
        "com", "org", "net", "info", "app", "dev", "edu", "gov", "tv", "io", "eu", "uk", "de", "fr", "nl", "pl", "pt", "ch", "us", "ca", "au", "ie"
    };
    int dots = 0, last = 0;
    for (int i = 0; i < n; ++i) {
        if (s[i] == '.') {
            if (i == last) return false;
            ++dots;
            last = i + 1;
        } else if (!isalnum((unsigned char)s[i]) && s[i] != '-') return false;
    }
    int end = n - last;
    if (!dots || end < 2) return false;
    for (int i = last; i < n; ++i) if (!isalpha((unsigned char)s[i])) return false;
    if (page && end <= 4) return true;
    for (size_t i = 0; i < sizeof ends / sizeof *ends; ++i) if (end == (int)strlen(ends[i]) && !strncasecmp(s + last, ends[i], (size_t)end)) return true;
    return false;
}

static bool is_link(const char *s, int n)
{
    bool named = starts(s, n, "https://") || starts(s, n, "http://");
    if (named) {
        const char *host = strchr(s, ':') + 3;
        n -= (int)(host - s);
        s = host;
    }
    int host = 0;
    while (host < n && !strchr("/?#:", s[host])) {
        if (!isalnum((unsigned char)s[host]) && s[host] != '.' && s[host] != '-') return false; // An email address too
        ++host;
    }
    if (named) return host > 2 && memchr(s, '.', (size_t)host);
    return (host == n || s[host] != ':') && (is_site(s, host, host + 1 < n) || (starts(s, host, "www.") && is_site(s + 4, host - 4, true)));
}

int find_links(const char *text, struct link out[LINKS_MOST])
{
    int n = 0;
    for (const char *s = text; *s && n < LINKS_MOST;) {
        int size = (int)strcspn(s, " \n\t<>\"|"), from = 0, to = size;
        while (from < to && strchr("([{'*_", s[from])) ++from;
        // What closes a sentence isn't part of it. A bracket is, if it was opened in there.
        int open = 0;
        for (int i = from; i < to; ++i) open += s[i] == '(' ? 1 : s[i] == ')' ? -1 : 0;
        while (to > from && (strchr(".,;:!?'*_]}", s[to-1]) || (s[to-1] == ')' && open < 0))) open += s[--to] == ')';
        if (to > from && is_link(s + from, to - from)) out[n++] = (struct link){ (int)(s - text) + from, (int)(s - text) + to };
        s += size;
        if (*s) ++s;
    }
    return n;
}

// The Browser only opens pages that arrive unchanged and unread, so all begin with https.
bool link_address(const char *text, const struct link *link, char out[LINK_SIZE])
{
    const char *s = text + link->from;
    int size = link->to - link->from, skip = starts(s, size, "https://") ? 8 : starts(s, size, "http://") ? 7 : 0;
    int n = snprintf(out, LINK_SIZE, "https://");
    for (int i = skip; i < size; ++i) {
        if (n + 4 > LINK_SIZE) return false;
        n += snprintf(out + n, LINK_SIZE - (size_t)n, s[i] & 0x80 ? "%%%02X" : "%c", (unsigned char)s[i]);
    }
    return true;
}
