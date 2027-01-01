/* Read-only counterpart of State.decode, SlotStore.state and SlotStore.boot
 * in scripts/slot_store.py. OFSim01 is a simulator format. */
#include "slot.h"
#include <string.h>

enum { HEADER = 27, PAIR = 80, BODY = SLOT_RECORD_BYTES - 4, MIB = 1 << 20, TRIES = 2 };

/* Pair fields begin at byte 27. Avoid unaligned reads on ARM. */
static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t le64(const uint8_t *p)
{
    return le32(p) | (uint64_t)le32(p + 4) << 32;
}

static uint32_t record_crc(const uint8_t *p)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < BODY; ++i) {
        crc ^= p[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xedb88320) : 0);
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
    if (!raw || size != SLOT_RECORD_BYTES || memcmp(raw, "OFSim01", 8) ||
        record_crc(raw) != le32(raw + BODY) ||
        !zeroes(raw + HEADER + 2 * PAIR, BODY - HEADER - 2 * PAIR))
        return false;
    s->generation = le64(raw + 8);
    s->highest = le64(raw + 16);
    s->confirmed = raw[24];
    s->pending = raw[25];
    s->remaining = raw[26];
    if (!s->generation || s->confirmed > 1 || s->remaining > TRIES)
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
