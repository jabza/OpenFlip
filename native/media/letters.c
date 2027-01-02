// How old texts write their letters.
#include "read.h"
#include <string.h>

const unsigned short *charset_page(int number)
{
    switch (number) {
    case 1250: return fz_unicode_from_windows_1250;
    case 1251: return fz_unicode_from_windows_1251;
    case 1253: case 28597: return fz_unicode_from_iso8859_7;
    case 20866: case 21866: return fz_unicode_from_koi8u;
    default: return fz_unicode_from_windows_1252;
    }
}

const unsigned short *charset_old(const char *language) { return charset_page(!strncmp(language, "pl", 2) ? 1250 : 1252); }

enum charset charset_of(const uint8_t *head, size_t size, bool *plain)
{
    size_t zeros[2] = {0}, odd = 0;
    *plain = size > 0;
    if (size >= 2 && head[0] == 0xFF && head[1] == 0xFE) return UTF16_LE;
    if (size >= 2 && head[0] == 0xFE && head[1] == 0xFF) return UTF16_BE;
    for (size_t i = 0; i < size; ++i) {
        if (!head[i]) ++zeros[i & 1];
        else if (head[i] < ' ' && !strchr("\t\n\r\f\x1B\b", head[i])) ++odd;
    }
    // Plain English in two bytes a letter has a zero in every second one.
    if (size > 8 && zeros[1] > size * 2 / 5 && zeros[0] < size / 20) return UTF16_LE;
    if (size > 8 && zeros[0] > size * 2 / 5 && zeros[1] < size / 20) return UTF16_BE;
    *plain = size && !zeros[0] && !zeros[1] && odd * 200 <= size;
    for (size_t i = 0; i < size;) {
        size_t more = head[i] < 0x80 ? 0 : head[i] >= 0xC2 && head[i] < 0xE0 ? 1 : (head[i] & 0xF0) == 0xE0 ? 2 : head[i] >= 0xF0 && head[i] < 0xF5 ? 3 : 9;
        if (more == 9) return OLD;
        if (i + more >= size) break;      // What was read may end within a letter
        for (size_t k = 1; k <= more; ++k) if ((head[i + k] & 0xC0) != 0x80) return OLD;
        i += more + 1;
    }
    return UTF8;
}

fz_buffer *charset_read(fz_context *ctx, const uint8_t *from, size_t size, enum charset how, const unsigned short *old)
{
    fz_buffer *out = fz_new_buffer(ctx, size + size / 8 + 16);
    fz_try(ctx) {
        if (how == UTF8) fz_append_data(ctx, out, from + (size > 2 && !memcmp(from, "\xEF\xBB\xBF", 3) ? 3 : 0), size - (size > 2 && !memcmp(from, "\xEF\xBB\xBF", 3) ? 3 : 0));
        else if (how == OLD) for (size_t i = 0; i < size; ++i) fz_append_rune(ctx, out, from[i] < 0x80 ? from[i] : old[from[i]]);
        else for (size_t i = 0; i + 1 < size; i += 2) {
            int high = how == UTF16_BE, c = from[i + !high] << 8 | from[i + high];
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < size) {
                int low = from[i + 2 + !high] << 8 | from[i + 2 + high];
                if (low >= 0xDC00 && low < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + low - 0xDC00, i += 2;
            }
            if (c != 0xFEFF && (c < 0xD800 || c > 0xDFFF)) fz_append_rune(ctx, out, c);
        }
    }
    fz_catch(ctx) {
        fz_drop_buffer(ctx, out);
        fz_rethrow(ctx);
    }
    return out;
}

// --- contacts and appointments ---

static int hex(int c) { return c >= '0' && c <= '9' ? c - '0' : (c | 0x20) >= 'a' && (c | 0x20) <= 'f' ? (c | 0x20) - 'a' + 10 : -1; }

// One value as a line: signs undone, and the parts of a name or an address side by side.
static void value(fz_context *ctx, fz_buffer *out, const char *from, const char *end, bool quoted, bool parts)
{
    size_t began = out->len;
    bool folded = false;
    for (; from < end; ++from) {
        int c = (unsigned char)*from;
        if (quoted && c == '=' && from + 2 < end && hex(from[1]) >= 0 && hex(from[2]) >= 0) c = hex(from[1]) * 16 + hex(from[2]), from += 2;
        else if (c == '\\' && from + 1 < end) {
            c = (unsigned char)*++from;
            if (c == 'n' || c == 'N') c = '\n';
        } else if (parts && c == ';') {
            if (out->len == began || out->data[out->len - 1] == ' ') continue;
            fz_append_byte(ctx, out, ',');
            c = ' ';
        } else if (c == '\r' || c == '\n') { // A long value goes on in the next line, after one space
            folded = c == '\n' && !quoted;
            continue;
        } else if (folded && (c == ' ' || c == '\t')) {
            folded = false;
            continue;
        }
        folded = false;
        fz_append_byte(ctx, out, c);
    }
    while (out->len > began && strchr(", ", out->data[out->len - 1])) --out->len;
    if (out->len > began) fz_append_byte(ctx, out, '\n');
}

