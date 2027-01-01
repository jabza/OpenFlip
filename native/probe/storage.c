// TA-1168 metadata check. The optional firmware inventory needs an exact match.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#if defined(OPENFLIP_RADIO_INVENTORY) || defined(OPENFLIP_WIFI)
#include "radio-inventory.h"
#endif

struct partition {
    const char *name;
    unsigned start, sectors;
};
#include "storage-map.h"

enum { PARTITIONS = sizeof expected / sizeof expected[0] };
struct result {
    const char *status;
    unsigned long long sectors;
    unsigned found, first_bad;
#if defined(OPENFLIP_RADIO_INVENTORY) || defined(OPENFLIP_FIRMWARE_COPY) || defined(OPENFLIP_WIFI)
    char disk[32];
#endif
};

static bool attribute(int dir, const char *path, char *value, size_t size)
{
    int fd = openat(dir, path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    ssize_t n = read(fd, value, size);
    close(fd);
    if (n <= 0 || (size_t)n >= size) return false;
    if (value[n-1] == '\n') --n;
    value[n] = 0;
    return true;
}

static bool number(int dir, const char *path, unsigned long long *out)
{
    char buf[32];
    if (!attribute(dir, path, buf, sizeof buf) || !*buf ||
        buf[strspn(buf, "0123456789")]) return false;
    errno = 0;
    *out = strtoull(buf, NULL, 10);
    return !errno;
}

static bool matches(int fd, unsigned index)
{
    const struct partition *p = &expected[index-1];
    unsigned long long start, size;
    char event[1024], *save;
    if (!number(fd, "start", &start) || start != p->start ||
        !number(fd, "size", &size) || size != p->sectors ||
        !attribute(fd, "uevent", event, sizeof event)) return false;
    for (char *line = strtok_r(event, "\n", &save); line; line = strtok_r(NULL, "\n", &save))
        if (!strncmp(line, "PARTNAME=", 9)) return !strcmp(line + 9, p->name);
    return false;
}

static struct result compare(DIR *disk, const char *name)
{
    int fd = dirfd(disk);
    struct result r = {.status = "IO"};
    unsigned long long block;
    if (!number(fd, "size", &r.sectors) ||
        !number(fd, "queue/logical_block_size", &block)) return r;
    if (r.sectors != capacity || block != 512) {
        r.status = "SIZE";
        return r;
    }
    bool seen[PARTITIONS] = {0};
    size_t n = strlen(name);
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(disk);
        if (!e) {
            if (errno) return r;
            break;
        }
        if (strncmp(e->d_name, name, n) || e->d_name[n] != 'p') continue;
        int part = openat(fd, e->d_name, O_DIRECTORY | O_RDONLY | O_CLOEXEC);
        if (part < 0) return r;
        unsigned long long index;
        bool valid = number(part, "partition", &index) && index && index <= PARTITIONS &&
                     !seen[index-1];
        if (valid) {
            seen[index-1] = true;
            if (!matches(part, index) && (!r.first_bad || index < r.first_bad))
                r.first_bad = index;
        }
        close(part);
        ++r.found;
        if (!valid) { r.status = "INDEX"; return r; }
    }
    for (unsigned i = 0; i < PARTITIONS; ++i)
        if (!seen[i] && (!r.first_bad || i+1 < r.first_bad)) r.first_bad = i+1;
    r.status = r.found != PARTITIONS ? "COUNT" : r.first_bad ? "LAYOUT" : "MATCH";
    return r;
}

