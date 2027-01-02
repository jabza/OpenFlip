#ifndef OPENFLIP_REMOTE_KEYS_H
#define OPENFLIP_REMOTE_KEYS_H

// Only for RAM test images. "OPENFLIP_KEYS ddo" from the computer presses Down,
// Down and OK, so that a test needs nobody at the phone. The Call and Power keys
// aren't among them.
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "../keys.h"

enum { REMOTE_KEY_MS = 150, REMOTE_PAUSE_MS = 700, REMOTE_MAX = 32 };

struct remote_keys {
    char waiting[REMOTE_MAX + 1];
    int at;
    bool held;      // "h" came before this digit, and its press went out
    int64_t due;
};

// u d l r  arrows     o  centre     b  Back       < >  softkeys   e  End
// + -      volume     C O  lid closed, opened     0-9 * #
// h5       5 held     _  a pause, such as between two letters of one key
static inline enum handset_key remote_key(char c)
{
    if (c >= '0' && c <= '9') return HS_DIGIT_0 + (c - '0');
    switch (c) {
    case 'u': return HS_UP;
    case 'd': return HS_DOWN;
    case 'l': return HS_LEFT;
    case 'r': return HS_RIGHT;
    case 'o': return HS_OK;
    case 'b': return HS_BACK;
    case '<': return HS_LEFT_SOFT;
    case '>': return HS_RIGHT_SOFT;
    case 'e': return HS_END;
    case '+': return HS_VOLUME_UP;
    case '-': return HS_VOLUME_DOWN;
    case 'C': return HS_CLOSED;
    case 'O': return HS_OPENED;
    case '*': return HS_STAR;
    case '#': return HS_HASH;
    default: return HS_NONE;
    }
}

static inline bool remote_keys_take(struct remote_keys *r, const char *line, int64_t now)
{
    static const char start[] = "OPENFLIP_KEYS ";
    if (strncmp(line, start, sizeof start - 1)) return false;
    const char *keys = line + sizeof start - 1;
    size_t length = strlen(keys);
    if (!length || length > REMOTE_MAX || r->waiting[r->at]) return false;
    for (const char *p = keys; *p; p++) {
        bool digit = p[1] >= '0' && p[1] <= '9';
        if (*p == 'h' ? !digit : *p != '_' && remote_key(*p) == HS_NONE) return false;
    }
    memcpy(r->waiting, keys, length + 1);
    r->at = 0;
    r->held = false;
    r->due = now;
    return true;
}

static inline bool remote_keys_waiting(const struct remote_keys *r) { return r->waiting[r->at]; }

// The next key once its time has come.
static inline enum handset_key remote_keys_next(struct remote_keys *r, int64_t now)
{
    if (!remote_keys_waiting(r) || now < r->due) return HS_NONE;
    char c = r->waiting[r->at];
    r->due = now + REMOTE_KEY_MS;
    if (c == '_') {
        r->at++;
        r->due = now + REMOTE_PAUSE_MS;
        return HS_NONE;
    }
    if (c != 'h') {
        r->at++;
        return remote_key(c);
    }
    int digit = r->waiting[r->at + 1] - '0';
    r->held = !r->held;
    if (r->held) {
        r->due = now + KEY_HOLD_MS;
        return HS_DIGIT_0 + digit;
    }
    r->at += 2;
    return HS_HOLD_0 + digit;
}

#endif
