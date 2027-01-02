#ifndef OPENFLIP_BOOT_SLOT_H
#define OPENFLIP_BOOT_SLOT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Record format OFSlot1. These are decoded values, never on-disk structs. */
enum { SLOT_RECORD_BYTES = 512, SLOT_ABSENT = 255, SLOT_TRIES = 2 };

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

/* The two record copies. write must be durable before it returns true. */
struct slot_io {
    bool (*read)(void *context, unsigned copy, uint8_t raw[SLOT_RECORD_BYTES]);
    bool (*write)(void *context, unsigned copy, const uint8_t raw[SLOT_RECORD_BYTES]);
    void *context;
};

/* False if neither copy is valid, or both claim one generation but differ. */
bool slot_load(const struct slot_io *io, struct slot_record *out);

/* Replace the older or damaged copy first, read it back, then the other one.
 * next must be newer than every valid copy. After a failure the previous
 * state or the whole new one can still be loaded. */
bool slot_publish(const struct slot_io *io, const struct slot_record *next);

/* Pure transitions. Each returns false and leaves *s alone if not allowed. */
bool slot_schedule(struct slot_record *s, const struct slot_pair *pair);
bool slot_cancel(struct slot_record *s);
bool slot_confirm(struct slot_record *s, unsigned running, uint64_t trial);

/* 1.2.3 is 100200399 and 1.2.3-rc.4 is 100200304. Zero if malformed. */
uint64_t slot_release(const char *version);

#endif
