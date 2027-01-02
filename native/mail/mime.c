#define _GNU_SOURCE
#include "mime.h"
#include "charsets.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

// --- growing text ---

static bool room_for(struct text *t, size_t more)
{
    if (t->bad) return false;
    size_t need = t->size + more + 1;
    if (need <= t->room) return true;
    size_t room = t->room ? t->room : 256;
    while (room < need) room *= 2;
    char *data = realloc(t->data, room);
    if (!data) return t->bad = true, false;
    t->data = data;
    t->room = room;
    return true;
}
void text_add(struct text *t, const char *bytes, size_t size)
{
    if (!room_for(t, size)) return;
    if (size) memcpy(t->data + t->size, bytes, size);
    t->data[t->size += size] = 0;
}
void text_put(struct text *t, const char *s) { text_add(t, s, strlen(s)); }
void text_format(struct text *t, const char *format, ...)
{
    va_list args, again;
    va_start(args, format);
    va_copy(again, args);
    int n = vsnprintf(NULL, 0, format, args);
    va_end(args);
    if (n >= 0 && room_for(t, (size_t)n)) {
        vsnprintf(t->data + t->size, (size_t)n + 1, format, again);
        t->size += (size_t)n;
    }
    va_end(again);
}
void text_free(struct text *t)
{
    free(t->data);
    *t = (struct text){0};
}

// --- encodings ---

static int digit64(unsigned char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '+' ? 62 : c == '/' ? 63 : -1;
}
size_t mime_base64(char *s, size_t size)
{
    size_t n = 0;
    unsigned bits = 0, have = 0;
    for (size_t i = 0; i < size; ++i) {
        int d = digit64((unsigned char)s[i]);
        if (s[i] == '=') have = 0; // Parts that were joined each have their own end.
        if (d < 0) continue;
        bits = bits << 6 | (unsigned)d;
        if ((have += 6) >= 8) s[n++] = (char)(bits >> (have -= 8));
    }
    return n;
}
static int hex(unsigned char c)
{
    return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
}
size_t mime_quoted(char *s, size_t size)
{
    size_t n = 0;
    for (size_t i = 0; i < size; ++i) {
        if (s[i] != '=') {
            s[n++] = s[i];
            continue;
        }
        if (i + 2 < size && hex((unsigned char)s[i+1]) >= 0 && hex((unsigned char)s[i+2]) >= 0) {
            s[n++] = (char)(hex((unsigned char)s[i+1]) << 4 | hex((unsigned char)s[i+2]));
            i += 2;
            continue;
        }
        size_t end = i + 1; // A line that goes on
        while (end < size && (s[end] == ' ' || s[end] == '\t')) ++end;
        if (end < size && s[end] == '\r') ++end;
        if (end < size && s[end] == '\n') i = end;
        else if (end >= size) break;
        else s[n++] = '=';
    }
    return n;
}
void mime_encode(struct text *out, const void *bytes, size_t size, int line)
{
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const unsigned char *b = bytes;
    int column = 0;
    for (size_t i = 0; i < size; i += 3) {
        unsigned left = size - i > 3 ? 3 : (unsigned)(size - i);
        unsigned v = (unsigned)b[i] << 16 | (left > 1 ? (unsigned)b[i+1] << 8 : 0) | (left > 2 ? b[i+2] : 0);
        char four[] = { digits[v >> 18], digits[v >> 12 & 63], left > 1 ? digits[v >> 6 & 63] : '=', left > 2 ? digits[v & 63] : '=' };
        text_add(out, four, 4);
        if (line && (column += 4) >= line) text_put(out, "\r\n"), column = 0;
    }
    if (column && line) text_put(out, "\r\n");
}

// --- characters ---

static void put_char(struct text *out, unsigned c)
{
    char s[4];
    size_t n = 1;
    if (c < 0x80) s[0] = (char)c;
    else if (c < 0x800) s[0] = (char)(0xc0 | c >> 6), n = 2;
    else if (c < 0x10000) s[0] = (char)(0xe0 | c >> 12), n = 3;
    else s[0] = (char)(0xf0 | c >> 18), n = 4;
    for (size_t i = 1; i < n; ++i) s[i] = (char)(0x80 | (c >> 6*(n - 1 - i) & 63));
    text_add(out, s, n);
}

