// Opt-in TA-1168 inventory or Wi-Fi staging for the early RAM environment.
#define _GNU_SOURCE
#include "radio-inventory.h"
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/major.h>
#include <linux/magic.h>
#include <sched.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#ifdef OPENFLIP_WIFI
#include <sys/mman.h>
#endif
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>

#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "This diagnostic reads little-endian metadata"
#endif

enum { MAX_PHDRS = 100 };
struct coverage {
    unsigned status, need, found;
#ifdef OPENFLIP_WIFI
    uint32_t split_bytes[MAX_PHDRS];
#endif
};
struct result {
    unsigned modem_fs, persist_fs, mba;
    struct coverage modem, wcnss;
    unsigned nv;
#ifdef OPENFLIP_WIFI
    struct wifi_files *wifi;
#endif
};

static const struct result skipped = {
    .modem_fs = RADIO_ISOLATION, .persist_fs = RADIO_ISOLATION,
    .modem.status = MDT_SKIPPED, .wcnss.status = MDT_SKIPPED
};

struct volume { unsigned index, start, sectors; };
static const struct volume modem = {22, 131072, 172032};
static const struct volume persist = {29, 413696, 65536};

static bool is_disk(const char *name)
{
    if (!name || strncmp(name, "mmcblk", 6)) return false;
    size_t n = strspn(name + 6, "0123456789");
    return n && n <= 3 && !name[6+n] && (n == 1 || name[6] != '0');
}

