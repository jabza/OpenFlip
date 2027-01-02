#ifndef OPENFLIP_BOOT_EARLY_H
#define OPENFLIP_BOOT_EARLY_H

/* The owner's data and how a factory reset is asked for. Shared by the early
 * start and openflip-device. See docs/boot.md. Define _GNU_SOURCE first. */
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* The factory's userdata partition of the TA-1168, in 512 byte sectors. */
#define DATA_START 2621440
#define DATA_SECTORS 5013471
#define DATA_LABEL "openflip-data"
#define DATA_DEVICE "/dev/disk/by-partlabel/userdata"    /* once udev runs */
/* ext4 uses whole 4 KiB blocks. 7 sectors at the end belong to no block, so
 * neither the file system nor mke2fs ever writes there. */
#define DATA_BLOCKS (DATA_SECTORS / 8)
#define DATA_MARK_AT ((off_t)(DATA_SECTORS - 1) * 512)
#define DATA_MARK "OPENFLIP_FACTORY_RESET 1\n"

/* One word, and only there when /var is in memory: missing, foreign, broken or reset. */
#define DATA_FAILED "/run/openflip/data-failed"

/* Write, clear (0) or only look for (-1) the mark in the last sector. It asks
 * the next start to erase the owner's data that can't be mounted. Data that
 * can be are erased by openflip-erase.service, which keeps the updater's.
 * A sector is written whole or not at all. Returns whether it was set before,
 * or a negative errno. */
static inline int data_reset_mark(const char *device, int set)
{
    _Alignas(4096) char sector[4096] = {0};    /* O_DIRECT, past the page cache of a mounted disk */
    uint64_t bytes;
    int fd = open(device, (set < 0 ? O_RDONLY : O_RDWR | O_DSYNC) | O_DIRECT | O_CLOEXEC);
    if (fd < 0) return -errno;
    int rc = 0;
    if (ioctl(fd, BLKGETSIZE64, &bytes)) rc = -errno;
    else if (bytes != (uint64_t)DATA_SECTORS * 512) rc = -ENODEV;
    else if (pread(fd, sector, 512, DATA_MARK_AT) != 512) rc = -EIO;
    else rc = !memcmp(sector, DATA_MARK, sizeof DATA_MARK);
    if (rc >= 0 && set >= 0 && rc != set) {
        memset(sector, 0, 512);
        if (set) memcpy(sector, DATA_MARK, sizeof DATA_MARK);
        if (pwrite(fd, sector, 512, DATA_MARK_AT) != 512 || fsync(fd)) rc = -EIO;
    }
    close(fd);
    return rc;
}

#endif