// The next character of UTF-8. Anything else counts as one of Windows' bytes,
// since that is what it usually is.
static unsigned next_char(const char *s, size_t size, size_t *i)
{
    const unsigned char *b = (const unsigned char *)s + *i;
    size_t left = size - *i, n = b[0] < 0x80 ? 1 : b[0] >= 0xc2 && b[0] < 0xe0 ? 2 : (b[0] & 0xf0) == 0xe0 ? 3 : b[0] >= 0xf0 && b[0] < 0xf5 ? 4 : 0;
    unsigned c = n == 1 ? b[0] : n ? b[0] & (0x7fu >> n) : 0;
    bool good = n && n <= left;
    for (size_t k = 1; good && k < n; ++k) {
        if ((b[k] & 0xc0) != 0x80) good = false;
        c = c << 6 | (b[k] & 63);
    }
    if (good && ((n == 3 && (c < 0x800 || (c >= 0xd800 && c < 0xe000))) || (n == 4 && (c < 0x10000 || c > 0x10ffff)))) good = false;
    *i += good ? n : 1;
    return good ? c : cp1252[b[0] - 0x80] ? cp1252[b[0] - 0x80] : '?';
}

static const uint16_t *table_for(const char *charset)
{
    if (!charset) return NULL;
    static const struct { const char *name; const uint16_t *table; } known[] = {
        { "iso-8859-1", cp1252 }, { "latin1", cp1252 }, { "windows-1252", cp1252 }, { "cp1252", cp1252 },
        { "iso-8859-15", latin9 }, { "latin-9", latin9 }, { "iso-8859-2", latin2 }, { "latin2", latin2 },
        { "windows-1250", cp1250 }, { "cp1250", cp1250 }, { "iso-8859-1-windows-3.1-latin-1", cp1252 }
    };
    for (size_t i = 0; i < sizeof known / sizeof *known; ++i) if (!strcasecmp(charset, known[i].name)) return known[i].table;
    return NULL;
}
void mime_utf8(struct text *out, const char *in, size_t size, const char *charset)
{
    const uint16_t *table = table_for(charset);
    bool wide = charset && !strncasecmp(charset, "utf-16", 6), big = wide && !strcasecmp(charset, "utf-16be");
    size_t i = 0;
    if (wide && size > 1 && ((unsigned char)in[0] ^ (unsigned char)in[1]) == 1 && ((unsigned char)in[0] | (unsigned char)in[1]) == 0xff) {
        big = (unsigned char)in[0] == 0xfe;
        i = 2;
    }
    while (i < size) {
        unsigned c;
        unsigned char b = (unsigned char)in[i];
        if (wide) {
            if (i + 1 >= size) break;
            c = big ? (unsigned)b << 8 | (unsigned char)in[i+1] : (unsigned)(unsigned char)in[i+1] << 8 | b;
            i += 2;
            if (c >= 0xd800 && c < 0xe000) {
                if (c >= 0xdc00 || i + 1 >= size) continue;
                unsigned low = big ? (unsigned)(unsigned char)in[i] << 8 | (unsigned char)in[i+1] : (unsigned)(unsigned char)in[i+1] << 8 | (unsigned char)in[i];
                if (low < 0xdc00 || low >= 0xe000) continue;
                i += 2;
                c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
            }
        } else if (table && b >= 0x80) c = table[b - 0x80] ? table[b - 0x80] : '?', ++i;
        else c = next_char(in, size, &i);
        if (c) put_char(out, c);
    }
}

// --- headers ---