static bool attr(int dir, const char *name, const char *value)
{
    char buf[64];
    int fd = openat(dir, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    ssize_t len = read(fd, buf, sizeof buf);
    close(fd);
    return len == (ssize_t)strlen(value) + 1 && buf[len-1] == '\n' &&
           !memcmp(buf, value, (size_t)len - 1);
}

static bool number(int dir, const char *name, unsigned n)
{
    char value[16];
    snprintf(value, sizeof value, "%u", n);
    return attr(dir, name, value);
}

static bool is_internal(int sys, const char *link)
{
    return strstr(link, "/mmc_host/mmc0/") && attr(sys, "device/type", "MMC") &&
           attr(sys, "removable", "0") && attr(sys, "size", "7634944") &&
           attr(sys, "queue/logical_block_size", "512");
}

static bool matches_partition(int part, const struct volume *v, const struct stat *st)
{
    // 6.18 reserves eight minors for each eMMC disk. Partitions 22 and
    // 29 therefore use dynamic BLOCK_EXT_MAJOR numbers. Match the full
    // device ID under this exact MMC parent, both before and after open.
    unsigned kind = major(st->st_rdev);
    if (!S_ISBLK(st->st_mode) || (kind != MMC_BLOCK_MAJOR && kind != BLOCK_EXT_MAJOR))
        return false;
    char device[32];
    snprintf(device, sizeof device, "%u:%u", major(st->st_rdev), minor(st->st_rdev));
    return attr(part, "dev", device) && number(part, "partition", v->index) &&
           number(part, "start", v->start) && number(part, "size", v->sectors);
}

// Resolve only the two hard-coded indices under the previously matched disk.
// Check the node both before and after opening and mount through the held fd.
static int open_partition(int sys, const char *disk, const struct volume *v)
{
    char node[64];
    snprintf(node, sizeof node, "/dev/%sp%u", disk, v->index);
    int part = openat(sys, node + 5, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (part < 0) return -1;
    struct stat st;
    int fd = -1;
    if (!lstat(node, &st) && matches_partition(part, v, &st))
        fd = open(node, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    uint64_t bytes;
    if (fd >= 0 && (fstat(fd, &st) || !matches_partition(part, v, &st) ||
                    ioctl(fd, BLKGETSIZE64, &bytes) || bytes != (uint64_t)v->sectors * 512)) {
        close(fd);
        fd = -1;
    }
    close(part);
    return fd;
}

static bool read_at(int fd, off_t pos, void *data, size_t size)
{
    return pread(fd, data, size, pos) == (ssize_t)size;
}

// Read individual filesystem fields only. Skip volume identifiers and labels.
static bool clean_ext4(int fd)
{
    uint16_t magic, state;
    uint32_t features, journal_dev;
    return read_at(fd, 1024 + 0x38, &magic, 2) && magic == EXT4_SUPER_MAGIC &&
           read_at(fd, 1024 + 0x3a, &state, 2) && state == 1 &&
           read_at(fd, 1024 + 0x60, &features, 4) && !(features & 0x0c) &&
           read_at(fd, 1024 + 0xe4, &journal_dev, 4) && !journal_dev;
}

static bool clean_vfat(int fd)
{
    uint16_t signature, sector, reserved, fat16, total16;
    uint32_t total, entry = 0;
    uint8_t state;
    if (!read_at(fd, 510, &signature, 2) || signature != 0xaa55 ||
        !read_at(fd, 11, &sector, 2) || sector != 512 ||
        !read_at(fd, 14, &reserved, 2) || !reserved ||
        !read_at(fd, 19, &total16, 2) || !read_at(fd, 22, &fat16, 2)) return false;
    if (total16) total = total16;
    else if (!read_at(fd, 32, &total, 4)) return false;
    if (total <= reserved || total > modem.sectors) return false;
    // Check both Linux's boot sector dirty bit and FAT entry 1's
    // shutdown and I/O error flags. Only FAT16 and FAT32 are expected.
    unsigned width = fat16 ? 2 : 4;
    unsigned mask = fat16 ? 0xc000 : 0x0c000000;
    return read_at(fd, fat16 ? 37 : 65, &state, 1) && !(state & 1) &&
           read_at(fd, (off_t)reserved * sector + width, &entry, width) &&
           (entry & mask) == mask;
}

// Zero means absent or empty. All names here are fixed single components.
// Inventory mode never opens the NV file, an MBA image or a split payload.
static off_t length_at(int dir, const char *name)
{
    struct stat st;
    if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW)) return errno == ENOENT ? 0 : -1;
    return S_ISREG(st.st_mode) ? st.st_size : -1;
}

static int subdir(int parent, const char *name)
{
    return openat(parent, name, O_DIRECTORY | O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
}

static const char nv_name[] = "WCNSS_qcom_wlan_nv.bin";

#ifdef OPENFLIP_WIFI
// The child reads only fixed names and ELF-selected WCNSS indices into a
// bounded anonymous mapping. No firmware path appears until both private
// mounts have been removed and the child has reported complete success.
enum { WIFI_MDT = MAX_PHDRS, WIFI_NV, WIFI_FILES };
struct wifi_files {
    struct wifi_stage stage;
    size_t used, size[WIFI_FILES];
    unsigned char bytes[16 * 1024 * 1024];
};

static const char *wifi_name(unsigned index, char buf[24])
{
    if (index == WIFI_NV) return nv_name;
    if (index == WIFI_MDT) return "wcnss.mdt";
    snprintf(buf, 24, "wcnss.b%02u", index);
    return buf;
}

static bool collect(struct wifi_files *files, int dir, unsigned index, off_t length)
{
    if (length <= 0 || (uint64_t)length > sizeof files->bytes - files->used ||
        (index == WIFI_NV && (length <= 4 || length > 1024 * 1024))) return false;
    char buf[24];
    int fd = openat(dir, wifi_name(index, buf), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat st;
    bool ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size == length &&
              read_at(fd, 0, files->bytes + files->used, length);
    close(fd);
    if (ok) {
        files->size[index] = length;
        files->used += length;
    }
    return ok;
}
#endif

// Examine only the ELF32 header and its bounded program-header table.
// PT_LOAD entries use the *original* program index for their .bNN names.
static int coverage(int dir, int fd, const char *base, off_t length, struct coverage *out)
{
    Elf32_Ehdr hdr;
    Elf32_Phdr entries[MAX_PHDRS];
    out->status = MDT_INVALID;
    if (!read_at(fd, 0, &hdr, sizeof hdr) || memcmp(hdr.e_ident, ELFMAG, SELFMAG) ||
        hdr.e_ident[EI_CLASS] != ELFCLASS32 || hdr.e_ident[EI_DATA] != ELFDATA2LSB ||
        hdr.e_ehsize != sizeof hdr || hdr.e_phoff != sizeof hdr ||
        hdr.e_phentsize != sizeof(Elf32_Phdr) || !hdr.e_phnum || hdr.e_phnum > MAX_PHDRS)
        return 0;
    size_t bytes = hdr.e_phnum * sizeof(Elf32_Phdr);
    if (length < (off_t)(sizeof hdr + bytes) || !read_at(fd, sizeof hdr, entries, bytes)) return 0;
    bool split = false;
    for (unsigned i = 0; i < hdr.e_phnum; ++i) {
        const Elf32_Phdr *p = &entries[i];
        if (p->p_filesz && (uint64_t)p->p_offset + p->p_filesz > (uint64_t)length)
            split = true;
    }
    unsigned need = 0, found = 0;
#ifdef OPENFLIP_WIFI
    // Match Linux 6.18 qcom_mdt_read_metadata(). A packed signature can
    // immediately follow the header even if its original offset is larger.
    uint32_t header_size = entries[0].p_filesz;
    if (hdr.e_phnum < 2 || entries[0].p_type == PT_LOAD ||
        header_size < sizeof hdr + bytes || header_size > (uint64_t)length) return 0;
    unsigned hash = 0;
    for (unsigned i = 1; i < hdr.e_phnum; i++) {
        const Elf32_Phdr *p = &entries[i];
        if ((p->p_flags & (7u << 24)) != (2u << 24)) continue;
        if (hash || !p->p_filesz || p->p_offset > UINT32_MAX - p->p_filesz) return 0;
        hash = i;
        if ((uint64_t)header_size + p->p_filesz != (uint64_t)length &&
            (uint64_t)p->p_offset + p->p_filesz > (uint64_t)length)
            out->split_bytes[i] = p->p_filesz;
    }
    if (!hash) return 0;
#endif
    for (unsigned i = 0; i < hdr.e_phnum; ++i) {
        const Elf32_Phdr *p = &entries[i];
        if (p->p_type != PT_LOAD || !p->p_filesz ||
            (p->p_flags & (7u << 24)) == (2u << 24)) continue;
        if (p->p_filesz > p->p_memsz || p->p_filesz > modem.sectors * 512u ||
            p->p_offset > UINT32_MAX - p->p_filesz) return 0;
        ++need;
        if (!split) {
            if (p->p_offset < sizeof hdr + bytes) return 0;
            ++found;
        } else {
            char name[24];
            snprintf(name, sizeof name, "%s.b%02u", base, i);
            off_t size = length_at(dir, name);
            if (size < 0) return -1;
            if (size == (off_t)p->p_filesz) ++found;
#ifdef OPENFLIP_WIFI
            out->split_bytes[i] = p->p_filesz;
#endif
        }
    }
    if (need) {
        out->status = found == need ? MDT_COVERED : MDT_INCOMPLETE;
        out->need = need;
        out->found = found;
    }
    return 0;
}

static int family(int dir, const char *base, struct coverage *out)
{
    char name[24];
    snprintf(name, sizeof name, "%s.mdt", base);
    off_t size = length_at(dir, name);
    if (size < 0) return -1;
    if (!size) return 0;
    if (out->status != MDT_ABSENT) return -1; // Reject ambiguous firmware roots.
    int fd = openat(dir, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return -1;
    int ret = coverage(dir, fd, base, size, out);
    close(fd);
    return ret;
}

static int images(int dir, struct result *r)
{
#ifdef OPENFLIP_WIFI
    if (family(dir, "wcnss", &r->wcnss)) return -1;
    if (r->wcnss.status == MDT_ABSENT || r->wifi->size[WIFI_MDT]) return 0;
    if (r->wcnss.status != MDT_COVERED) return -1;
    for (unsigned i = 0; i < MAX_PHDRS; i++) {
        uint32_t bytes = r->wcnss.split_bytes[i];
        if (bytes && !collect(r->wifi, dir, i, bytes)) return -1;
    }
    return collect(r->wifi, dir, WIFI_MDT, length_at(dir, "wcnss.mdt")) ? 0 : -1;
#else
    off_t mbn = length_at(dir, "mba.mbn"), b00 = length_at(dir, "mba.b00");
    if (mbn < 0 || b00 < 0) return -1;
    r->mba |= (mbn > 0) | ((b00 > 0) << 1);
    if (family(dir, "modem", &r->modem)) return -1;
    return family(dir, "wcnss", &r->wcnss);
#endif
}

static int inspect_modem(int root, struct result *r)
{
    r->modem.status = r->wcnss.status = MDT_ABSENT;
    if (images(root, r)) return -1;
    int image = subdir(root, "image");
    if (image < 0) return errno == ENOENT ? 0 : -1;
    int ret = images(image, r);
    close(image);
    return ret;
}

static int inspect_persist(int root, struct result *r)
{
    off_t size = length_at(root, nv_name);
    if (size < 0) return -1;
    int wlan = subdir(root, "wlan");
    if (wlan < 0 && errno != ENOENT) return -1;
    if (wlan >= 0) {
        int prima = subdir(wlan, "prima");
        int error = errno;
        close(wlan);
        if (prima < 0 && error != ENOENT) return -1;
        if (prima >= 0) {
            off_t nested = length_at(prima, nv_name);
#ifdef OPENFLIP_WIFI
            if (!size && nested > 0 && !collect(r->wifi, prima, WIFI_NV, nested)) nested = -1;
#endif
            close(prima);
            if (nested < 0 || (size && nested)) return -1;
            size += nested;
        }
    }
    r->nv = size > 0;
#ifdef OPENFLIP_WIFI
    if (!r->nv || (!r->wifi->size[WIFI_NV] && !collect(r->wifi, root, WIFI_NV, size))) return -1;
#endif
    return 0;
}

static unsigned scan_volume(int sys, const char *disk, const struct volume *v, char *target,
                            struct result *r)
{
    int fd = open_partition(sys, disk, v);
    if (fd < 0) return RADIO_DEVICE;
    bool fat = v == &modem;
    unsigned status = RADIO_UNCLEAN;
    if (fat ? clean_vfat(fd) : clean_ext4(fd)) {
        char source[32];
        snprintf(source, sizeof source, "/proc/self/fd/%d", fd);
        unsigned long flags = MS_NODEV | MS_NOEXEC | MS_RDONLY | MS_NOSUID;
        status = RADIO_MOUNT;
        if (!mount(source, target, fat ? "vfat" : "ext4", flags, fat ? NULL : "noload")) {
            int root = open(target, O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
            struct stat a, b;
            struct statfs fs;
            struct statvfs vf;
            unsigned long required = ST_RDONLY | ST_NODEV | ST_NOEXEC | ST_NOSUID;
            if (root >= 0 && !fstat(fd, &a) && !fstat(root, &b) && a.st_rdev == b.st_dev &&
                !fstatfs(root, &fs) && fs.f_type == (fat ? MSDOS_SUPER_MAGIC : EXT4_SUPER_MAGIC) &&
                !fstatvfs(root, &vf) && (vf.f_flag & required) == required)
                status = (fat ? inspect_modem(root, r) : inspect_persist(root, r)) ?
                         RADIO_METADATA : RADIO_OK;
            if (root >= 0) close(root);
            if (umount2(target, UMOUNT_NOFOLLOW)) {
                umount2(target, MNT_DETACH | UMOUNT_NOFOLLOW);
                status = RADIO_CLEANUP;
            }
        }
    }
    close(fd);
    return status;
}

static void inventory(const char *disk, struct result *r)
{
    char path[64], link[512], target[] = "/openflip-radio-XXXXXX";
    struct statfs fs;
    // Private mount namespace dies with this child, including on early exit.
    if (statfs("/", &fs) || ((unsigned)fs.f_type != RAMFS_MAGIC && fs.f_type != TMPFS_MAGIC) ||
        unshare(CLONE_NEWNS) || mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)) return;
    snprintf(path, sizeof path, "/sys/block/%s", disk);
    ssize_t len = readlink(path, link, sizeof link);
    r->modem_fs = r->persist_fs = RADIO_DEVICE;
    if (len <= 0 || len >= (ssize_t)sizeof link) return;
    link[len] = 0;
    int sys = open(path, O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    if (sys < 0) return;
    if (is_internal(sys, link)) {
        r->modem_fs = r->persist_fs = RADIO_ISOLATION;
        if (mkdtemp(target)) {
            r->modem_fs = scan_volume(sys, disk, &modem, target, r);
#ifdef OPENFLIP_WIFI
            if (r->modem_fs == RADIO_OK && r->wcnss.status == MDT_COVERED)
#else
            if (r->modem_fs != RADIO_CLEANUP)
#endif
                r->persist_fs = scan_volume(sys, disk, &persist, target, r);
            if (rmdir(target)) r->modem_fs = r->persist_fs = RADIO_CLEANUP;
        }
    }
    close(sys);
}

#ifdef OPENFLIP_WIFI
static int publish_wifi(int directory, const struct wifi_files *files)
{
    if (!files->size[WIFI_MDT] || !files->size[WIFI_NV] ||
        mkdirat(directory, "wlan", 0700)) return -1;
    int wlan = subdir(directory, "wlan");
    bool created = wlan >= 0 && !mkdirat(wlan, "prima", 0700);
    int prima = created ? subdir(wlan, "prima") : -1;
    size_t offset = 0;
    char buf[24];
    unsigned i = 0;
    if (prima >= 0) {
        for (; i < WIFI_FILES; i++) {
            size_t size = files->size[i];
            if (!size) continue;
            int dest = i == WIFI_NV ? prima : directory;
            const char *name = wifi_name(i, buf);
            int fd = openat(dest, name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
            if (fd < 0) break;
            ssize_t written = write(fd, files->bytes + offset, size);
            if (close(fd) || written != (ssize_t)size) {
                unlinkat(dest, name, 0);
                break;
            }
            offset += size;
        }
        close(prima);
    }
    bool complete = i == WIFI_FILES;
    // Remove only entries we created. Preserve panel firmware and any
    // conflicting entries, including in the event of a short RAM write.
    if (!complete) {
        for (unsigned j = 0; j < i; j++)
            if (files->size[j]) unlinkat(directory, wifi_name(j, buf), 0);
        if (created) unlinkat(wlan, "prima", AT_REMOVEDIR);
        unlinkat(directory, "wlan", AT_REMOVEDIR);
    }
    if (wlan >= 0) close(wlan);
    return complete ? 0 : -1;
}

int wifi_prepare_firmware(const char *disk, struct wifi_stage *stage)
{
    *stage = (struct wifi_stage){RADIO_ISOLATION, RADIO_ISOLATION, MDT_SKIPPED, 0};
    if (!is_disk(disk)) return -1;
    struct wifi_files *files = mmap(NULL, sizeof *files, PROT_READ | PROT_WRITE,
                                    MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (files == MAP_FAILED) return -1;
    int result = -1;
    pid_t child = fork();
    if (!child) {
        alarm(15);
        struct result r = skipped;
        r.wifi = files;
        inventory(disk, &r);
        files->stage = (struct wifi_stage){r.modem_fs, r.persist_fs, r.wcnss.status, r.nv};
        _exit(r.modem_fs == RADIO_OK && r.persist_fs == RADIO_OK &&
              r.wcnss.status == MDT_COVERED && r.nv ? 0 : 1);
    }
    if (child > 0) {
        int status;
        pid_t done;
        do done = waitpid(child, &status, 0); while (done < 0 && errno == EINTR);
        if (done == child && WIFEXITED(status)) *stage = files->stage;
        if (done == child && WIFEXITED(status) && !WEXITSTATUS(status)) {
            int lib = open("/lib", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            int fw = lib >= 0 ? subdir(lib, "firmware") : -1;
            if (lib >= 0) close(lib);
            if (fw >= 0) {
                struct stat a, b;
                struct statfs fs;
                if (!stat("/", &a) && !fstat(fw, &b) && a.st_dev == b.st_dev &&
                    !fstatfs(fw, &fs) && ((unsigned)fs.f_type == RAMFS_MAGIC || fs.f_type == TMPFS_MAGIC))
                    result = publish_wifi(fw, files);
                close(fw);
            }
        }
    }
    munmap(files, sizeof *files);
    return result;
}
#else
static int format_report(const struct result *r, char *out, size_t size)
{
    int len = snprintf(out, size, "OPENFLIP_RADIO %u %u %u %u %u %u %u %u %u %u\n",
        r->modem_fs, r->persist_fs, r->mba, r->modem.status, r->modem.need, r->modem.found,
        r->wcnss.status, r->wcnss.need, r->wcnss.found, r->nv);
    if (len < 0 || (size_t)len >= size || len > 128) {
        out[0] = 0;
        return -1;
    }
    return len;
}

int radio_inventory(const char *disk, char *out, size_t size)
{
    if (!out || !size) return -1;
    struct result r = skipped;
    int p[2];
    if (!is_disk(disk)) r.modem_fs = r.persist_fs = RADIO_DEVICE;
    else if (!pipe2(p, O_CLOEXEC)) {
        pid_t child = fork();
        if (!child) {
            close(p[0]);
            alarm(15); // An interrupted scan loses its private mounts with the child.
            inventory(disk, &r);
            _exit(write(p[1], &r, sizeof r) == sizeof r ? 0 : 1);
        }
        close(p[1]);
        if (child > 0) {
            int status;
            pid_t done;
            do done = waitpid(child, &status, 0); while (done < 0 && errno == EINTR);
            if (done == child && WIFEXITED(status) && !WEXITSTATUS(status) &&
                read(p[0], &r, sizeof r) != sizeof r) r = skipped;
        }
        close(p[0]);
    }
    // Never publish a partial match after an error, including failed cleanup.
    if (r.modem_fs != RADIO_OK) {
        r.mba = 0;
        r.modem = r.wcnss = skipped.modem;
    }
    if (r.persist_fs != RADIO_OK) r.nv = 0;
    return format_report(&r, out, size);
}
#endif
