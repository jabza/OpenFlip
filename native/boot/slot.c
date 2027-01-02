/* C counterpart of State and SlotStore in scripts/slot_store.py. Shared by the
 * boot loader and openflip-slot, so it uses no operating system calls. */
#include "slot.h"
#include <string.h>

enum { HEADER = 27, PAIR = 80, BODY = SLOT_RECORD_BYTES - 4, MIB = 1 << 20 };

/* Pair fields begin at byte 27. Avoid unaligned reads on ARM. */
static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t le64(const uint8_t *p)
{
    return le32(p) | (uint64_t)le32(p + 4) << 32;
}

static void put(uint8_t *p, uint64_t value, unsigned bytes)
{
    while (bytes--) {
        *p++ = (uint8_t)value;
        value >>= 8;
    }
}

static uint32_t record_crc(const uint8_t *p)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < BODY; ++i) {
        crc ^= p[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320U : 0);
    }
    return ~crc;
}

static bool zeroes(const uint8_t *p, size_t length)
{
    for (size_t i = 0; i < length; ++i)
        if (p[i]) return false;
    return true;
}

static bool decode(const uint8_t *raw, size_t size, struct slot_record *s)
{
    if (!raw || size != SLOT_RECORD_BYTES || memcmp(raw, "OFSlot1", 8) ||
        record_crc(raw) != le32(raw + BODY) ||
        !zeroes(raw + HEADER + 2 * PAIR, BODY - HEADER - 2 * PAIR))
        return false;
    s->generation = le64(raw + 8);
    s->highest = le64(raw + 16);
    s->confirmed = raw[24];
    s->pending = raw[25];
    s->remaining = raw[26];
    if (!s->generation || s->confirmed > 1 || s->remaining > SLOT_TRIES)
        return false;

    for (unsigned i = 0; i < 2; ++i) {
        const uint8_t *p = raw + HEADER + i * PAIR;
        struct slot_pair *pair = &s->slots[i];
        pair->release = le64(p);
        pair->boot_bytes = le32(p + 8);
        pair->root_bytes = le32(p + 12);
        memcpy(pair->boot_sha256, p + 16, 32);
        memcpy(pair->root_sha256, p + 48, 32);
        if (!pair->release) {
            if (!zeroes(p, PAIR)) return false;
        } else if (pair->release > s->highest || pair->boot_bytes < 8 ||
                   pair->boot_bytes > 99 * MIB || pair->root_bytes < 4 ||
                   pair->root_bytes > 400 * MIB)
            return false;
    }
    uint64_t good = s->slots[s->confirmed].release;
    if (!good) return false;
    if (s->pending == SLOT_ABSENT) return !s->remaining;
    return s->pending == 1 - s->confirmed && s->slots[s->pending].release == s->highest &&
           s->highest > good;
}

enum slot_action slot_plan(const uint8_t *a, size_t a_size, const uint8_t *b, size_t b_size,
                           slot_verify verify, void *context, struct slot_record *next)
{
    if (!next) return SLOT_RECOVERY;
    *next = (struct slot_record){ .confirmed = SLOT_ABSENT, .pending = SLOT_ABSENT };
    struct slot_record first, second;
    bool one = decode(a, a_size, &first), two = decode(b, b_size, &second);
    if (!verify || (!one && !two) ||
        (one && two && first.generation == second.generation && memcmp(a, b, SLOT_RECORD_BYTES)))
        return SLOT_RECOVERY;

    struct slot_record *s = one && (!two || first.generation >= second.generation) ? &first : &second;
    if (!verify(context, s->confirmed, &s->slots[s->confirmed])) return SLOT_RECOVERY;
    enum slot_action action = SLOT_CONFIRMED;
    if (s->pending != SLOT_ABSENT) {
        if (s->generation == UINT64_MAX) return SLOT_RECOVERY;
        ++s->generation;
        if (s->remaining && verify(context, s->pending, &s->slots[s->pending])) {
            --s->remaining;
            action = SLOT_PUBLISH_ATTEMPT;
        } else {
            s->pending = SLOT_ABSENT;
            s->remaining = 0;
            action = SLOT_PUBLISH_ROLLBACK;
        }
    }
    *next = *s;
    return action;
}