static void header_add(struct text *out, const char *bytes, size_t size, const char *charset)
{
    struct text clean = {0};
    mime_utf8(&clean, bytes, size, charset);
    for (size_t i = 0; i < clean.size; ++i) {
        char c = clean.data[i];
        if ((unsigned char)c < ' ' || c == 127) c = ' ';
        if (c == ' ' && (!out->size || out->data[out->size-1] == ' ')) continue;
        text_add(out, &c, 1);
    }
    text_free(&clean);
}
void mime_header(char *out, size_t size, const char *in, size_t length)
{
    struct text all = {0};
    const char *end = in + length, *word = NULL;
    for (const char *s = in; s < end;) {
        const char *start = s, *charset = s + 2, *mark = NULL, *close = NULL;
        if (s + 7 < end && s[0] == '=' && s[1] == '?' && (mark = memchr(charset, '?', (size_t)(end - charset))) &&
            mark + 2 < end && mark[2] == '?' && strchr("bBqQ", mark[1])) close = memmem(mark + 3, (size_t)(end - mark - 3), "?=", 2);
        if (!close) {
            ++s;
            continue;
        }
        // Spaces between two encoded words only keep the lines short.
        bool gap = word != NULL;
        for (const char *c = word; gap && c < start; ++c) gap = strchr(" \t\r\n", *c) != NULL;
        if (!gap) {
            const char *from = word ? word : in;
            header_add(&all, from, (size_t)(start - from), NULL);
        }
        char name[40];
        snprintf(name, sizeof name, "%.*s", (int)strcspn(charset, "?*"), charset);
        size_t n = (size_t)(close - mark - 3);
        char *bytes = malloc(n + 1);
        if (!bytes) break;
        memcpy(bytes, mark + 3, n);
        if ((mark[1] | 32) == 'b') n = mime_base64(bytes, n);
        else {
            for (size_t i = 0; i < n; ++i) if (bytes[i] == '_') bytes[i] = ' ';
            n = mime_quoted(bytes, n);
        }
        header_add(&all, bytes, n, name);
        free(bytes);
        word = s = close + 2;
    }
    const char *rest = word ? word : in;
    header_add(&all, rest, (size_t)(end - rest), NULL);
    while (all.size && all.data[all.size-1] == ' ') --all.size;
    size_t n = all.size < size ? all.size : size - 1;
    while (n && n < all.size && ((unsigned char)all.data[n] & 0xc0) == 0x80) --n;
    if (n) memcpy(out, all.data, n);
    out[n] = 0;
    text_free(&all);
}

bool mime_mailbox(const char *address)
{
    const char *at = strchr(address, '@');
    if (!at || at == address || !at[1]) return false;
    for (const char *c = address; *c; ++c) if ((unsigned char)*c <= ' ' || *c == 127 || strchr(",;<>()\"\\", *c)) return false;
    return true;
}
bool mime_address(const char *list, int i, char *name, size_t name_size, char *address, size_t size)
{
    while (*list) {
        const char *end = list, *open = NULL;
        bool quoted = false;
        for (; *end && (quoted || *end != ','); ++end) {
            if (*end == '"') quoted = !quoted;
            else if (*end == '<' && !quoted) open = end;
        }
        const char *from = open ? open + 1 : list;
        while (from < end && strchr(" \t\"", *from)) ++from;
        int n = 0;
        while (from + n < end && !strchr("> \t\"", from[n])) ++n;
        if (n && !i--) {
            snprintf(address, size, "%.*s", n, from);
            if (name) {
                const char *last = open ? open : list;
                while (list < last && strchr(" \t\"", *list)) ++list;
                while (last > list && strchr(" \t\"", last[-1])) --last;
                snprintf(name, name_size, "%.*s", (int)(last - list), list);
            }
            return true;
        }
        list = *end ? end + 1 : end;
    }
    return false;
}

// --- reading ---

enum { LINKS = 64, DEEP = 32 };
struct reading {
    struct text *out;
    mime_link *link;
    void *ctx;
    int links, quote, breaks;  // Breaks is how many line ends wait for more text.
    bool space, pre, item;
    struct text label;         // Of the link around this place
    char url[1024];
    bool linked;
};

