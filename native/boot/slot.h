#ifndef OPENFLIP_BOOT_SLOT_H
#define OPENFLIP_BOOT_SLOT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Host model OFSim01. These are decoded values, never on-disk structs. */
enum { SLOT_RECORD_BYTES = 512, SLOT_ABSENT = 255 };

struct slot_pair {
    uint64_t release;
    uint32_t boot_bytes, root_bytes;
    uint8_t boot_sha256[32], root_sha256[32];
};

struct slot_record {
    uint64_t generation, highest;
    uint8_t confirmed, pending, remaining;
    struct slot_pair slots[2];
};

enum slot_action {
    SLOT_RECOVERY,
    SLOT_CONFIRMED,
    SLOT_PUBLISH_ATTEMPT,
    SLOT_PUBLISH_ROLLBACK,
};

/* The caller must authenticate the release and verify both payloads. */
typedef bool (*slot_verify)(void *context, unsigned index, const struct slot_pair *pair);

/* Read-only plan. A PUBLISH result requires a durable, verified update of
 * both records before any handoff. Only PUBLISH_ATTEMPT targets next->pending.
 * The returned struct has native alignment and must never be written as-is. */
enum slot_action slot_plan(const uint8_t *a, size_t a_size, const uint8_t *b, size_t b_size,
                           slot_verify verify, void *context, struct slot_record *next);

#endif
