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

// Decode one raw value into `out`, which holds `limit` characters and a zero.
// Many generators leave : , " and \ unescaped, so keep what isn't an escape.
static inline bool qr_wifi_text(const uint8_t *data, size_t size, char *out, size_t limit)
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
        if (n >= limit || c < 32 || c > 126) return false;
        out[n++] = (char)c;
    }
    return true;
}

// Read a WIFI record the way other phones do: fields in any order, unknown
// ones ignored, the first of each kept. Some labels add an admin password with
// no key. It is skipped and never stored. The caller supplies separate fixed
// buffers, confirms the network before joining and wipes them after use.
static inline enum qr_wifi_reason qr_wifi_read(const uint8_t *data, size_t length,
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

    bool ssid = false, phrase = false, type = false, hidden = false;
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
            good_name = qr_wifi_text(field, size, name, 32) && name[strspn(name, " ")];
        } else if (key == 'P' && !phrase) {
            phrase = true;
            good_phrase = qr_wifi_text(field, size, password, 63) && strlen(password) >= 8;
            // Match the pinned supplicant's comment handling in probe/wifi-connect.c.
            bool quoted = true;
            for (const char *c = password; *c; ++c) {
                if (*c == '"') quoted = !quoted;
                if (*c == '#' && !quoted) good_phrase = false;
            }
        } else if (key == 'T' && !type) {
            // Any other WPA name may still accept this WPA2 client. A WPA3-only
            // network fails when joining, with its own message.
            type = true;
            static const char *const refused[] = {"WEP", "EAP", "ENTERPRISE", "NOPASS", "NONE", "OPEN"};
            for (size_t i = 0; i < sizeof refused / sizeof *refused; ++i)
                if (qr_wifi_has(field, size, refused[i])) good_type = false;
        } else if (key == 'H') {
            // The current RAM client only associates with broadcast networks.
            if (qr_wifi_has(field, size, "TRUE") || (size == 1 && *field == '1')) hidden = true;
        } else if (key == 'E') good_type = false;
    }
    enum qr_wifi_reason reason = !good_type ? QR_WIFI_TYPE : hidden ? QR_WIFI_HIDDEN :
                                 !good_name ? QR_WIFI_NAME : !good_phrase ? QR_WIFI_PASSWORD : QR_WIFI_OK;
    if (reason) {
        qr_wifi_clear(name, 33);
        qr_wifi_clear(password, 64);
    }
    return reason;
}

static inline bool qr_wifi_parse(const uint8_t *data, size_t length, char name[33], char password[64])
{
    return qr_wifi_read(data, length, name, password) == QR_WIFI_OK;
}

#endif