static void line_end(struct reading *r, int lines)
{
    if (r->breaks < lines) r->breaks = lines;
    r->space = false;
}
static void put(struct reading *r, unsigned c)
{
    // Marks that nobody sees. Newsletters fill their preview with them.
    if (c == 0xad || c == 0x34f || c == 0x61c || (c >= 0x200b && c <= 0x200f) || (c >= 0x202a && c <= 0x202e) ||
        (c >= 0x2060 && c <= 0x206f) || c == 0xfeff || (c >= 0xfe00 && c <= 0xfe0f)) return;
    if (c == 0xa0 || c == 0x2002 || c == 0x2003 || c == 0x2009 || c == 0x202f) c = ' ';
    if (c == '\t' || c == '\r' || (c == '\n' && !r->pre)) c = ' ';
    if (c == '\n') {
        // Two in a row are a blank line. More don't add to it.
        r->breaks = r->breaks < 2 ? r->breaks + 1 : 2;
        r->space = false;
        return;
    }
    if (c < ' ' || c == 127) return;
    if (c == ' ') {
        r->space = true;
        return;
    }
    bool first = !r->out->size;
    if (r->breaks && !first) {
        for (int i = 0; i < r->breaks; ++i) text_put(r->out, "\n");
        first = true;
    } else if (r->breaks) first = true;
    if (first) {
        for (int i = 0; i < r->quote && i < 3; ++i) text_put(r->out, i + 1 < r->quote && i < 2 ? ">" : "> ");
        if (r->item) text_put(r->out, "- ");
        r->item = false;
    } else if (r->space) text_put(r->out, " ");
    r->breaks = 0;
    put_char(r->out, c);
    if (r->linked && r->label.size < 160) {
        if (r->space && r->label.size) text_put(&r->label, " ");
        put_char(&r->label, c);
    }
    r->space = false;
}

static bool web(const char *url)
{
    return !strncasecmp(url, "https://", 8) || !strncasecmp(url, "http://", 7) || !strncasecmp(url, "mailto:", 7);
}
static void link_done(struct reading *r)
{
    if (r->linked && r->link && r->links < LINKS && web(r->url)) {
        r->link(r->ctx, r->label.size ? r->label.data : "", r->url);
        ++r->links;
    }
    r->linked = false;
    text_free(&r->label);
}

static unsigned entity(const char *s, size_t size, size_t *used)
{
    static const struct { const char *name; unsigned short c; } names[] = {
        {"amp",'&'},{"lt",'<'},{"gt",'>'},{"quot",'"'},{"apos",'\''},{"nbsp",0xa0},{"copy",0xa9},{"reg",0xae},{"trade",0x2122},
        {"euro",0x20ac},{"pound",0xa3},{"cent",0xa2},{"yen",0xa5},{"sect",0xa7},{"deg",0xb0},{"plusmn",0xb1},{"times",0xd7},{"frac12",0xbd},
        {"middot",0xb7},{"bull",0x2022},{"hellip",0x2026},{"ndash",0x2013},{"mdash",0x2014},{"lsquo",0x2018},{"rsquo",0x2019},
        {"sbquo",0x201a},{"ldquo",0x201c},{"rdquo",0x201d},{"bdquo",0x201e},{"laquo",0xab},{"raquo",0xbb},{"lsaquo",0x2039},{"rsaquo",0x203a},
        {"zwnj",0x200c},{"zwj",0x200d},{"shy",0xad},{"ensp",0x2002},{"emsp",0x2003},{"thinsp",0x2009},
        {"auml",0xe4},{"ouml",0xf6},{"uuml",0xfc},{"Auml",0xc4},{"Ouml",0xd6},{"Uuml",0xdc},{"szlig",0xdf},
        {"agrave",0xe0},{"aacute",0xe1},{"acirc",0xe2},{"atilde",0xe3},{"aring",0xe5},{"aelig",0xe6},{"ccedil",0xe7},
        {"egrave",0xe8},{"eacute",0xe9},{"ecirc",0xea},{"euml",0xeb},{"igrave",0xec},{"iacute",0xed},{"icirc",0xee},{"iuml",0xef},
        {"ntilde",0xf1},{"ograve",0xf2},{"oacute",0xf3},{"ocirc",0xf4},{"otilde",0xf5},{"oslash",0xf8},
        {"ugrave",0xf9},{"uacute",0xfa},{"ucirc",0xfb},{"yacute",0xfd},{"yuml",0xff},
        {"Agrave",0xc0},{"Aacute",0xc1},{"Acirc",0xc2},{"Atilde",0xc3},{"Aring",0xc5},{"AElig",0xc6},{"Ccedil",0xc7},
        {"Egrave",0xc8},{"Eacute",0xc9},{"Ecirc",0xca},{"Euml",0xcb},{"Iacute",0xcd},{"Icirc",0xce},{"Ntilde",0xd1},
        {"Oacute",0xd3},{"Ocirc",0xd4},{"Oslash",0xd8},{"Uacute",0xda},{"iexcl",0xa1},{"iquest",0xbf},{"ordf",0xaa},{"ordm",0xba}
    };
    char name[12];
    size_t n = 1;
    while (n < size && n < sizeof name && ((s[n] | 32) >= 'a' && (s[n] | 32) <= 'z' ? true : (s[n] >= '0' && s[n] <= '9') || s[n] == '#')) ++n;
    memcpy(name, s + 1, n - 1);
    name[n - 1] = 0;
    *used = n + (n < size && s[n] == ';');
    if (*name == '#') {
        unsigned long c = strtoul((name[1] | 32) == 'x' ? name + 2 : name + 1, NULL, (name[1] | 32) == 'x' ? 16 : 10);
        if (c >= 0x80 && c < 0xa0) c = cp1252[c - 0x80];
        return c && c < 0x110000 && (c < 0xd800 || c >= 0xe000) ? (unsigned)c : 0;
    }
    for (size_t i = 0; i < sizeof names / sizeof *names; ++i) if (!strcmp(names[i].name, name)) return names[i].c;
    *used = 1;
    return '&';
}

