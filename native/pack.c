#include "pack.h"
#include <string.h>

enum { MARK = 0xA5 };
struct head { uint8_t mark; char kind; uint16_t size, check; };
_Static_assert(sizeof(struct head) == PACK_HEAD, "head is saved as it is");

// CRC-16 of the kind, the size and the body.
static uint16_t crc(uint16_t sum, const void *data, int size)
{
    for (const uint8_t *p = data; size--; ++p) {
        sum ^= (uint16_t)(*p << 8);
        for (int i = 0; i < 8; ++i) sum = (uint16_t)(sum << 1 ^ (sum & 0x8000 ? 0x1021 : 0));
    }
    return sum;
}
static uint16_t check(const struct head *h, const void *body)
{
    return crc(crc(0xFFFF, (const uint8_t *)h + 1, 3), body, h->size);
}

int pack_put(uint8_t *file, int at, char kind, const void *body, int size)
{
    struct head h = { .mark = MARK, .kind = kind, .size = (uint16_t)size };
    h.check = check(&h, body);
    memmove(file + at + PACK_HEAD, body, (size_t)size);
    memcpy(file + at, &h, sizeof h);
    return at + PACK_HEAD + size;
}

bool pack_next(const uint8_t *file, int size, int *at, struct pack *out)
{
    // After damage, try every byte until a record fits again.
    for (; *at + PACK_HEAD <= size; ++*at) {
        struct head h;
        memcpy(&h, file + *at, sizeof h);
        const uint8_t *body = file + *at + PACK_HEAD;
        if (h.mark != MARK || h.size > PACK_BODY || h.size > size - *at - PACK_HEAD || check(&h, body) != h.check) continue;
        *out = (struct pack){ h.kind, h.size, body };
        *at += PACK_HEAD + h.size;
        return true;
    }
    return false;
}