static void moment(fz_context *ctx, fz_buffer *out, const char *from, const char *end)
{
    for (int i = 0; i < 8; ++i) if (end - from < 8 || from[i] < '0' || from[i] > '9') return;
    fz_append_printf(ctx, out, "%c%c%c%c-%c%c-%c%c", from[0], from[1], from[2], from[3], from[4], from[5], from[6], from[7]);
    if (end - from >= 13 && from[8] == 'T') fz_append_printf(ctx, out, " %c%c:%c%c", from[9], from[10], from[11], from[12]);
    if (end - from >= 16 && from[15] == 'Z') fz_append_string(ctx, out, " UTC");
    fz_append_byte(ctx, out, '\n');
}

fz_buffer *card_read(fz_context *ctx, const fz_buffer *from)
{
    static const struct { const char *name; enum { WORDS, PARTS, MOMENT, END } what; } lines[] = {
        {"FN", WORDS}, {"ORG", PARTS}, {"TITLE", WORDS}, {"TEL", WORDS}, {"EMAIL", WORDS}, {"ADR", PARTS}, {"URL", WORDS}, {"BDAY", WORDS}, {"NOTE", WORDS},
        {"SUMMARY", WORDS}, {"DTSTART", MOMENT}, {"DTEND", MOMENT}, {"DUE", MOMENT}, {"LOCATION", WORDS}, {"DESCRIPTION", WORDS}, {"END", END}
    };
    fz_buffer *out = fz_new_buffer(ctx, 1024);
    fz_try(ctx) {
        const char *at = (const char *)from->data, *all = at + from->len;
        bool zones = false;
        size_t card = 0;                  // Where this one begins. Its name goes there
        while (at < all) {
            const char *end = at;
            bool quoted = false;
            // A line that begins with a space belongs to the one before.
            for (; end < all; ++end) {
                if (*end != '\n') continue;
                const char *last = end > at && end[-1] == '\r' ? end - 1 : end;
                if (end + 1 < all && (end[1] == ' ' || end[1] == '\t')) continue;
                if (last > at && last[-1] == '=' && quoted) continue;
                break;
            }
            const char *colon = at, *name = at;
            for (bool inside = false; colon < end && (inside || *colon != ':'); ++colon) inside ^= *colon == '"';
            const char *stop = at;
            while (stop < colon && *stop != ';') { if (*stop == '.') name = stop + 1; ++stop; }
            for (const char *c = stop; c + 9 < colon; ++c) quoted |= !fz_strncasecmp(c, "QUOTED-PRI", 10);
            if (quoted && colon < end) for (end = colon; end < all && !(*end == '\n' && end[-1] != '=' && !(end[-1] == '\r' && end[-2] == '=')); ++end) {}
            size_t length = (size_t)(stop - name);
            for (size_t i = 0; colon < end && i < sizeof lines / sizeof *lines; ++i) {
                if (length != strlen(lines[i].name) || fz_strncasecmp(name, lines[i].name, length)) continue;
                const char *what = colon + 1;
                if (lines[i].what == END) {
                    if (end - what >= 8 && !fz_strncasecmp(what, "VTIMEZONE", 8)) zones = false;
                    else if (out->len && (out->len < 2 || out->data[out->len - 2] != '\n')) fz_append_byte(ctx, out, '\n'), card = out->len;
                } else if (zones) continue;
                else if (lines[i].what == MOMENT) moment(ctx, out, what, end);
                else {
                    size_t began = out->len;
                    value(ctx, out, what, end, quoted, lines[i].what == PARTS);
                    if (strcmp(lines[i].name, "FN") && strcmp(lines[i].name, "SUMMARY")) continue;
                    // The name goes to the front.
                    size_t n = out->len - began, before = began - card;
                    if (!n || !before) continue;
                    if (out->cap - out->len < before) fz_resize_buffer(ctx, out, out->len + before);
                    memcpy(out->data + out->len, out->data + card, before);
                    memmove(out->data + card, out->data + began, n + before);
                }
            }
            if (length == 5 && !fz_strncasecmp(name, "BEGIN", 5) && end - colon > 9 && !fz_strncasecmp(colon + 1, "VTIMEZONE", 9)) zones = true;
            at = end + 1;
        }
    }
    fz_catch(ctx) {
        fz_drop_buffer(ctx, out);
        fz_rethrow(ctx);
    }
    return out;
}
