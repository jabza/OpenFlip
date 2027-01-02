// Writes the page of HTML that a file becomes, and reads the XML that most of them
// are made of.
#define _GNU_SOURCE
#include "read.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- one file at work ---

struct loaded { struct loaded *next; const char *name; fz_buffer *data; };

void work_begin(struct work *w, fz_context *ctx, fz_archive *parts)
{
    *w = (struct work){ .ctx = ctx, .parts = parts };
    w->pool = fz_new_pool(ctx);
    w->out = fz_new_buffer(ctx, 16384);
}

void work_forget(struct work *w)
{
    for (struct loaded *l = w->loaded; l; l = l->next) fz_drop_buffer(w->ctx, l->data);
    w->loaded = NULL;
}

void work_end(struct work *w)
{
    work_forget(w);
    fz_drop_archive(w->ctx, w->pictures);
    fz_drop_buffer(w->ctx, w->out);
    fz_drop_pool(w->ctx, w->pool);
    *w = (struct work){0};
}

void *work_new(struct work *w, size_t size)
{
    uintptr_t at = (uintptr_t)fz_pool_alloc(w->ctx, w->pool, size + 7); // Which only thinks of pointers
    return (void *)((at + 7) & ~(uintptr_t)7);
}

fz_buffer *work_part(struct work *w, const char *name)
{
    for (struct loaded *l = w->loaded; l; l = l->next) if (!strcmp(l->name, name)) return l->data;
    if (!fz_has_archive_entry(w->ctx, w->parts, name)) return NULL;
    struct loaded *l = work_new(w, sizeof *l);
    l->name = fz_pool_strdup(w->ctx, w->pool, name);
    l->data = fz_read_archive_entry(w->ctx, w->parts, name);
    l->next = w->loaded;
    w->loaded = l;
    return l->data;
}

char *work_path(struct work *w, const char *from, const char *to)
{
    char path[600];
    const char *slash = strrchr(from, '/');
    if (*to == '/') snprintf(path, sizeof path, "%s", to + 1);
    else snprintf(path, sizeof path, "%.*s%s", slash ? (int)(slash + 1 - from) : 0, from, to);
    return fz_pool_strdup(w->ctx, w->pool, fz_cleanname(path));
}

// --- writing the page ---

bool page_full(const struct work *w) { return w->out->len >= PAGE_MOST; }

void page_put(struct work *w, const char *html) { fz_append_string(w->ctx, w->out, html); }

void page_rune(struct work *w, int rune)
{
    if (page_full(w)) return;
    // Word's own signs for lists are in fonts that aren't here.
    if (rune >= 0xF000 && rune <= 0xF0FF) rune = 0x2022;
    if (rune == '&') page_put(w, "&amp;");
    else if (rune == '<') page_put(w, "&lt;");
    else if (rune == '>') page_put(w, "&gt;");
    else if (rune == '"') page_put(w, "&quot;");
    else if (rune == '\t') page_put(w, "&#8195;");
    else if (rune >= ' ' && rune != 0x7F && rune != 0xFEFF && rune != 0xFFFE && rune != 0xFFFF && !(rune >= 0xD800 && rune < 0xE000) && rune < 0x110000)
        fz_append_rune(w->ctx, w->out, rune);
    else if (rune == '\n' || rune == '\r') fz_append_byte(w->ctx, w->out, ' ');
}

void page_text(struct work *w, const char *utf8, size_t size)
{
    for (const char *end = utf8 + size; utf8 < end;) {
        int rune, n = fz_chartorunen(&rune, utf8, (size_t)(end - utf8));
        utf8 += n > 0 ? n : 1;
        page_rune(w, rune);
    }
}

static const char *tag_of(enum block what)
{
    switch (what) {
    case HEADING_1: return "h1";
    case HEADING_2: return "h2";
    case HEADING_3: return "h3";
    case TABLE: return "table";
    case ROW: return "tr";
    case CELL: return "td";
    case SLIDE: case NOTE: return "div";
    default: return "p";
    }
}

bool page_inside(const struct work *w, enum block what) { return memchr(w->open, what, (size_t)w->deep); }

bool page_open(struct work *w, enum block what, const char *attributes)
{
    if (w->deep == (int)sizeof w->open || page_full(w)) return false;
    fz_append_printf(w->ctx, w->out, "<%s%s%s>", tag_of(what), attributes ? " " : "", attributes ? attributes : "");
    w->open[w->deep++] = (char)what;
    return true;
}

