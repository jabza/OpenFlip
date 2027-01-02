#ifndef OPENFLIP_QR_WIFI_H
#define OPENFLIP_QR_WIFI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Why a code was refused. Safe to show: it holds nothing from the code.
enum qr_wifi_reason { QR_WIFI_OK, QR_WIFI_OTHER, QR_WIFI_TYPE, QR_WIFI_HIDDEN,
                      QR_WIFI_NAME, QR_WIFI_PASSWORD };

static inline void qr_wifi_clear(volatile char *value, size_t count)
{
    if (value) while (count--) *value++ = 0;
}

static inline uint8_t qr_wifi_upper(uint8_t c)
{
    return c >= 'a' && c <= 'z' ? c - 32 : c;
}

static inline bool qr_wifi_blank(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// Ignore case. `word` is upper case.
static inline bool qr_wifi_has(const uint8_t *data, size_t size, const char *word)
{
    size_t n = strlen(word);
    for (size_t i = 0; i + n <= size; ++i) {
        size_t j = 0;
        while (j < n && qr_wifi_upper(data[i + j]) == (uint8_t)word[j]) ++j;
        if (j == n) return true;
    }
    return false;
}

// Whether a text is valid UTF-8, without the rare forms that hide one sign as
// another.
static inline bool qr_wifi_utf8(const char *text)
{
    for (const uint8_t *s = (const uint8_t *)text; *s; ) {
        int more = *s < 0x80 ? 0 : *s >= 0xc2 && *s < 0xe0 ? 1 : (*s & 0xf0) == 0xe0 ? 2 : *s >= 0xf0 && *s < 0xf5 ? 3 : -1;
        if (more < 0 || (*s == 0xe0 && s[1] < 0xa0) || (*s == 0xed && s[1] > 0x9f) ||
            (*s == 0xf0 && s[1] < 0x90) || (*s == 0xf4 && s[1] > 0x8f)) return false;
        for (++s; more; --more) if ((*s++ & 0xc0) != 0x80) return false;
    }
    return true;
}

// Decode one raw value into `out`, which holds `limit` bytes and a zero.
// Many generators leave : , " and \ unescaped, so keep what isn't an escape.
static inline bool qr_wifi_text(const uint8_t *data, size_t size, char *out, size_t limit, bool accents)
{
    size_t n = 0, i = 0;
    // Optional enclosing quotes mark literal text and aren't part of it.
    if (size >= 2 && data[0] == '"' && data[size - 1] == '"') {
        size_t slashes = 0;
        while (slashes + 2 < size && data[size - 2 - slashes] == '\\') ++slashes;
        if (slashes % 2 == 0) {
            ++i;
            --size;
        }
    }
    while (i < size) {
        uint8_t c = data[i++];
        if (c == '\\' && i < size && data[i] && strchr("\\;,:\"", data[i])) c = data[i++];
        if (n >= limit || c < 32 || c == 127 || (c > 127 && !accents)) return false;
        out[n++] = (char)c;
    }
    return qr_wifi_utf8(out);
}

// Read a WIFI record the way other phones do: fields in any order, unknown
// ones ignored, the first of each kept. Some labels add an admin password with
// no key. It is skipped and never stored. The caller supplies separate fixed
// buffers, confirms the network before joining and wipes them after use.
// The client of the RAM images joins WPA2 networks that show their name. The
// phone's Wi-Fi service also joins open and hidden ones, and names with accents.
// For those, `any` is true, and an open network has an empty password.
static inline enum qr_wifi_reason qr_wifi_read_for(bool any, const uint8_t *data, size_t length,
                                                   char name[33], char password[64])
{
    qr_wifi_clear(name, 33);
    qr_wifi_clear(password, 64);
    if (!data || !name || !password || length > 1024) return QR_WIFI_OTHER;
    size_t pos = length >= 3 && !memcmp(data, "\xef\xbb\xbf", 3) ? 3 : 0;
    while (pos < length && qr_wifi_blank(data[pos])) ++pos;
    while (length > pos && (qr_wifi_blank(data[length - 1]) || !data[length - 1])) --length;
    if (length - pos < 5 || !qr_wifi_has(data + pos, 5, "WIFI:")) return QR_WIFI_OTHER;
    pos += 5;

    bool ssid = false, phrase = false, type = false, hidden = false, open = false;
    bool good_name = false, good_phrase = false, good_type = true;
    while (pos < length) {
        size_t start = pos;
        while (pos < length && data[pos] != ';') pos += data[pos] == '\\' && pos + 1 < length ? 2 : 1;
        const uint8_t *field = data + start;
        size_t size = pos++ - start;
        while (size && qr_wifi_blank(*field)) ++field, --size;
        if (size >= 4 && qr_wifi_has(field, 4, "PH2:")) good_type = false;
        if (size < 2 || field[1] != ':') continue;
        uint8_t key = qr_wifi_upper(*field);
        field += 2;
        size -= 2;
        if (key == 'S' && !ssid) {
            ssid = true;
            good_name = qr_wifi_text(field, size, name, 32, any) && name[strspn(name, " ")];
        } else if (key == 'P' && !phrase) {
            phrase = true;
            good_phrase = qr_wifi_text(field, size, password, 63, false) && strlen(password) >= 8;
            // Match the pinned supplicant's comment handling in probe/wifi-connect.c.
            bool quoted = true;
            for (const char *c = password; *c; ++c) {
                if (*c == '"') quoted = !quoted;
                if (*c == '#' && !quoted && !any) good_phrase = false;
            }
        } else if (key == 'T' && !type) {
            // Any other WPA name may still accept this WPA2 client. A WPA3-only
            // network fails when joining, with its own message.
            type = true;
            static const char *const refused[] = {"WEP", "EAP", "ENTERPRISE"}, *const none[] = {"NOPASS", "NONE", "OPEN"};
            for (size_t i = 0; i < sizeof refused / sizeof *refused; ++i)
                if (qr_wifi_has(field, size, refused[i])) good_type = false;
            for (size_t i = 0; i < sizeof none / sizeof *none; ++i)
                if (qr_wifi_has(field, size, none[i])) open = true;
        } else if (key == 'H') {
            if (qr_wifi_has(field, size, "TRUE") || (size == 1 && *field == '1')) hidden = true;
        } else if (key == 'E') good_type = false;
    }
    enum qr_wifi_reason reason = !good_type || (open && !any) ? QR_WIFI_TYPE : hidden && !any ? QR_WIFI_HIDDEN :
                                 !good_name ? QR_WIFI_NAME : !good_phrase && !open ? QR_WIFI_PASSWORD : QR_WIFI_OK;
    if (open) qr_wifi_clear(password, 64);
    if (reason) {
        qr_wifi_clear(name, 33);
        qr_wifi_clear(password, 64);
    }
    return reason;
}

static inline enum qr_wifi_reason qr_wifi_read(const uint8_t *data, size_t length, char name[33], char password[64])
{
    return qr_wifi_read_for(false, data, length, name, password);
}

static inline bool qr_wifi_parse(const uint8_t *data, size_t length, char name[33], char password[64])
{
    return qr_wifi_read(data, length, name, password) == QR_WIFI_OK;
}

#endif
