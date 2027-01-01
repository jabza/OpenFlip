#ifndef OPENFLIP_BOOT_SLOT_ROOT_H
#define OPENFLIP_BOOT_SLOT_ROOT_H

#include <stdbool.h>
#include <stdint.h>

/* What the loader and the signed boot image put on the kernel command line. */
struct slot_boot {
    unsigned slot;          /* 0 or 1 */
    uint64_t release;
    uint64_t trial;         /* state generation of this trial, 0 once confirmed */
    uint32_t blocks;        /* 4 KiB SquashFS blocks ahead of the hash tree */
    char hash[65], salt[65];
};

/* False for a RAM or rescue boot, which has no openflip.slot. */
bool slot_boot_parse(const char *cmdline, struct slot_boot *boot);
bool slot_boot_read(struct slot_boot *boot);

/* Early init calls this once with /dev, /proc and /sys mounted. On success
 * path names a read-only block device to mount as squashfs. Every read of it
 * is checked against the signed boot image. Returns 0 or a negative errno. */
int slot_root(char path[32]);

/* Create a device-mapper device. path receives its /dev node. -EBUSY and a
 * valid path mean that it exists already. */
int slot_map(const char *name, const char *type, const char *params, uint64_t sectors,
             bool readonly, char path[32]);

/* Device number of an internal partition at its exact TA-1168 position. */
int slot_partition(const char *name, uint64_t start, uint64_t sectors, char device[16]);

enum { SYSTEM_START = 479232, CACHE_START = 2117632 };

#endif
