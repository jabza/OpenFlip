#ifndef OPENFLIP_QR_WIFI_H
#define OPENFLIP_QR_WIFI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline void qr_wifi_clear(volatile char *value, size_t count)
{
    if (value) while (count--) *value++ = 0;
}

// ZXing/MECARD text, with optional enclosing quotes to force literal ASCII.
// Only an escaped double quote becomes a character in the decoded text.
static inline bool qr_wifi_text(const uint8_t *data, size_t end, size_t *pos,
                                char *out, size_t limit, bool secret)
{
    size_t n = 0;
    bool wrapped = *pos < end && data[*pos] == '"';
    bool quoted = true, visible = false;
    if (wrapped) ++*pos;
    while (*pos < end) {
        uint8_t c = data[(*pos)++];
        if (wrapped && c == '"') {
            if (*pos == end || data[(*pos)++] != ';') return false;
            return secret ? n >= 8 : visible;
        }
        if (c == ';') return !wrapped && (secret ? n >= 8 : visible);
        if (n >= limit) return false;
        if (c == '\\') {
            if (*pos == end) return false;
            c = data[(*pos)++];
            if (!c || !strchr("\\;,:\"", c)) return false;
        } else if (c == '"' || c == ':' || c == ',') return false;
        if (c < 32 || c > 126) return false;
        // Match the pinned supplicant's comment handling in probe/wifi-connect.c.
        if (secret && c == '#' && !quoted) return false;
        if (c == '"') quoted = !quoted;
        if (c != ' ') visible = true;
        out[n++] = (char)c;
    }
    return false;
}

// Parse exactly one WIFI record. The caller supplies separate fixed buffers,
// confirms the network before joining and wipes all three buffers after use.
static inline bool qr_wifi_parse(const uint8_t *data, size_t length, char name[33], char password[64])
{
    qr_wifi_clear(name, 33);
    qr_wifi_clear(password, 64);
    if (!data || !name || !password || length < 7 || length > 256 ||
        memcmp(data, "WIFI:", 5) || data[length - 1] != ';') return false;
    size_t pos = 5, end = length - 1; // Reserve the final empty field.
    bool ssid = false, phrase = false, type = false, hidden = false;
    while (pos < end) {
        if (end - pos < 3 || data[pos + 1] != ':') goto invalid;
        uint8_t key = data[pos];
        pos += 2;
        if (key == 'S' && !ssid) {
            if (!qr_wifi_text(data, end, &pos, name, 32, false)) goto invalid;
            ssid = true;
        } else if (key == 'P' && !phrase) {
            if (!qr_wifi_text(data, end, &pos, password, 63, true)) goto invalid;
            phrase = true;
        } else if (key == 'T' && !type) {
            static const char *const modes[] = {"WPA;", "WPA2;", "WPA-PSK;", "WPA2-PSK;"};
            for (size_t i = 0; i < sizeof modes / sizeof modes[0]; ++i) {
                size_t n = strlen(modes[i]);
                if (end - pos >= n && !memcmp(data + pos, modes[i], n)) {
                    pos += n;
                    type = true;
                    break;
                }
            }
            if (!type) goto invalid;
        } else if (key == 'H' && !hidden) {
            // The current RAM client only associates with broadcast networks.
            if (end - pos < 6 || memcmp(data + pos, "false;", 6)) goto invalid;
            pos += 6;
            hidden = true;
        } else goto invalid;
    }
    if (ssid && phrase && type) return true;
invalid:
    qr_wifi_clear(name, 33);
    qr_wifi_clear(password, 64);
    return false;
}

#endif
