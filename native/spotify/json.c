#include "json.h"
#include <stdlib.h>
#include <string.h>

enum { DEEP = 64 };

static const char *space(const char *c) { return c + strspn(c, " \t\r\n"); }

static const char *past_text(const char *c)
{
    for (++c; *c && *c != '"'; ++c) {
        if ((unsigned char)*c < ' ') return NULL;
        if (*c != '\\') continue;
        if (!*++c || !strchr("\"\\/bfnrtu", *c)) return NULL;
        if (*c == 'u') for (int i = 0; i < 4; ++i) if (!*++c || !strchr("0123456789abcdefABCDEF", *c)) return NULL;
    }
    return *c ? c + 1 : NULL;
}

static const char *past(const char *c)
{
    char open[DEEP];
    int deep = 0;
    for (;;) {
        // A value
        c = space(c);
        if (*c == '{' || *c == '[') {
            if (deep == DEEP) return NULL;
            open[deep++] = *c;
            char end = *c == '{' ? '}' : ']';
            c = space(c + 1);
            if (*c == end) ++c, --deep;
            else if (end == ']') continue;
            else goto name;
        } else if (*c == '"') {
            if (!(c = past_text(c))) return NULL;
        } else {
            size_t n = strspn(c, "+-.0123456789abcdefghijklmnopqrstuvwxyzE");
            if (!n) return NULL;
            c += n;
        }
        // What follows it
        for (;;) {
            if (!deep) return c;
            c = space(c);
            if (*c == ',') break;
            if (*c != (open[deep-1] == '{' ? '}' : ']')) return NULL;
            ++c, --deep;
        }
        ++c;
        if (open[deep-1] == '[') continue;
name:
        c = space(c);
        if (*c != '"' || !(c = past_text(c))) return NULL;
        c = space(c);
        if (*c++ != ':') return NULL;
    }
}

bool json_good(const char *text) { return text && (text = past(text)) && !*space(text); }

const char *json_first(const char *list)
{
    if (!list || *(list = space(list)) != '[') return NULL;
    list = space(list + 1);
    return *list == ']' ? NULL : list;
}
const char *json_next(const char *element)
{
    if (!element || !(element = past(element)) || *(element = space(element)) != ',') return NULL;
    return space(element + 1);
}

static const char *member(const char *c, const char *name, size_t n)
{
    if (*(c = space(c)) != '{') return NULL;
    c = space(c + 1);
    while (*c == '"') {
        const char *end = past_text(c);
        if (!end) return NULL;
        bool found = (size_t)(end - c) == n + 2 && !strncmp(c + 1, name, n);
        c = space(end);
        if (*c != ':') return NULL;
        c = space(c + 1);
        if (found) return c;
        if (!(c = past(c)) || *(c = space(c)) != ',') return NULL;
        c = space(c + 1);
    }
    return NULL;
}

const char *json_at(const char *value, const char *path)
{
    while (value && *path) {
        size_t n = strcspn(path, "/");
        if (*path >= '0' && *path <= '9') {
            value = json_first(value);
            for (int i = atoi(path); i > 0; --i) value = json_next(value);
        } else value = member(value, path, n);
        path += n + (path[n] == '/');
    }
    return value;
}

static unsigned hex(const char *c)
{
    unsigned v = 0;
    for (int i = 0; i < 4; ++i) v = v << 4 | (unsigned)(c[i] <= '9' ? c[i] - '0' : (c[i] | 32) - 'a' + 10);
    return v;
}

bool json_text(const char *c, char *out, size_t size)
{
    size_t n = 0;
    *out = 0;
    if (!c || *(c = space(c)) != '"' || !past_text(c)) return false;
    for (++c; *c && *c != '"';) {
        char part[5] = {0};
        size_t length = 1;
        if (*c != '\\') {
            unsigned char first = (unsigned char)*c;
            length = first >= 0xF0 ? 4 : first >= 0xE0 ? 3 : first >= 0xC0 ? 2 : 1;
            for (size_t i = 0; i < length && *c; ++i) part[i] = *c++;
        } else if (c[1] == 'u') {
            unsigned code = hex(c + 2);
            c += 6;
            if (code >= 0xD800 && code < 0xDC00 && c[0] == '\\' && c[1] == 'u') {
                unsigned low = hex(c + 2);
                if (low >= 0xDC00 && low < 0xE000) code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00), c += 6;
            }
            if (code >= 0xD800 && code < 0xE000) code = 0xFFFD;
            length = code < 0x80 ? 1 : code < 0x800 ? 2 : code < 0x10000 ? 3 : 4;
            if (length == 1) part[0] = (char)code;
            else {
                for (size_t i = length; --i; code >>= 6) part[i] = (char)(0x80 | (code & 63));
                part[0] = (char)((0xF00 >> length & 0xFF) | code);
            }
        } else {
            static const char from[] = "bfnrt", to[] = "\b\f\n\r\t";
            const char *known = strchr(from, c[1]);
            part[0] = known ? to[known - from] : c[1];
            c += 2;
        }
        // A screen has one line for it.
        if (length == 1 && (unsigned char)*part < ' ') *part = ' ';
        if (n + length >= size) break;
        memcpy(out + n, part, length);
        out[n += length] = 0;
    }
    return true;
}

bool json_is(const char *c, const char *text)
{
    size_t n = strlen(text);
    if (!c) return false;
    c = space(c);
    if (*c == '"') return !strncmp(c + 1, text, n) && c[n + 1] == '"';
    return !strncmp(c, text, n) && !strchr("abcdefghijklmnopqrstuvwxyz0123456789", c[n] ? c[n] : ' ');
}

int64_t json_number(const char *c, int64_t otherwise)
{
    char *end;
    if (!c) return otherwise;
    c = space(c);
    if (*c != '-' && (*c < '0' || *c > '9')) return otherwise;
    double v = strtod(c, &end);
    return end == c || v > 9e18 || v < -9e18 ? otherwise : (int64_t)v;
}

size_t json_quote(char *out, size_t size, const char *text)
{
    size_t n = 0;
    if (size < 3) return 0;
    out[n++] = '"';
    for (; *text; ++text) {
        if (n + 4 > size) return 0;
        if ((unsigned char)*text < ' ') { out[n++] = ' '; continue; }
        if (*text == '"' || *text == '\\') out[n++] = '\\';
        out[n++] = *text;
    }
    out[n++] = '"';
    out[n] = 0;
    return n;
}