static void put_text(struct reading *r, const char *s, size_t size)
{
    for (size_t i = 0; i < size;) {
        size_t used;
        if (s[i] == '&') put(r, entity(s + i, size - i, &used)), i += used;
        else put(r, next_char(s, size, &i));
    }
}

// The value of an attribute, without entities.
static bool attribute(const char *tag, size_t size, const char *name, char *out, size_t room)
{
    size_t want = strlen(name), i = 0;
    *out = 0;
    while (i < size) {
        while (i < size && strchr(" \t\r\n/", tag[i])) ++i;
        size_t from = i;
        while (i < size && !strchr(" \t\r\n/=", tag[i])) ++i;
        size_t length = i - from;
        while (i < size && strchr(" \t\r\n", tag[i])) ++i;
        if (i >= size || tag[i] != '=') {
            if (i == from) ++i;
            continue;
        }
        for (++i; i < size && strchr(" \t\r\n", tag[i]);) ++i;
        char quote = i < size && strchr("\"'", tag[i]) ? tag[i++] : 0;
        size_t start = i;
        while (i < size && (quote ? tag[i] != quote : !strchr(" \t\r\n", tag[i]))) ++i;
        if (length == want && !strncasecmp(tag + from, name, want)) {
            struct text value = {0};
            for (size_t k = start; k < i;) {
                size_t used = 1;
                unsigned c = tag[k] == '&' ? entity(tag + k, i - k, &used) : 0;
                if (tag[k] == '&') put_char(&value, c ? c : ' '), k += used;
                else text_add(&value, tag + k++, 1);
            }
            const char *v = value.size ? value.data : "";
            bool fits = strlen(v) < room;
            if (fits) strcpy(out, v);
            text_free(&value);
            return fits;
        }
        if (quote) ++i;
    }
    return false;
}

static bool named(const char *name, const char *list)
{
    size_t n = strlen(name);
    for (const char *at = list; n && (at = strstr(at, name)); at += n) if ((at == list || at[-1] == ' ') && (at[n] == ' ' || !at[n])) return true;
    return false;
}

static bool hidden(const char *tag, size_t size)
{
    char style[512];
    if (!attribute(tag, size, "style", style, sizeof style)) return false;
    char *to = style;
    for (const char *c = style; *c; ++c) if (*c != ' ') *to++ = (char)(*c >= 'A' && *c <= 'Z' ? *c | 32 : *c);
    *to = 0;
    return strstr(style, "display:none") || strstr(style, "visibility:hidden") || strstr(style, "mso-hide:all") ||
           strstr(style, "font-size:0;") || strstr(style, "max-height:0;") || strstr(style, "max-height:0px");
}