static void encode(const struct slot_record *s, uint8_t raw[SLOT_RECORD_BYTES])
{
    memset(raw, 0, SLOT_RECORD_BYTES);
    memcpy(raw, "OFSlot1", 8);
    put(raw + 8, s->generation, 8);
    put(raw + 16, s->highest, 8);
    raw[24] = s->confirmed;
    raw[25] = s->pending;
    raw[26] = s->remaining;
    for (unsigned i = 0; i < 2; ++i) {
        const struct slot_pair *pair = &s->slots[i];
        uint8_t *p = raw + HEADER + i * PAIR;
        if (!pair->release) continue;
        put(p, pair->release, 8);
        put(p + 8, pair->boot_bytes, 4);
        put(p + 12, pair->root_bytes, 4);
        memcpy(p + 16, pair->boot_sha256, 32);
        memcpy(p + 48, pair->root_sha256, 32);
    }
    put(raw + BODY, record_crc(raw), 4);
}

/* One record buffer at a time. The loader has a small stack. */
bool slot_load(const struct slot_io *io, struct slot_record *out)
{
    static uint8_t raw[2][SLOT_RECORD_BYTES] __attribute__((aligned(64)));
    struct slot_record found[2];
    bool valid[2];
    for (unsigned i = 0; i < 2; ++i)
        valid[i] = io->read(io->context, i, raw[i]) && decode(raw[i], SLOT_RECORD_BYTES, &found[i]);
    if ((!valid[0] && !valid[1]) ||
        (valid[0] && valid[1] && found[0].generation == found[1].generation &&
         memcmp(raw[0], raw[1], SLOT_RECORD_BYTES)))
        return false;
    *out = found[!valid[0] || (valid[1] && found[1].generation > found[0].generation)];
    return true;
}

bool slot_publish(const struct slot_io *io, const struct slot_record *next)
{
    static uint8_t raw[SLOT_RECORD_BYTES] __attribute__((aligned(64)));
    static uint8_t check[SLOT_RECORD_BYTES] __attribute__((aligned(64)));
    struct slot_record old;
    uint64_t generation[2] = {0, 0};
    for (unsigned i = 0; i < 2; ++i)
        if (io->read(io->context, i, check) && decode(check, SLOT_RECORD_BYTES, &old))
            generation[i] = old.generation;
    encode(next, raw);
    if (next->generation <= generation[0] || next->generation <= generation[1] ||
        !decode(raw, SLOT_RECORD_BYTES, &old))
        return false;
    unsigned first = generation[1] < generation[0];
    for (unsigned i = 0; i < 2; ++i) {
        unsigned copy = first ^ i;
        if (!io->write(io->context, copy, raw) || !io->read(io->context, copy, check) ||
            memcmp(raw, check, SLOT_RECORD_BYTES))
            return false;
    }
    return true;
}

bool slot_schedule(struct slot_record *s, const struct slot_pair *pair)
{
    /* Leave room for scheduling, every attempt and the final decision. */
    if (s->pending != SLOT_ABSENT || !pair->release || pair->release <= s->highest ||
        s->generation > UINT64_MAX - SLOT_TRIES - 2)
        return false;
    s->pending = 1 - s->confirmed;
    s->slots[s->pending] = *pair;
    s->highest = pair->release;
    s->remaining = SLOT_TRIES;
    ++s->generation;
    return true;
}

bool slot_cancel(struct slot_record *s)
{
    if (s->pending == SLOT_ABSENT || s->generation == UINT64_MAX) return false;
    s->pending = SLOT_ABSENT;
    s->remaining = 0;
    ++s->generation;
    return true;
}

/* trial is the generation the loader recorded for this very boot. */
bool slot_confirm(struct slot_record *s, unsigned running, uint64_t trial)
{
    if (s->pending == SLOT_ABSENT || running != s->pending || trial != s->generation ||
        s->remaining >= SLOT_TRIES || s->generation == UINT64_MAX)
        return false;
    s->confirmed = s->pending;
    return slot_cancel(s);
}

static bool number(const char **text, uint64_t limit, uint64_t *value)
{
    const char *p = *text;
    *value = 0;
    if (*p < '0' || *p > '9' || (*p == '0' && p[1] >= '0' && p[1] <= '9')) return false;
    for (; *p >= '0' && *p <= '9'; ++p) {
        *value = *value * 10 + (uint64_t)(*p - '0');
        if (*value > limit) return false;
    }
    *text = p;
    return true;
}

uint64_t slot_release(const char *version)
{
    uint64_t major, minor, patch, candidate = 99;
    if (!version || !number(&version, 9999, &major) || *version++ != '.' ||
        !number(&version, 999, &minor) || *version++ != '.' || !number(&version, 999, &patch))
        return 0;
    if (*version) {
        if (strncmp(version, "-rc.", 4)) return 0;
        version += 4;
        if (!number(&version, 98, &candidate) || !candidate || *version) return 0;
    }
    return ((major * 1000 + minor) * 1000 + patch) * 100 + candidate;
}
