#include "lock.h"
#include "app.h"
#include "home.h"
#include "platform.h"
#include "settings.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>

enum { ROUNDS = 20000, FREE_TRIES = 5, FIRST_WAIT = 30, LONGEST_WAIT = 3600 };
// Saved as is. The size and mark reject anything cut short or from elsewhere.
static struct { char mark[4]; uint8_t size, wrong, salt[16], hash[32]; } saved;
static bool loaded;
static int64_t allowed;
static char entry[PIN_MAX + 1];
static bool refused;

static uint32_t turn(uint32_t x, int n) { return x >> n | x << (32 - n); }

// SHA-256 of one message of at most 55 bytes. FIPS 180-4.
static void sha256(const uint8_t *data, int size, uint8_t out[32])
{
    static const uint32_t k[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    uint8_t block[64] = {0};
    memcpy(block, data, size);
    block[size] = 0x80;
    block[62] = (uint8_t)(size >> 5);
    block[63] = (uint8_t)(size << 3);
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
        w[i] = (uint32_t)block[4*i] << 24 | (uint32_t)block[4*i+1] << 16 | (uint32_t)block[4*i+2] << 8 | block[4*i+3];
    for (int i = 16; i < 64; ++i)
        w[i] = w[i-16] + w[i-7] + (turn(w[i-15], 7) ^ turn(w[i-15], 18) ^ w[i-15] >> 3) +
               (turn(w[i-2], 17) ^ turn(w[i-2], 19) ^ w[i-2] >> 10);
    uint32_t v[8];
    memcpy(v, h, sizeof v);
    for (int i = 0; i < 64; ++i) {
        uint32_t a = v[7] + (turn(v[4], 6) ^ turn(v[4], 11) ^ turn(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
        uint32_t b = (turn(v[0], 2) ^ turn(v[0], 13) ^ turn(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        memmove(v + 1, v, 7 * sizeof *v);
        v[4] += a;
        v[0] = a + b;
    }
    for (int i = 0; i < 32; ++i) out[i] = (uint8_t)((h[i/4] + v[i/4]) >> (24 - i%4*8));
}

static void digest(const char *pin, uint8_t out[32])
{
    uint8_t text[16 + 32] = {0};
    memcpy(text, saved.salt, 16);
    memcpy(text + 16, pin, strlen(pin));
    sha256(text, sizeof text, out);
    for (int i = 1; i < ROUNDS; ++i) {
        memcpy(text + 16, out, 32);
        sha256(text, sizeof text, out);
    }
}

static void load(void)
{
    if (loaded) return;
    loaded = true;
    if (store_load("lock", &saved, sizeof saved) != (int)sizeof saved || memcmp(saved.mark, "PIN1", 4) ||
        saved.size < PIN_MIN || saved.size > PIN_MAX) memset(&saved, 0, sizeof saved);
}

bool lock_enabled(void)
{
    load();
    return saved.size != 0;
}

bool lock_set(const char *pin)
{
    size_t n = strlen(pin);
    load();
    if (n < PIN_MIN || n > PIN_MAX || strspn(pin, "0123456789") != n) return false;
    memcpy(saved.mark, "PIN1", 4);
    random_bytes(saved.salt, sizeof saved.salt);
    saved.size = (uint8_t)n;
    saved.wrong = 0;
    digest(pin, saved.hash);
    return store_save("lock", &saved, sizeof saved);
}

void lock_clear(void)
{
    memset(&saved, 0, sizeof saved);
    loaded = true;
    allowed = 0;
    store_save("lock", "", 0);
}

static int penalty(void)
{
    if (saved.wrong < FREE_TRIES) return 0;
    int seconds = FIRST_WAIT;
    for (int i = FREE_TRIES; i < saved.wrong && seconds < LONGEST_WAIT; ++i) seconds *= 2;
    return seconds < LONGEST_WAIT ? seconds : LONGEST_WAIT;
}

int lock_wait(int64_t now)
{
    load();
    // After a restart the time of the last try is gone. Start the wait again.
    if (!allowed) allowed = now + penalty() * 1000LL;
    return allowed > now ? (int)((allowed - now + 999) / 1000) : 0;
}

enum lock_answer lock_try(const char *pin, int64_t now)
{
    if (!lock_enabled()) return LOCK_RIGHT;
    if (lock_wait(now)) return LOCK_WAIT;
    if (saved.wrong < 255) ++saved.wrong;
    store_save("lock", &saved, sizeof saved);
    uint8_t hash[32], differ = 0;
    digest(pin, hash);
    for (int i = 0; i < 32; ++i) differ |= hash[i] ^ saved.hash[i];
    if (strlen(pin) != saved.size || differ) {
        allowed = now + penalty() * 1000LL;
        return LOCK_WRONG;
    }
    saved.wrong = 0;
    store_save("lock", &saved, sizeof saved);
    return LOCK_RIGHT;
}

void lock_show(void)
{
    memset(entry, 0, sizeof entry);
    refused = false;
}

enum lock_event lock_key(enum handset_key key, int64_t now)
{
    int n = (int)strlen(entry);
    if (key == HS_LEFT_SOFT) return LOCK_EMERGENCY;
    if (lock_wait(now)) return LOCK_IGNORED;
    if (key == HS_RIGHT_SOFT || key == HS_BACK) {
        if (!n) return LOCK_IGNORED;
        entry[n - 1] = 0;
        return LOCK_DRAW;
    }
    if (key < HS_DIGIT_0 || key > HS_DIGIT_9 || n >= saved.size) return LOCK_IGNORED;
    refused = false;
    entry[n++] = (char)('0' + key - HS_DIGIT_0);
    if (n < saved.size) return LOCK_DRAW;
    enum lock_answer answer = lock_try(entry, now);
    lock_show();
    refused = answer != LOCK_RIGHT;
    return refused ? LOCK_DRAW : LOCK_OPEN;
}

void lock_draw(int64_t now)
{
    char text[40];
    int wait = lock_wait(now);
    home_clock(44, now);
    if (wait) {
        ui_icon((UI_W - 24)/2, 164, UI_M, UI_ICON_LOCK, UI_ALERT);
        if (wait >= 60) snprintf(text, sizeof text, "Try again in %d min", (wait + 59) / 60);
        else snprintf(text, sizeof text, "Try again in %d s", wait);
        ui_text(0, 200, UI_W, UI_CENTRE, UI_SMALL, UI_INK, text);
    } else {
        ui_icon((UI_W - 24)/2, 156, UI_M, UI_ICON_LOCK, refused ? UI_ALERT : UI_ACCENT);
        ui_dots(192, (int)strlen(entry), saved.size);
        ui_text(0, 220, UI_W, UI_CENTRE, UI_SMALL, refused ? UI_ALERT : UI_INK, refused ? "Wrong PIN" : "Enter PIN");
    }
    if (setting(SET_lock_notices)) home_alerts(UI_BOTTOM);
    ui_keys("Emergency", NULL, *entry ? "Delete" : NULL);
}

int64_t lock_next(int64_t now)
{
    int wait = lock_wait(now);
    return wait ? now + (wait > 60 ? 10000 : 1000) : APP_IDLE;
}