void mime_html(struct text *out, const char *s, size_t size, mime_link *link, void *ctx)
{
    struct reading r = { .out = out, .link = link, .ctx = ctx };
    char skipping[12] = "";  // What is inside of this isn't shown.
    int depth = 0;
    for (size_t i = 0; i < size;) {
        if (s[i] != '<') {
            const char *next = memchr(s + i, '<', size - i);
            size_t n = next ? (size_t)(next - s) - i : size - i;
            if (!*skipping) put_text(&r, s + i, n);
            i += n;
            continue;
        }
        if (i + 3 < size && !memcmp(s + i, "<!--", 4)) {
            const char *end = memmem(s + i + 4, size - i - 4, "-->", 3);
            i = end ? (size_t)(end - s) + 3 : size;
            continue;
        }
        bool closing = i + 1 < size && s[i+1] == '/';
        size_t at = i + 1 + closing, n = 0;
        char name[12];
        while (at + n < size && n < sizeof name - 1 && (((s[at+n] | 32) >= 'a' && (s[at+n] | 32) <= 'z') || (n && s[at+n] >= '0' && s[at+n] <= '9'))) {
            name[n] = (char)(s[at+n] >= 'A' && s[at+n] <= 'Z' ? s[at+n] | 32 : s[at+n]);
            ++n;
        }
        name[n] = 0;
        if (!n && !closing && (at >= size || (s[at] != '!' && s[at] != '?'))) { // Just the sign
            if (!*skipping) put(&r, '<');
            ++i;
            continue;
        }
        // The end of the tag. A quoted value may have a bracket in it.
        size_t end = at + n;
        char quote = 0;
        for (; end < size && (quote || s[end] != '>'); ++end) {
            if (quote) quote = s[end] == quote ? 0 : quote;
            else if (strchr("\"'", s[end]) && end && s[end-1] == '=') quote = s[end];
        }
        if (end >= size && quote) for (end = at + n; end < size && s[end] != '>';) ++end; // It never closed.
        const char *rest = s + at + n;
        size_t length = end - at - n;
        i = end < size ? end + 1 : size;
        bool single = named(name, "br hr img input meta link wbr area base col source track embed") || (length && rest[length-1] == '/');
        if (*skipping) {
            if (!strcmp(name, skipping) && !single) depth += closing ? -1 : 1;
            if (depth <= 0) *skipping = 0;
            continue;
        }
        if (!closing && !single && (named(name, "style script head title template svg object select textarea noscript") || hidden(rest, length))) {
            strcpy(skipping, name);
            depth = 1;
            // Their text may hold a "<" of its own.
            if (named(name, "style script")) {
                char stop[16];
                int n = snprintf(stop, sizeof stop, "</%s", name);
                while (i + (size_t)n <= size && strncasecmp(s + i, stop, (size_t)n)) ++i;
                if (i + (size_t)n > size) i = size;
            }
            continue;
        }
        if (!strcmp(name, "a")) {
            link_done(&r);
            if (!closing && attribute(rest, length, "href", r.url, sizeof r.url)) r.linked = true;
        } else if (!strcmp(name, "img")) {
            // A picture that is a link needs its name. Any other is only said to be there.
            char alt[80];
            if (r.linked && !r.label.size && attribute(rest, length, "alt", alt, sizeof alt)) put_text(&r, alt, strlen(alt));
        } else if (!strcmp(name, "br")) {
            r.breaks = r.breaks < 2 ? r.breaks + 1 : 2;
            r.space = false;
        } else if (!strcmp(name, "pre")) r.pre = !closing, line_end(&r, 1);
        else if (!strcmp(name, "blockquote")) {
            line_end(&r, 1);
            r.quote += closing ? r.quote ? -1 : 0 : r.quote < DEEP;
            // The quote begins on a line of its own, also at the very top.
        } else if (!strcmp(name, "li")) line_end(&r, 1), r.item = !closing;
        else if (named(name, "p ul ol h1 h2 h3 h4 h5 h6 table hr dl")) line_end(&r, 2);
        else if (named(name, "div tr section article header footer main nav center form address dt dd figure caption")) line_end(&r, 1);
        else if (named(name, "td th")) r.space = true;
    }
    link_done(&r);
    if (!out->data) text_put(out, "");
}

