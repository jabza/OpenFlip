// Compile the production reader against local stubs. No real mount syscalls,
// namespaces, block nodes, kernel files or proprietary inputs are needed.
#define _GNU_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/magic.h>
#include <sched.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <unistd.h>

static int current, mounted, block_fd = -1, isolated;
static const char *action;
static int mode(const char *key) { return strcmp(action, key) == 0; }

static int fake_unshare(int flags)
{
    assert(flags == CLONE_NEWNS);
    return mode("isolation") ? -1 : 0;
}

static int fake_mount(const char *src, const char *dest, const char *type,
                      unsigned long flags, const void *opts)
{
    if (!src) {
        assert(!strcmp(dest, "/") && flags == (MS_REC | MS_PRIVATE));
        isolated = 1;
        return 0;
    }
    assert(isolated && !mounted && !strcmp(dest, "mount"));
    assert(!strncmp(src, "/proc/self/fd/", 14) && atoi(src + 14) == block_fd);
    assert(flags == (MS_NODEV | MS_NOEXEC | MS_RDONLY | MS_NOSUID));
    if (current == 22) {
        assert(!strcmp(type, "vfat") && !opts);
        if (mode("mount")) return -1;
    } else assert(current == 29 && !strcmp(type, "ext4") && !strcmp(opts, "noload"));
    mounted = 1;
    return 0;
}

static int fake_umount2(const char *dir, int flags)
{
    assert(mounted && !strcmp(dir, "mount") && (flags & UMOUNT_NOFOLLOW));
    if (mode("busy") && !(flags & MNT_DETACH)) return -1;
    mounted = 0;
    return 0;
}

static char *fake_mkdtemp(char *dir)
{
    strcpy(dir, "mount");
    return !mkdir(dir, 0700) ? dir : NULL;
}

static int fake_rmdir(const char *dir)
{
    assert(!mounted && !strcmp(dir, "mount"));
    return rmdir(dir);
}

static int fake_statfs(const char *path, struct statfs *fs)
{
    assert(!strcmp(path, "/"));
    fs->f_type = mode("diskroot") ? EXT4_SUPER_MAGIC : TMPFS_MAGIC;
    return 0;
}

static int fake_fstatfs(int fd, struct statfs *fs)
{
#ifdef OPENFLIP_WIFI
    if (!mounted) {
        assert(fd >= 0);
        fs->f_type = mode("diskfirmware") ? EXT4_SUPER_MAGIC : TMPFS_MAGIC;
        return 0;
    }
#endif
    assert(fd >= 0 && mounted);
    fs->f_type = current == 22 ? MSDOS_SUPER_MAGIC : EXT4_SUPER_MAGIC;
    return 0;
}

static int fake_fstatvfs(int fd, struct statvfs *fs)
{
    assert(fd >= 0 && mounted);
    fs->f_flag = ST_RDONLY | ST_NOSUID | ST_NOEXEC | ST_NODEV;
    if (mode("rw")) fs->f_flag &= ~ST_RDONLY;
    return 0;
}

static ssize_t fake_readlink(const char *path, char *buf, size_t size)
{
    assert(!strcmp(path, "/sys/block/mmcblk1"));
    const char *link = mode("removable") ? "/mmc_host/mmc1/test" : "/mmc_host/mmc0/test";
    assert(strlen(link) < size);
    strcpy(buf, link);
    return (ssize_t)strlen(link);
}

static dev_t device_number(void)
{
    if (mode("extended") || mode("mismatch") || mode("swapped"))
        return makedev(259, current - 8);
    return makedev(mode("major") ? 8 : 179, 32 + current);
}

static void fake_device(struct stat *st)
{
    st->st_mode = mode("regular") ? S_IFREG : S_IFBLK;
    st->st_rdev = device_number();
}

static int fake_lstat(const char *path, struct stat *st)
{
    if (!strcmp(path, "/dev/mmcblk1p22")) current = 22;
    else if (!strcmp(path, "/dev/mmcblk1p29")) current = 29;
    else abort();
    fake_device(st);
    return 0;
}

static int fake_fstat(int fd, struct stat *st)
{
#ifdef OPENFLIP_WIFI
    if (!mounted && block_fd < 0) return fstat(fd, st);
    if (mounted && fd != block_fd) {
        if (fstat(fd, st)) return -1;
        if (S_ISREG(st->st_mode)) return 0;
    }
#endif
    if (fd == block_fd) {
        fake_device(st);
        if (mode("changed")) st->st_rdev = makedev(179, 1);
        if (mode("swapped")) st->st_rdev = makedev(259, current - 7);
    } else st->st_dev = mode("mismatch") ? makedev(259, 50) : device_number();
    return 0;
}