void page_close(struct work *w, enum block what)
{
    if (!page_inside(w, what)) return;
    for (char last = 0; last != (char)what;) {
        last = w->open[--w->deep];
        fz_append_printf(w->ctx, w->out, "</%s>", tag_of((enum block)last));
    }
}

void page_letters(struct work *w, const struct letters *how, const char *utf8, size_t size)
{
    if (!size || how->hidden || page_full(w)) return;
    const struct { bool on; const char *tag; } marks[] = {
        { how->bold, "b" }, { how->italic, "i" }, { how->under, "u" }, { how->struck, "s" }, { how->above, "sup" }, { how->below, "sub" }
    };
    enum { COUNT = sizeof marks / sizeof *marks };
    for (int i = 0; i < COUNT; ++i) if (marks[i].on) fz_append_printf(w->ctx, w->out, "<%s>", marks[i].tag);
    page_text(w, utf8, size);
    for (int i = COUNT; i--;) if (marks[i].on) fz_append_printf(w->ctx, w->out, "</%s>", marks[i].tag);
}

void page_picture(struct work *w, const char *name, float width)
{
    if (page_full(w)) return;
    page_put(w, "<img src=\"");
    for (; *name; ++name) {
        if (*name == '%') page_put(w, "%25");
        else page_rune(w, (unsigned char)*name < 0x80 ? *name : 0); // Names in an archive that is written by a program
    }
    page_put(w, "\"");
    if (width >= 1) fz_append_printf(w->ctx, w->out, " width=\"%d\"", width < 2000 ? (int)width : 2000);
    page_put(w, "/>");
}

static void roman(char *out, size_t size, int number)
{
    static const struct { int value; const char *letters; } parts[] = {
        {1000,"m"},{900,"cm"},{500,"d"},{400,"cd"},{100,"c"},{90,"xc"},{50,"l"},{40,"xl"},{10,"x"},{9,"ix"},{5,"v"},{4,"iv"},{1,"i"}
    };
    *out = 0;
    for (size_t i = 0; i < sizeof parts / sizeof *parts; ++i)
        for (; number >= parts[i].value && strlen(out) + 3 < size; number -= parts[i].value) strcat(out, parts[i].letters);
}

void list_mark(char *out, size_t size, const char *how, int number)
{
    size_t n = strlen(how);
    bool capital = (n && isupper((unsigned char)how[0])) || !strncmp(how, "upper", 5);
    if (!strcasecmp(how, "none")) *out = 0;
    else if (number < 1 || number > 3999) snprintf(out, size, "%d", number);
    else if (strcasestr(how, "roman") || !strcasecmp(how, "i")) roman(out, size, number);
    else if (strcasestr(how, "letter") || !strcasecmp(how, "a")) {
        char letter = (char)('a' + (number - 1) % 26);
        int count = (number - 1) / 26 + 1;
        if (count >= (int)size) count = (int)size - 1;
        memset(out, letter, (size_t)count);
        out[count] = 0;
    } else {
        snprintf(out, size, "%d", number);
        return;
    }
    if (capital) for (char *c = out; *c; ++c) *c = (char)toupper((unsigned char)*c);
}

// --- XML ---

struct xml xml_open(const fz_buffer *from)
{
    struct xml x = {0};
    if (from) x.at = (const char *)from->data, x.end = x.at + from->len;
    return x;
}