void mime_plain(struct text *out, const char *in, size_t size, mime_link *link, void *ctx)
{
    size_t start = out->size;
    int blank = 0;
    for (size_t i = 0; i < size;) {
        const char *next = memchr(in + i, '\n', size - i);
        size_t end = next ? (size_t)(next - in) : size, n = end;
        while (n > i && strchr(" \t\r", in[n-1])) --n;
        if (n == i) ++blank;
        else {
            if (out->size > start) for (int b = blank > 1 ? 1 : blank; b >= 0; --b) text_put(out, "\n");
            blank = 0;
            for (size_t k = i; k < n;) {
                unsigned c = next_char(in, n, &k);
                if (c == '\t') text_put(out, "  ");
                else if (c >= ' ' && c != 127 && c != 0x200b && c != 0xfeff) put_char(out, c == 0xa0 ? ' ' : c);
            }
        }
        i = end + 1;
    }
    if (!out->data) text_put(out, "");
    int links = 0;
    for (const char *s = out->data + start; link && links < LINKS && (s = strcasestr(s, "http"));) {
        if (!web(s)) { s += 4; continue; }
        size_t n = strcspn(s, " \n\"<>");
        int open = 0; // A bracket belongs to the address if it was opened there.
        for (size_t i = 0; i < n; ++i) open += (s[i] == '(') - (s[i] == ')');
        while (n && strchr(".,;:!?')", s[n-1])) {
            if (s[n-1] == ')' && open++ >= 0) break;
            --n;
        }
        char url[1024];
        if (n < sizeof url) {
            snprintf(url, sizeof url, "%.*s", (int)n, s);
            link(ctx, "", url);
            ++links;
        }
        s += n ? n : 4;
    }
}

// --- writing ---

static bool ascii(const char *s, size_t n)
{
    for (size_t i = 0; i < n; ++i) if ((unsigned char)s[i] >= 0x80 || (unsigned char)s[i] < ' ') return false;
    return true;
}

// Words of at most 75 characters, never cut within a letter.
static void encoded(struct text *out, const char *s)
{
    size_t n = strlen(s);
    if (ascii(s, n) && !strstr(s, "=?")) {
        text_put(out, s);
        return;
    }
    for (size_t i = 0; i < n;) {
        size_t part = n - i > 42 ? 42 : n - i;
        while (part && i + part < n && ((unsigned char)s[i+part] & 0xc0) == 0x80) --part;
        if (!part) part = 1;
        text_put(out, i ? "\r\n =?UTF-8?B?" : "=?UTF-8?B?");
        mime_encode(out, s + i, part, 0);
        text_put(out, "?=");
        i += part;
    }
}

static void person(struct text *out, const char *name, const char *address)
{
    if (!name || !*name) {
        text_put(out, address);
        return;
    }
    if (ascii(name, strlen(name))) {
        text_put(out, "\"");
        for (; *name; ++name) {
            if (strchr("\"\\", *name)) text_put(out, "\\");
            text_add(out, name, 1);
        }
        text_put(out, "\"");
    } else encoded(out, name);
    text_format(out, " <%s>", address);
}

static void one_line(char *out, size_t size, const char *in)
{
    snprintf(out, size, "%s", in ? in : "");
    for (char *c = out; *c; ++c) if ((unsigned char)*c < ' ') *c = ' '; // No header may start in the middle of one.
}

static void text_part(struct text *out, const char *type, const char *extra, const char *s)
{
    struct text lines = {0};
    for (; *s; ++s) {
        if (*s == '\n') text_put(&lines, "\r\n");
        else if (*s != '\r') text_add(&lines, s, 1);
    }
    text_format(out, "Content-Type: %s; charset=UTF-8%s\r\n", type, extra);
    // Base64 passes every server unchanged, long lines and letters included.
    text_put(out, "Content-Transfer-Encoding: base64\r\n\r\n");
    mime_encode(out, lines.size ? lines.data : "", lines.size, 76);
    text_free(&lines);
}

