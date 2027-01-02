/* Find the running slot and map its root. Linux only, no allocation. */
#define _GNU_SOURCE
#include "slot-root.h"
#include "layout.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/dm-ioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

static bool word(const char *cmdline, const char *key, char *out, size_t size)
{
    size_t length = strlen(key);
    bool found = false;
    for (const char *p = cmdline; *p; p += strcspn(p, " \n")) {
        p += strspn(p, " \n");
        if (strncmp(p, key, length)) continue;
        size_t n = strcspn(p + length, " \n");
        /* The loader appends its own words. A second copy is a mistake. */
        if (found || n >= size) return false;
        memcpy(out, p + length, n);
        out[n] = 0;
        found = true;
    }
    return found;
}

static bool decimal(const char *text, uint64_t *value)
{
    char *end;
    if (*text < '1' || *text > '9') return false;
    errno = 0;
    *value = strtoull(text, &end, 10);
    return !errno && !*end;
}

static bool hex(const char *text)
{
    return strlen(text) == 64 && strspn(text, "0123456789abcdef") == 64;
}

bool slot_boot_parse(const char *cmdline, struct slot_boot *boot)
{
    char text[160];
    uint64_t blocks;
    memset(boot, 0, sizeof *boot);
    if (!word(cmdline, "openflip.slot=", text, sizeof text) || (strcmp(text, "a") && strcmp(text, "b")))
        return false;
    boot->slot = text[0] - 'a';
    if (!word(cmdline, "openflip.release=", text, sizeof text) || !decimal(text, &boot->release))
        return false;
    if (strstr(cmdline, "openflip.trial=") &&
        (!word(cmdline, "openflip.trial=", text, sizeof text) || !decimal(text, &boot->trial)))
        return false;
    /* BLOCKS,ROOT_HASH,SALT */
    if (!word(cmdline, "openflip.root=", text, sizeof text)) return false;
    char *hash = strchr(text, ','), *salt = hash ? strchr(hash + 1, ',') : NULL;
    if (!salt) return false;
    *hash++ = *salt++ = 0;
    if (!decimal(text, &blocks) || blocks >= SLOT_ROOT_BYTES / 4096 || !hex(hash) || !hex(salt))
        return false;
    boot->blocks = (uint32_t)blocks;
    memcpy(boot->hash, hash, 65);
    memcpy(boot->salt, salt, 65);
    return true;
}

static ssize_t slurp(const char *path, char *out, size_t size)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, out, size - 1);
    close(fd);
    if (n >= 0) out[n] = 0;
    return n;
}

bool slot_boot_read(struct slot_boot *boot)
{
    char cmdline[2048];
    return slurp("/proc/cmdline", cmdline, sizeof cmdline) > 0 && slot_boot_parse(cmdline, boot);
}

static uint64_t attribute(const char *disk, const char *name)
{
    char path[320], text[32];
    snprintf(path, sizeof path, "/sys/class/block/%s/%s", disk, name);
    return slurp(path, text, sizeof text) > 0 ? strtoull(text, NULL, 10) : UINT64_MAX;
}

int slot_partition(const char *name, uint64_t start, uint64_t sectors, char device[16])
{
    DIR *dir = opendir("/sys/class/block");
    if (!dir) return -errno;
    struct dirent *item;
    int found = 0;
    char wanted[48];
    snprintf(wanted, sizeof wanted, "\nPARTNAME=%s\n", name);
    while ((item = readdir(dir))) {
        char path[320], text[512];
        snprintf(path, sizeof path, "/sys/class/block/%s/uevent", item->d_name);
        if (item->d_name[0] == '.' || slurp(path, text, sizeof text) <= 0 || !strstr(text, wanted) ||
            attribute(item->d_name, "start") != start || attribute(item->d_name, "size") != sectors)
            continue;
        snprintf(path, sizeof path, "/sys/class/block/%s/dev", item->d_name);
        if (slurp(path, text, sizeof text) <= 0) continue;
        text[strcspn(text, "\n")] = 0;
        if (strlen(text) >= 16) continue;
        memcpy(device, text, strlen(text) + 1);
        ++found;
    }
    closedir(dir);
    return found == 1 ? 0 : found ? -ENOTUNIQ : -ENODEV;
}