static bool space(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t'; }
static bool begins(const struct xml *x, const char *with)
{
    size_t n = strlen(with);
    return (size_t)(x->end - x->at) >= n && !memcmp(x->at, with, n);
}

static const char *after(const struct xml *x, const char *what)
{
    const char *found = memmem(x->at, (size_t)(x->end - x->at), what, strlen(what));
    return found ? found + strlen(what) : x->end;
}

static void named(struct xml *x, const char *from, const char *to)
{
    const char *colon = memchr(from, ':', (size_t)(to - from));
    x->name = colon ? colon + 1 : from;
    x->length = (size_t)(to - x->name);
}

bool xml_next(struct xml *x)
{
    if (x->alone) {
        x->alone = false;
        x->is = XML_END;
        return true;
    }
    while (x->at < x->end) {
        if (*x->at != '<') {
            const char *to = memchr(x->at, '<', (size_t)(x->end - x->at));
            if (!to) to = x->end;
            x->is = XML_TEXT;
            x->plain = false;
            x->name = x->at;
            x->length = (size_t)(to - x->at);
            x->at = to;
            return true;
        }
        if (begins(x, "<!--")) x->at = after(x, "-->");
        else if (begins(x, "<![CDATA[")) {
            const char *from = x->at + 9, *to = after(x, "]]>");
            x->at = to;
            if (to - from >= 3 && !memcmp(to - 3, "]]>", 3)) to -= 3;
            x->is = XML_TEXT;
            x->plain = true;
            x->name = from;
            x->length = to > from ? (size_t)(to - from) : 0;
            return true;
        } else if (begins(x, "<?")) x->at = after(x, "?>");
        else if (begins(x, "<!")) x->at = after(x, ">");
        else {
            bool end = begins(x, "</");
            const char *from = x->at + 1 + end, *to = from;
            while (to < x->end && !space(*to) && *to != '>' && *to != '/') ++to;
            named(x, from, to);
            x->more = to;
            for (char quote = 0; to < x->end && (quote || *to != '>'); ++to) {
                if (quote && *to == quote) quote = 0;
                else if (!quote && (*to == '"' || *to == '\'')) quote = *to;
            }
            x->alone = !end && to > x->more && to[-1] == '/';
            x->rest = (size_t)(to - x->more) - x->alone;
            x->at = to < x->end ? to + 1 : to;
            x->is = end ? XML_END : XML_START;
            return true;
        }
    }
    return false;
}

bool xml_is(const struct xml *x, const char *name) { return x->length == strlen(name) && !memcmp(x->name, name, x->length); }

// Takes the signs out of a text, such as &amp;.
static size_t decode(char *out, size_t size, const char *from, size_t length, bool plain)
{
    static const struct { const char *name; char is; } signs[] = { {"amp;", '&'}, {"lt;", '<'}, {"gt;", '>'}, {"quot;", '"'}, {"apos;", '\''} };
    size_t n = 0;
    for (const char *end = from + length; from < end && n + 5 < size;) {
        const char *semicolon = *from == '&' && !plain ? memchr(from, ';', (size_t)(end - from) < 12 ? (size_t)(end - from) : 12) : NULL;
        if (!semicolon) {
            out[n++] = *from++;
            continue;
        }
        if (from[1] == '#') {
            long rune = from[2] == 'x' || from[2] == 'X' ? strtol(from + 3, NULL, 16) : strtol(from + 2, NULL, 10);
            if (rune > 0 && rune < 0x110000) n += (size_t)fz_runetochar(out + n, (int)rune);
        } else for (size_t i = 0; i < sizeof signs / sizeof *signs; ++i)
            if ((size_t)(semicolon - from) == strlen(signs[i].name) && !memcmp(from + 1, signs[i].name, strlen(signs[i].name))) out[n++] = signs[i].is;
        from = semicolon + 1;
    }
    out[n] = 0;
    return n;
}

size_t xml_text(const struct xml *x, char *out, size_t size) { return decode(out, size, x->name, x->length, x->plain); }

bool xml_get(const struct xml *x, const char *name, char *out, size_t size)
{
    const char *at = x->more, *end = at + x->rest;
    size_t length = strlen(name);
    bool whole = strchr(name, ':');
    *out = 0;
    if (x->is != XML_START) return false;
    while (at < end) {
        while (at < end && space(*at)) ++at;
        const char *from = at;
        while (at < end && *at != '=' && !space(*at)) ++at;
        const char *to = at, *colon = memchr(from, ':', (size_t)(to - from));
        while (at < end && *at != '"' && *at != '\'') ++at;
        if (at >= end) return false;
        const char quote = *at++, *value = at;
        while (at < end && *at != quote) ++at;
        if (!whole && colon) from = colon + 1;
        if ((size_t)(to - from) == length && !memcmp(from, name, length)) {
            size_t n = (size_t)(at - value);
            if (size < 8) return false;
            decode(out, size, value, n, false);
            return true;
        }
        ++at;
    }
    return false;
}

int xml_number(const struct xml *x, const char *name, int otherwise)
{
    char text[24];
    if (!xml_get(x, name, text, sizeof text) || !*text) return otherwise;
    long value = strtol(text, NULL, 10);
    return value > 1000000000 ? 1000000000 : value < -1000000000 ? -1000000000 : (int)value;
}

bool xml_on(const struct xml *x)
{
    char value[12];
    return !xml_get(x, "val", value, sizeof value) || !(!strcmp(value, "0") || !strcmp(value, "false") || !strcmp(value, "off") || !strcmp(value, "none"));
}

void xml_skip(struct xml *x)
{
    if (x->is != XML_START) return;
    for (int deep = 1; deep && xml_next(x);) deep += x->is == XML_START ? 1 : x->is == XML_END ? -1 : 0;
}