static struct result scan(const char *root)
{
    struct result r = {.status = "MISSING"};
    DIR *blocks = opendir(root);
    if (!blocks) return (struct result){.status = "IO"};
    int fd = dirfd(blocks);
    bool found = false;
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(blocks);
        if (!e) {
            if (errno) r.status = "IO";
            break;
        }
        const char *name = e->d_name;
        if (strncmp(name, "mmcblk", 6) || !name[6] || name[6 + strspn(name+6, "0123456789")])
            continue; // Skip boot hardware regions, RPMB and partition nodes.
        // On Beatles both controllers can report non-removable. Require the
        // internal mmc0 host as well as the card type, not a block number.
        char path[512], type[16], removable[8];
        ssize_t len = readlinkat(fd, name, path, sizeof path);
        if (len <= 0 || (size_t)len >= sizeof path) { r.status = "IO"; break; }
        path[len] = 0;
        if (!strstr(path, "/mmc_host/mmc0/")) continue;
        if (found) { r = (struct result){.status = "AMBIGUOUS"}; break; }
        found = true;
        int node = openat(fd, name, O_DIRECTORY | O_RDONLY | O_CLOEXEC);
        if (node < 0) { r.status = "IO"; break; }
        DIR *disk = fdopendir(node);
        if (!disk) { close(node); r.status = "IO"; break; }
        int d = dirfd(disk);
        if (!attribute(d, "device/type", type, sizeof type) || strcmp(type, "MMC") ||
            !attribute(d, "removable", removable, sizeof removable) || strcmp(removable, "0"))
            r.status = "TYPE";
        else {
            r = compare(disk, name);
#if defined(OPENFLIP_RADIO_INVENTORY) || defined(OPENFLIP_FIRMWARE_COPY) || defined(OPENFLIP_WIFI)
            if (strlen(name) < sizeof r.disk) memcpy(r.disk, name, strlen(name) + 1);
#endif
        }
        closedir(disk);
    }
    closedir(blocks);
    return r;
}

static void report(int fd, struct result r)
{
    dprintf(fd, "%s %llu %u %u\n", r.status, r.sectors, r.found, r.first_bad);
}

#ifdef STORAGE_TEST
int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    report(STDOUT_FILENO, scan(argv[1]));
    return 0;
}
#else
static struct result wait_for_storage(void)
{
    struct result r = scan("/sys/block");
    // Allow asynchronous MMC enumeration, with a bounded delay in early init.
    for (int i = 0; i < 15 && (!strcmp(r.status, "MISSING") || !strcmp(r.status, "COUNT")); ++i) {
        usleep(100000);
        r = scan("/sys/block");
    }
    return r;
}

#ifdef OPENFLIP_FIRMWARE_COPY
int send_firmware(const char *disk);

int copy_checked_firmware(void)
{
    struct result r = wait_for_storage();
    if (strcmp(r.status, "MATCH") || !r.disk[0]) return 1;
    return send_firmware(r.disk);
}
#endif

#ifdef OPENFLIP_WIFI
int prepare_checked_wifi(int port)
{
    struct result r = wait_for_storage();
    if (strcmp(r.status, "MATCH") || !r.disk[0]) return 1;
    struct wifi_stage stage;
    if (!wifi_prepare_firmware(r.disk, &stage)) return 0;
    // Report only the bounded status codes, never paths or file contents.
    dprintf(port, "OPENFLIP_WIFI 9 %u %u %u %u\n", stage.image_fs,
            stage.calibration_fs, stage.metadata, stage.nv_present);
    return 2;
}
#endif

void probe_storage(void)
{
    struct result r = wait_for_storage();
    // The current root is the private initramfs, before systemd and any mounts of disks.
    int fd = open("/openflip-storage", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd >= 0) {
        report(fd, r);
        close(fd);
    }
#ifdef OPENFLIP_RADIO_INVENTORY
    if (!strcmp(r.status, "MATCH") && r.disk[0]) {
        char summary[128];
        int n = radio_inventory(r.disk, summary, sizeof summary);
        if (n > 0 && (size_t)n < sizeof summary) {
            fd = open("/openflip-radio", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
            if (fd >= 0) {
                if (write(fd, summary, n) != n) unlink("/openflip-radio");
                close(fd);
            }
        }
    }
#endif
}
#endif