static void dm_header(struct dm_ioctl *io, size_t size, const char *name, unsigned flags)
{
    memset(io, 0, size);
    io->version[0] = DM_VERSION_MAJOR;
    io->data_size = (uint32_t)size;
    io->data_start = sizeof *io;
    io->flags = flags;
    snprintf(io->name, sizeof io->name, "%s", name);
}

int slot_map(const char *name, const char *type, const char *params, uint64_t sectors,
             bool readonly, char path[32])
{
    struct {
        struct dm_ioctl io;
        struct dm_target_spec target;
        char params[512];
    } request;
    _Static_assert(sizeof request == sizeof(struct dm_ioctl) + sizeof(struct dm_target_spec) + 512,
                   "no padding");
    unsigned flags = readonly ? DM_READONLY_FLAG : 0;
    if (strlen(params) >= sizeof request.params) return -EINVAL;
    int fd = open("/dev/mapper/control", O_RDWR | O_CLOEXEC);
    if (fd < 0) return -errno;
    dm_header(&request.io, sizeof request, name, 0);
    int rc = 0;
    bool exists = false, created = false;
    if (ioctl(fd, DM_DEV_CREATE, &request)) {
        rc = -errno;
        exists = rc == -EBUSY;
        dm_header(&request.io, sizeof request, name, 0);
        if (exists && ioctl(fd, DM_DEV_STATUS, &request)) rc = -errno;
    } else created = true;
    unsigned minor = minor(request.io.dev);
    if (created) {
        dm_header(&request.io, sizeof request, name, flags);
        request.io.target_count = 1;
        request.target.length = sectors;
        snprintf(request.target.target_type, sizeof request.target.target_type, "%s", type);
        snprintf(request.params, sizeof request.params, "%s", params);
        if (ioctl(fd, DM_TABLE_LOAD, &request)) rc = -errno;
        if (!rc) {
            dm_header(&request.io, sizeof request, name, 0);
            if (ioctl(fd, DM_DEV_SUSPEND, &request)) rc = -errno;   /* resume, flag clear */
        }
        if (rc) {
            dm_header(&request.io, sizeof request, name, 0);
            ioctl(fd, DM_DEV_REMOVE, &request);
        }
    }
    close(fd);
    if (!rc || exists) snprintf(path, 32, "/dev/dm-%u", minor);
    return rc;
}

int slot_root(char path[32])
{
    struct slot_boot boot;
    char device[16], params[320], lower[32];
    if (!slot_boot_read(&boot)) return -EINVAL;
    int rc;
    /* The eMMC probes asynchronously. */
    for (int i = 0; (rc = slot_partition("system", SYSTEM_START, SLOT_SYSTEM_BYTES / 512, device)) &&
                    i < 100; ++i)
        usleep(100000);
    if (rc) return rc;
    snprintf(params, sizeof params, "%s %llu", device,
             (unsigned long long)SLOT_ROOT_OFFSET(boot.slot) / 512);
    rc = slot_map(boot.slot ? "openflip-root-b" : "openflip-root-a", "linear", params,
                  SLOT_ROOT_BYTES / 512, true, lower);
    if (rc) return rc;
    /* The hash tree follows the last data block directly. A damaged trial
     * restarts at once, which leads back to the old release. A confirmed root
     * only fails the read, because restarting would never end.
     * Under memory pressure the same program pages are read again and again.
     * Each block is hashed only once per start, so these reads stay cheap. */
    snprintf(params, sizeof params, "1 %s %s 4096 4096 %u %u sha256 %s %s%s", lower, lower,
             boot.blocks, boot.blocks, boot.hash, boot.salt,
             boot.trial ? " 2 restart_on_corruption check_at_most_once" : " 1 check_at_most_once");
    return slot_map("openflip-root", "verity", params, (uint64_t)boot.blocks * 8, true, path);
}
