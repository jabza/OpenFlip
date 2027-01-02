#ifndef OPENFLIP_LOADER_SLOT_H
#define OPENFLIP_LOADER_SLOT_H

#include <stdbool.h>
#include <stdint.h>

struct openflip_slot {
	uint64_t offset, size;
	char cmdline[96];
};

/* Pick and charge a slot for an ordinary boot. False leaves the caller with
 * the rescue image in the boot partition. */
bool openflip_slot(struct openflip_slot *out);

#endif
