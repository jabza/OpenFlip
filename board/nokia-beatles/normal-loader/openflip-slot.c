/* Slot choice for the OpenFlip lk2nd build. MIT or BSD-3-Clause, like lk2nd.
 *
 * The only eMMC writes in this loader are the two 512-byte state records in
 * the first two MiB of cache. tests/test_loader_slot.py builds this same file
 * against a disk image. docs/slot-store.md describes the records.
 */
#include <debug.h>
#include <mmc.h>
#include <partition_parser.h>
#include <platform/timer.h>
#include <pm8x41.h>
#include <pm8x41_hw.h>
#include <stdio.h>
#include <string.h>
#include <target.h>

#include "layout.h"
#include "openflip-slot.h"
#include "sha256.h"
#include "slot.h"

/* PM8916 PON watchdog. Linux takes over a running one in pm8916_wdt.c. */
#define PMIC_WD_S1_TIMER 0x854
#define PMIC_WD_S2_TIMER 0x855
#define PMIC_WD_S2_CTL 0x856
#define PMIC_WD_S2_CTL2 0x857
#define PMIC_WD_PET 0x858
#define HANDOFF_SECONDS 60

static uint64_t cache;

static bool find_partitions(void)
{
	int c = partition_get_index("cache");
	int s = partition_get_index("system");

	if (c == INVALID_PTN || s == INVALID_PTN || mmc_get_device_blocksize() != 512 ||
	    partition_get_size(c) != SLOT_CACHE_BYTES ||
	    partition_get_size(s) != SLOT_SYSTEM_BYTES)
		return false;
	cache = partition_get_offset(c);
	return cache != 0;
}

static bool record_read(void *context, unsigned copy, uint8_t *raw)
{
	/* lk2nd reports success when the data phase of a single block fails. The
	 * old contents of raw must not pass for the record then. */
	memset(raw, 0, SLOT_RECORD_BYTES);
	return copy < 2 && !mmc_read(cache + SLOT_STATE_OFFSET(copy), (uint32_t *)raw,
				     SLOT_RECORD_BYTES);
}

static bool record_write(void *context, unsigned copy, const uint8_t *raw)
{
	return copy < 2 && !mmc_write(cache + SLOT_STATE_OFFSET(copy), SLOT_RECORD_BYTES,
				      (void *)raw);
}

/* The boot image carries the dm-verity hash of its root, so checking the boot
 * image is enough here. Linux checks each root block as it is read. */
static bool boot_verify(void *context, unsigned slot, const struct slot_pair *pair)
{
	uint8_t *image = target_get_scratch_address();
	uint32_t size = (pair->boot_bytes + 511) & ~511U;
	struct sha256 hash;
	uint8_t digest[32];

	if (slot > 1 || pair->boot_bytes > SLOT_BOOT_BYTES || size > target_get_max_flash_size() ||
	    mmc_read(cache + SLOT_BOOT_OFFSET(slot), (uint32_t *)image, size))
		return false;
	sha256_init(&hash);
	sha256_update(&hash, image, pair->boot_bytes);
	sha256_final(&hash, digest);
	return !memcmp(digest, pair->boot_sha256, sizeof(digest));
}

static void arm_watchdog(void)
{
	pm8x41_reg_write(PMIC_WD_S2_CTL2, 0);
	udelay(500);
	pm8x41_reg_write(PMIC_WD_S1_TIMER, HANDOFF_SECONDS);
	pm8x41_reg_write(PMIC_WD_S2_TIMER, 1);
	pm8x41_reg_write(PMIC_WD_S2_CTL, PON_PSHOLD_HARD_RESET);
	pm8x41_reg_write(PMIC_WD_S2_CTL2, 0x80);
	pm8x41_reg_write(PMIC_WD_PET, 1);
}

bool openflip_slot(struct openflip_slot *out)
{
	static uint8_t raw[2][SLOT_RECORD_BYTES] __attribute__((aligned(64)));
	struct slot_io io = { record_read, record_write, NULL };
	struct slot_record next;
	enum slot_action action;
	unsigned slot;
	bool trial = false;

#ifdef OPENFLIP_WATCHDOG_TEST
	/* RAM test only. A start that hangs has to end in a restart by the PMIC. */
	arm_watchdog();
	for (;;)
		udelay(1000);
#endif
	if (!find_partitions()) {
		dprintf(CRITICAL, "OpenFlip: unexpected partitions\n");
		return false;
	}
	/* An unreadable copy must fail its checksum, not repeat older bytes. */
	for (slot = 0; slot < 2; slot++)
		if (!record_read(NULL, slot, raw[slot]))
			memset(raw[slot], 0, SLOT_RECORD_BYTES);
	action = slot_plan(raw[0], SLOT_RECORD_BYTES, raw[1], SLOT_RECORD_BYTES,
			   boot_verify, NULL, &next);
	if (action == SLOT_RECOVERY) {
		dprintf(CRITICAL, "OpenFlip: no usable slot\n");
		return false;
	}
	slot = next.confirmed;
	if (action != SLOT_CONFIRMED) {
		/* Without a durable attempt count, only start the confirmed slot. */
		bool saved = slot_publish(&io, &next);
		if (!saved)
			dprintf(CRITICAL, "OpenFlip: cannot save the boot attempt\n");
		trial = saved && action == SLOT_PUBLISH_ATTEMPT;
		if (trial)
			slot = next.pending;
	}
	out->offset = cache + SLOT_BOOT_OFFSET(slot);
	out->size = SLOT_BOOT_BYTES;
	snprintf(out->cmdline, sizeof(out->cmdline), " openflip.slot=%c openflip.release=%llu",
		 'a' + slot, (unsigned long long)next.slots[slot].release);
	if (trial)
		snprintf(out->cmdline + strlen(out->cmdline),
			 sizeof(out->cmdline) - strlen(out->cmdline), " openflip.trial=%llu",
			 (unsigned long long)next.generation);
	dprintf(INFO, "OpenFlip:%s\n", out->cmdline);
	arm_watchdog();
	return true;
}
