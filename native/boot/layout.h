#ifndef OPENFLIP_BOOT_LAYOUT_H
#define OPENFLIP_BOOT_LAYOUT_H

/* Byte offsets inside the existing TA-1168 system and cache partitions.
 * docs/slot-store.md explains the layout. The factory GPT stays unchanged. */
#define SLOT_MIB (1ULL << 20)
#define SLOT_SYSTEM_BYTES (800 * SLOT_MIB)
#define SLOT_CACHE_BYTES (200 * SLOT_MIB)
#define SLOT_ROOT_BYTES (400 * SLOT_MIB)
#define SLOT_ROOT_OFFSET(slot) ((uint64_t)(slot) * SLOT_ROOT_BYTES)
#define SLOT_STATE_OFFSET(copy) ((uint64_t)(copy) * SLOT_MIB)
#define SLOT_STATE_BYTES (2 * SLOT_MIB)
#define SLOT_BOOT_BYTES (99 * SLOT_MIB)
#define SLOT_BOOT_OFFSET(slot) (SLOT_STATE_BYTES + (uint64_t)(slot) * SLOT_BOOT_BYTES)

#endif