static bool pass_on(struct text *out, mime_take *take, void *ctx)
{
    bool good = !out->bad && take(ctx, out->data, out->size);
    out->size = 0;
    return good;
}
bool mime_write(const struct mime_mail *m, mime_take *take, void *ctx)
{
    enum { PIECE = 57 * 200 }; // Whole lines, and one TLS record once it's encoded
    struct text whole = {0}, *out = &whole;
    bool good = true;
    static const char *const days[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static const char *const months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    char line[1024], address[256], name[256], boundary[64];
    time_t when = (time_t)m->when;
    struct tm t;
    gmtime_r(&when, &t);
    text_format(out, "Date: %s, %d %s %d %02d:%02d:%02d +0000\r\n", days[t.tm_wday], t.tm_mday, months[t.tm_mon], t.tm_year + 1900, t.tm_hour, t.tm_min, t.tm_sec);
    text_put(out, "From: ");
    one_line(line, sizeof line, m->from_name);
    person(out, line, m->from);
    text_put(out, "\r\nTo: ");
    one_line(line, sizeof line, m->to);
    for (int i = 0; mime_address(line, i, name, sizeof name, address, sizeof address); ++i) {
        if (i) text_put(out, ",\r\n ");
        person(out, name, address);
    }
    one_line(line, sizeof line, m->subject);
    text_put(out, "\r\nSubject: ");
    encoded(out, line);
    text_format(out, "\r\nMessage-ID: %s\r\n", m->id);
    if (m->reply_to_id && *m->reply_to_id) {
        one_line(line, sizeof line, m->reply_to_id);
        text_format(out, "In-Reply-To: %s\r\n", line);
        one_line(line, sizeof line, m->references);
        text_format(out, "References: %s%s", line, *line ? "\r\n " : "");
        one_line(line, sizeof line, m->reply_to_id);
        text_format(out, "%s\r\n", line);
    }
    text_put(out, "MIME-Version: 1.0\r\n");
    bool parts = m->file_count || m->calendar;
    // Base64 never has a "=_" in it, so no part can hold this.
    snprintf(boundary, sizeof boundary, "=_%llx_%zx", (unsigned long long)m->when, strlen(m->text) + 1);
    if (parts) text_format(out, "Content-Type: multipart/%s; boundary=\"%s\"\r\n\r\n--%s\r\n", m->calendar && !m->file_count ? "alternative" : "mixed", boundary, boundary);
    text_part(out, "text/plain", "", m->text);
    if (m->calendar) {
        char method[40];
        snprintf(method, sizeof method, "; method=%s", m->method ? m->method : "REPLY");
        text_format(out, "--%s\r\n", boundary);
        text_part(out, "text/calendar", method, m->calendar);
    }
    for (int i = 0; i < m->file_count; ++i) {
        one_line(line, sizeof line, m->files[i].name);
        for (char *c = line; *c; ++c) if (strchr("\"\\", *c)) *c = '_';
        text_format(out, "--%s\r\nContent-Type: %s\r\nContent-Transfer-Encoding: base64\r\nContent-Disposition: attachment;\r\n filename", boundary, m->files[i].type);
        if (ascii(line, strlen(line))) text_format(out, "=\"%s\"", line);
        else {
            text_put(out, "*=UTF-8''");
            for (const unsigned char *c = (const unsigned char *)line; *c; ++c) {
                if ((*c >= '0' && *c <= '9') || ((*c | 32) >= 'a' && (*c | 32) <= 'z') || strchr("-._", *c)) text_add(out, (const char *)c, 1);
                else text_format(out, "%%%02X", *c);
            }
        }
        text_put(out, "\r\n\r\n");
        size_t size = m->files[i].size;
        for (size_t at = 0; good && at < size; at += PIECE) {
            mime_encode(out, (const char *)m->files[i].data + at, size - at > PIECE ? PIECE : size - at, 76);
            good = pass_on(out, take, ctx);
        }
    }
    if (parts) text_format(out, "--%s--\r\n", boundary);
    good = good && pass_on(out, take, ctx);
    text_free(out);
    return good;
}

static bool count(void *ctx, const char *bytes, size_t size) { (void)bytes; *(size_t *)ctx += size; return true; }
size_t mime_size(const struct mime_mail *m)
{
    size_t size = 0;
    return mime_write(m, count, &size) ? size : 0;
}