static int fake_ioctl(int fd, unsigned long op, uint64_t *out)
{
    assert(fd == block_fd && op == BLKGETSIZE64);
    *out = mode("size") ? 0 : (current == 22 ? 172032 : 65536) * 512u;
    return 0;
}

static int fake_open(const char *name, int flags)
{
    assert((flags & O_ACCMODE) == O_RDONLY && !(flags & (O_CREAT | O_TRUNC)));
#ifdef OPENFLIP_WIFI
    if (!strcmp(name, "/lib")) {
        assert(!mounted && block_fd < 0 && (flags & O_NOFOLLOW));
        return open("lib", flags);
    }
#endif
    if (!strcmp(name, "/sys/block/mmcblk1")) return open("disk", flags);
    assert(flags & O_NOFOLLOW);
    if (!strcmp(name, "mount")) {
        assert(mounted);
        return open(current == 22 ? "modem" : "persist", flags);
    }
    assert(!strcmp(name, current == 22 ? "/dev/mmcblk1p22" : "/dev/mmcblk1p29"));
    block_fd = open(current == 22 ? "fat" : "ext", flags);
    return block_fd;
}

static int fake_openat(int parent, const char *name, int flags, ...)
{
    assert(parent >= 0 && name[0] != '/' && !strstr(name, ".."));
#ifdef OPENFLIP_WIFI
    if (flags & O_CREAT) {
        assert(!mounted && block_fd < 0 && (flags & O_EXCL) && (flags & O_NOFOLLOW));
        va_list args;
        va_start(args, flags);
        int permissions = va_arg(args, int);
        va_end(args);
        assert(permissions == 0600);
        return openat(parent, name, flags, permissions);
    }
#endif
    assert((flags & O_ACCMODE) == O_RDONLY && !(flags & (O_CREAT | O_TRUNC)));
    if (mounted) {
        assert(flags & O_NOFOLLOW);
        if (!(flags & O_DIRECTORY)) {
#ifdef OPENFLIP_WIFI
            assert(current == 22 ? (!strcmp(name, "wcnss.mdt") || !strncmp(name, "wcnss.b", 7)) :
                   !strcmp(name, "WCNSS_qcom_wlan_nv.bin"));
#else
            assert(current == 22 && (!strcmp(name, "wcnss.mdt") || !strcmp(name, "modem.mdt")));
#endif
        }
    }
    return openat(parent, name, flags);
}

#ifdef OPENFLIP_WIFI
static ssize_t fake_write(int fd, const void *p, size_t len)
{
    assert(!mounted && block_fd < 0);
    return write(fd, p, mode("shortwrite") && len == 5 ? 1 : len);
}
#define write fake_write
#define stat(name, st) stat(!strcmp(name, "/") ? "." : name, st)
#endif
#define unshare fake_unshare
#define mount fake_mount
#define umount2 fake_umount2
#define mkdtemp fake_mkdtemp
#define rmdir fake_rmdir
#define statfs(...) fake_statfs(__VA_ARGS__)
#define fstatfs fake_fstatfs
#define fstatvfs fake_fstatvfs
#define readlink fake_readlink
#define lstat fake_lstat
#define fstat fake_fstat
#define ioctl fake_ioctl
#define open fake_open
#define openat fake_openat
#include "../native/probe/radio-inventory.c"

int main(int argc, char **argv)
{
    assert(argc == 3);
    action = argv[2];
#ifdef OPENFLIP_WIFI
    struct wifi_stage stage;
    assert(wifi_prepare_firmware(NULL, &stage) == -1 && stage.image_fs == RADIO_ISOLATION);
    int result = wifi_prepare_firmware(argv[1], &stage);
    if (!result) assert(stage.image_fs == RADIO_OK && stage.calibration_fs == RADIO_OK &&
                        stage.metadata == MDT_COVERED && stage.nv_present == 1);
    if (mode("swapped") || mode("major")) assert(stage.image_fs == RADIO_DEVICE);
    assert(access("mount", F_OK) != 0);
    return result ? 1 : 0;
#else
    char buf[128];
    assert(radio_inventory(NULL, buf, 1) == -1 && buf[0] == 0);
    assert(radio_inventory(NULL, NULL, 0) == -1);
    int n = radio_inventory(argv[1], buf, sizeof buf);
    assert(n > 0 && n == (int)strlen(buf) && n < 128);
    assert(access("mount", F_OK) != 0);
    fputs(buf, stdout);
    return 0;
#endif
}
