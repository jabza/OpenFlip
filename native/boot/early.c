/* The first program of the phone, /init in the initramfs. It mounts the system
 * and the owner's data and hands over to systemd. See docs/boot.md.
 *
 * openflip.slot=...            the slot that the loader chose, checked by dm-verity
 * openflip.ram=SHA256,BYTES    a test system over USB. Never opens the eMMC.
 */
#define _GNU_SOURCE
#include "early.h"
#include "slot-root.h"
#include <dirent.h>
#include <linux/if_alg.h>
#include <linux/loop.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/random.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>

#ifndef OPENFLIP_BUILD_TIME
#error "Define the time of the build as seconds since 1970"
#endif
#define RAM_LIMIT (120U << 20)
#define EXT4_IOC_RESIZE_FS _IOW('f', 16, uint64_t)    /* fs/ext4/ext4.h */
#define SYSTEMD "/usr/lib/systemd/systemd"
#define GAUGE "/sys/class/power_supply/pm8916-bms-vm/voltage_now"

static int64_t now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_BOOTTIME, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* One record in the kernel log, which also survives a restart in pstore. */
__attribute__((format(printf, 1, 2))) static void note(const char *format, ...)
{
    char line[256];
    va_list list;
    va_start(list, format);
    int n = vsnprintf(line, sizeof line, format, list);
    va_end(list);
    int fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (fd < 0) return;
    if (write(fd, line, n < (int)sizeof line ? n : (int)sizeof line - 1) < 0) { /* nowhere to say so */ }
    close(fd);
}

/* The loader counts this start and falls back to the other slot. */
static _Noreturn void fail(const char *step, int error)
{
    note("<2>OPENFLIP_BOOT_FAIL %s %s", step, strerror(error));
    usleep(300000);    /* for a serial console */
    reboot(RB_AUTOBOOT);
    for (;;) pause();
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

static int put(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = write(fd, text, strlen(text));
    int error = n == (ssize_t)strlen(text) ? 0 : n < 0 ? errno : EIO;
    close(fd);
    errno = error;
    return error ? -1 : 0;
}

/* Run a program of the system. Its exit code, or -1 if it didn't end in time. */
static int run(int seconds, const char *const argv[])
{
    pid_t child = fork();
    if (child < 0) return -1;
    if (!child) {
        execv(argv[0], (char *const *)argv);
        _exit(127);
    }
    for (int64_t end = now_ms() + seconds * 1000; now_ms() < end; usleep(5000)) {
        int status;
        if (waitpid(child, &status, WNOHANG) == child) return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
    kill(child, SIGKILL);
    waitpid(child, NULL, 0);
    return -1;
}

/* ---- the owner's data ---- */

static int data_device(char path[64])
{
    char number[16], link[64], target[256];
    int rc;
    /* The eMMC shows its partitions one after the other. */
    for (int i = 0; (rc = slot_partition("userdata", DATA_START, DATA_SECTORS, number)) && i < 20; ++i)
        usleep(100000);
    if (rc) return rc;
    snprintf(link, sizeof link, "/sys/dev/block/%s", number);
    ssize_t n = readlink(link, target, sizeof target - 1);
    if (n <= 0) return -ENODEV;
    target[n] = 0;
    const char *name = strrchr(target, '/');
    if (!name || strlen(name) > 40) return -ENODEV;
    snprintf(path, 64, "/dev%s", name);
    return 0;
}

static uint32_t le32(const unsigned char *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Blocks of our file system. 0 if this is somebody else's. */
static uint32_t data_blocks(const char *device)
{
    unsigned char super[1024];
    int fd = open(device, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    bool ours = pread(fd, super, sizeof super, 1024) == sizeof super &&
                super[0x38] == 0x53 && super[0x39] == 0xef && !strncmp((char *)super + 0x78, DATA_LABEL, 16) &&
                le32(super + 0x18) == 2;    /* 4 KiB blocks */
    close(fd);
    return ours ? le32(super + 4) : 0;
}

static int data_mount(const char *device)
{
    /* commit=30: at most half a minute of changes that no program synced can be
     * lost, and the eMMC wakes a sixth as often. Databases sync by themselves. */
    return mount(device, "/var", "ext4", MS_NOSUID | MS_NODEV | MS_NOATIME, "commit=30,errors=remount-ro");
}

/* The mark in the last sector stays until the new file system is mounted. So a
 * power cut anywhere in here leads to the same work at the next start. */
static bool data_reset(const char *device)
{
    note("<5>OPENFLIP_DATA erase");
    int fd = open(device, O_RDWR | O_CLOEXEC);
    if (fd < 0) return false;
    uint64_t range[2] = {0, (uint64_t)DATA_BLOCKS * 4096};
    if (ioctl(fd, BLKDISCARD, range)) note("<4>OPENFLIP_DATA discard %s", strerror(errno));
    close(fd);
    char blocks[16];
    snprintf(blocks, sizeof blocks, "%u", DATA_BLOCKS);
    note("<5>OPENFLIP_DATA make");
    const char *const make[] = {"/sbin/mke2fs", "-q", "-F", "-t", "ext4", "-b", "4096", "-m", "1", "-E",
                                "nodiscard", "-L", DATA_LABEL, device, blocks, NULL};
    int rc = run(90, make);
    if (rc || data_mount(device)) {
        note("<2>OPENFLIP_DATA make failed %d", rc);
        return false;
    }
    sync();
    rc = data_reset_mark(device, 0);
    if (rc < 0) note("<2>OPENFLIP_DATA mark %s", strerror(-rc));
    return true;
}

static const char *data_start(const char **failed)
{
    char device[64];
    *failed = "missing";
    if (data_device(device)) return "failed";
    int mark = data_reset_mark(device, -1);
    if (mark < 0) return "failed";
    *failed = "reset";
    if (mark) return data_reset(device) ? "reset" : "failed";
    *failed = "foreign";
    uint32_t blocks = data_blocks(device);
    if (!blocks) return "failed";

    *failed = "broken";
    const char *state = "ok";
    /* Bits 0 and 1: everything found was repaired. The times together stay
     * below the two minutes after which the watchdog wants to see systemd. */
    int rc = run(40, (const char *const[]){"/sbin/e2fsck", "-p", device, NULL});
    if (rc < 0 || rc & ~3) {
        note("<4>OPENFLIP_DATA e2fsck -p %d", rc);
        rc = run(50, (const char *const[]){"/sbin/e2fsck", "-y", device, NULL});
        note("<4>OPENFLIP_DATA e2fsck -y %d", rc);
        if (rc < 0 || rc & ~3) return "failed";
    }
    if (rc) state = "repaired";
    if (data_mount(device)) {
        note("<2>OPENFLIP_DATA mount %s", strerror(errno));
        return "failed";
    }
    /* The installer writes a small one. ext4 grows while it is mounted, and a
     * power cut leaves the old or the new size. Less than one group is left
     * over when the kernel can't use it. */
    if (blocks + 32768 <= DATA_BLOCKS) {
        uint64_t size = DATA_BLOCKS;
        int fd = open("/var", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd >= 0 && !ioctl(fd, EXT4_IOC_RESIZE_FS, &size)) state = "grown";
        else note("<4>OPENFLIP_DATA grow %s", strerror(errno));
        if (fd >= 0) close(fd);
    }
    return state;
}

/* What must exist before systemd-tmpfiles has run. It makes the rest. */
static void data_directories(void)
{
    static const struct { const char *path; mode_t mode; } all[] = {
        {"/var/cache", 0755}, {"/var/lib", 0755}, {"/var/lib/openflip", 0755}, {"/var/lib/systemd", 0755},
        {"/var/log", 0755}, {"/var/spool", 0755}, {"/var/tmp", 01777},
    };
    for (size_t i = 0; i < sizeof all / sizeof *all; ++i)
        if (!mkdir(all[i].path, all[i].mode)) chmod(all[i].path, all[i].mode);
    if (symlink("/run", "/var/run") || symlink("/run/lock", "/var/lock")) { /* there already */ }
}

/* The system is read-only, so /etc/machine-id is an empty file. Without a
 * lasting one every start would begin a new journal folder that nobody ever
 * empties. It's random, and a start that is about to erase the owner's data
 * draws a new one. */
static void machine_id(void)
{
    static const char path[] = "/var/lib/openflip/machine-id", fresh[] = "/var/lib/openflip/.machine-id";
    char text[64];
    ssize_t n = slurp(path, text, sizeof text);
    if (n != 33 || strspn(text, "0123456789abcdef") != 32 || !access("/var/lib/openflip/factory-reset", F_OK)) {
        unsigned char random[16];
        int fd = -1;
        if (getrandom(random, sizeof random, 0) == sizeof random)
            fd = open(fresh, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0444);
        for (unsigned i = 0; i < sizeof random; ++i) snprintf(text + i * 2, 3, "%02x", random[i]);
        text[32] = '\n';
        bool whole = fd >= 0 && write(fd, text, 33) == 33 && !fsync(fd);
        if (fd >= 0) close(fd);
        if (!whole || rename(fresh, path)) return;
    }
    /* A copy, or /var could not be unmounted when the phone turns off. */
    int fd = open("/run/machine-id", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0444);
    bool copied = fd >= 0 && write(fd, text, 33) == 33;
    if (fd >= 0) close(fd);
    if (!copied || mount("/run/machine-id", "/etc/machine-id", NULL, MS_BIND, NULL)) note("<4>OPENFLIP_ID %s", strerror(errno));
}

/* ---- a test system over USB ---- */

#define GADGET "/sys/kernel/config/usb_gadget/openflip"

/* The port that scripts/send-root.py looks for. It stays for a test console. */
/* A RAM test stops when the battery leaves 3.400 to 4.405 V or when nothing
 * can be measured, also while the system is still on its way. Afterwards
 * openflip-test-guard.service does the same. One wrong reading isn't enough:
 * the gauge's first ones can be off. openflip.gauge=none is for QEMU. */
static bool gauge_needed;

static void ram_guard(void)
{
    static int64_t next, good;
    static int bad;
    char text[32];
    if (!gauge_needed || now_ms() < next) return;
    next = now_ms() + 2000;
    long uv = slurp(GAUGE, text, sizeof text) > 0 ? strtol(text, NULL, 10) : 0;
    if (uv >= 3400000 && uv <= 4405000) {
        good = now_ms();
        bad = 0;
    } else if (uv > 0 && ++bad >= 3) fail("battery", ERANGE);
    if (now_ms() - good > 90000) fail("battery", ENODATA);
}

static int ram_port(void)
{
    char udc[256] = "";
    for (int i = 0; !*udc && i < 100; ++i) {
        DIR *dir = opendir("/sys/class/udc");
        struct dirent *item;
        while (dir && (item = readdir(dir)))
            if (item->d_name[0] != '.') snprintf(udc, sizeof udc, "%s", item->d_name);
        if (dir) closedir(dir);
        if (!*udc) usleep(100000);
    }
    if (!*udc) return -ENODEV;
    if (mount("configfs", "/sys/kernel/config", "configfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL) ||
        mkdir(GADGET, 0700) || chdir(GADGET) ||
        put("idVendor", "0x1d6b") || put("idProduct", "0x0104") || put("bDeviceClass", "0x02") ||
        mkdir("strings/0x409", 0700) || put("strings/0x409/manufacturer", "OpenFlip") ||
        put("strings/0x409/product", "OpenFlip RAM test") || mkdir("configs/c.1", 0700) ||
        mkdir("functions/acm.usb0", 0700) || symlink(GADGET "/functions/acm.usb0", "configs/c.1/acm.usb0") ||
        put("UDC", udc) || chdir("/"))
        return -errno;
    int fd = -1;
    for (int i = 0; fd < 0 && i < 50; ++i) {
        fd = open("/dev/ttyGS0", O_RDWR | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
        if (fd < 0) usleep(100000);
    }
    if (fd < 0) return -errno;
    struct termios raw;
    if (tcgetattr(fd, &raw)) return -errno;
    cfmakeraw(&raw);
    raw.c_cflag = (raw.c_cflag & ~CRTSCTS) | CLOCAL | CREAD;
    raw.c_iflag &= ~IXOFF;
    return tcsetattr(fd, TCSANOW, &raw) ? -errno : fd;
}

static bool ready(int fd, short events, int64_t end)
{
    struct pollfd p = {.fd = fd, .events = events};
    ram_guard();
    int64_t left = end - now_ms();
    int rc = left > 0 ? poll(&p, 1, (int)left) : 0;
    if (rc > 0 && p.revents != events) usleep(50000);    /* no cable */
    return rc > 0 && p.revents == events;
}

static bool reply(int tty, const char *line)
{
    for (int64_t end = now_ms() + 1000; *line;) {
        if (!ready(tty, POLLOUT, end)) {
            if (now_ms() < end) continue;
            return false;
        }
        ssize_t n = write(tty, line, strlen(line));
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (n <= 0) return false;
        line += n;
    }
    return true;
}

static int sha256_begin(void)
{
    struct sockaddr_alg address = {.salg_family = AF_ALG, .salg_type = "hash", .salg_name = "sha256"};
    int alg = socket(AF_ALG, SOCK_SEQPACKET | SOCK_CLOEXEC, 0), hash = -1;
    if (alg < 0) return -1;
    if (!bind(alg, (struct sockaddr *)&address, sizeof address)) hash = accept4(alg, NULL, NULL, SOCK_CLOEXEC);
    close(alg);
    return hash;
}

/* Offer until the computer answers with exactly our words. Other lines, such
 * as the echo or the modem commands of a Linux computer, don't matter. The
 * system itself only follows after our GO, so nothing of it is read here. */
static int ram_handshake(int tty, const char *identity)
{
    char offer[128], request[128], line[256], input[64];
    snprintf(offer, sizeof offer, "OPENFLIP_WEB_READY %s\r\n", identity);
    snprintf(request, sizeof request, "OPENFLIP_WEB_SEND %s", identity);
    size_t used = 0, length = strlen(request);
    for (int64_t end = now_ms() + 180000, next = 0; now_ms() < end;) {
        if (now_ms() >= next) {
            /* Only once the last one has left, or half a line stays in the
             * queue while nobody reads on the other side. */
            int queued = 0;
            if (!ioctl(tty, TIOCOUTQ, &queued) && !queued) reply(tty, offer);
            next = now_ms() + 500;
        }
        if (!ready(tty, POLLIN, next)) continue;
        ssize_t n = read(tty, input, sizeof input);
        for (ssize_t i = 0; i < n; ++i) {
            if (input[i] != '\n') {
                if (used == sizeof line - 1) used = 0;
                line[used++] = input[i];
                continue;
            }
            line[used] = 0;
            const char *last = used > length ? line + used - length : line;
            used = 0;
            if (!strcmp(last, request)) return reply(tty, "OPENFLIP_WEB_GO\r\n") ? 0 : -EIO;
        }
    }
    return -ETIMEDOUT;
}

/* The same words as native/probe/web-ram.c, so one sender serves both. */
static int ram_receive(int tty, int image, const char *wanted, uint32_t bytes)
{
    static unsigned char data[65536];
    char identity[96];
    int hash = sha256_begin();
    if (hash < 0) return -errno;
    snprintf(identity, sizeof identity, "%u %s", bytes, wanted);
    int rc = ram_handshake(tty, identity);
    if (rc) return rc;
    unsigned tenth = 0;
    int64_t end = now_ms() + 150000;
    for (uint32_t got = 0; got < bytes;) {
        ram_guard();
        if (now_ms() >= end) return -ETIMEDOUT;
        size_t need = bytes - got > sizeof data ? sizeof data : bytes - got;
        ssize_t n = read(tty, data, need);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno == EAGAIN) {
            /* Nothing for ten seconds: the cable or the sender is gone. */
            int64_t quiet = now_ms() + 10000;
            if (!ready(tty, POLLIN, quiet < end ? quiet : end)) return -ETIMEDOUT;
            continue;
        }
        if (n <= 0) return -EIO;
        if (write(image, data, n) != n || send(hash, data, n, MSG_MORE | MSG_NOSIGNAL) != n) return -errno;
        got += n;
        if (got / (bytes / 10) > tenth) {
            tenth = got / (bytes / 10);
            note("<5>OPENFLIP_RAM %u%%", tenth * 10);
        }
    }
    unsigned char digest[32];
    char hex[65];
    if (recv(hash, digest, sizeof digest, 0) != sizeof digest) return -EIO;
    close(hash);
    for (unsigned i = 0; i < sizeof digest; ++i) snprintf(hex + i * 2, 3, "%02x", digest[i]);
    return strcmp(hex, wanted) ? -EBADMSG : 0;
}

/* A file without a name, in memory that is never packed into the swap space. It
 * is packed already, so it would only fill that up. */
static int ram_image(void)
{
    if (mount("tmpfs", "/root", "tmpfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, "mode=700,noswap")) return -errno;
    int fd = open("/root", O_TMPFILE | O_RDWR | O_CLOEXEC, 0600), rc = fd < 0 ? -errno : fd;
    umount2("/root", MNT_DETACH);    /* the file keeps it */
    return rc;
}

static int ram_root(const char *words)
{
    char wanted[65], *end;
    if (strspn(words, "0123456789abcdef") != 64 || words[64] != ',') return -EINVAL;
    memcpy(wanted, words, 64);
    wanted[64] = 0;
    unsigned long bytes = strtoul(words + 65, &end, 10);
    if ((*end && !strchr(" \n", *end)) || bytes < 4096 || bytes > RAM_LIMIT || bytes % 4096) return -EINVAL;
    int tty = ram_port();
    if (tty < 0) return tty;
    int image = ram_image();
    int rc = image < 0 ? image : ram_receive(tty, image, wanted, (uint32_t)bytes);
    if (!rc) {
        struct loop_config config = {.fd = image, .info.lo_flags = LO_FLAGS_READ_ONLY | LO_FLAGS_AUTOCLEAR};
        int loop = open("/dev/loop0", O_RDONLY | O_CLOEXEC);
        if (loop < 0 || ioctl(loop, LOOP_CONFIGURE, &config) ||
            mount("/dev/loop0", "/root", "squashfs", MS_RDONLY, NULL))
            rc = -errno;
        if (loop >= 0) close(loop);    /* the mount keeps it */
    }
    if (image >= 0) close(image);
    tcflush(tty, TCIFLUSH);
    reply(tty, rc ? "OPENFLIP_WEB_FAIL\r\n" : "OPENFLIP_WEB_OK\r\n");
    tcdrain(tty);
    close(tty);
    return rc;
}

/* ---- start ---- */

static const char *word(const char *cmdline, const char *key)
{
    for (const char *p = strstr(cmdline, key); p; p = strstr(p + 1, key))
        if (p == cmdline || p[-1] == ' ') return p + strlen(key);
    return NULL;
}

int main(void)
{
    const unsigned long quiet = MS_NOSUID | MS_NODEV | MS_NOEXEC;
    char cmdline[2048] = "", root[32];
    if (getpid() != 1) return 2;
    /* Without these there is no way to say what went wrong. Ending PID 1
     * makes the kernel panic and restart. */
    if (mount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID, "mode=755") || mount("proc", "/proc", "proc", quiet, NULL) ||
        mount("sysfs", "/sys", "sysfs", quiet, NULL))
        return 1;
    int console = open("/dev/console", O_RDWR);
    for (int i = 0; console >= 0 && i < 3; ++i) dup2(console, i);
    if (console > 2) close(console);
    put("/proc/sys/kernel/panic", "5");
    put("/proc/sys/kernel/panic_on_oops", "1");
    struct timespec now;
    if (!clock_gettime(CLOCK_REALTIME, &now) && now.tv_sec < OPENFLIP_BUILD_TIME)
        clock_settime(CLOCK_REALTIME, &(struct timespec){.tv_sec = OPENFLIP_BUILD_TIME});

    slurp("/proc/cmdline", cmdline, sizeof cmdline);
    const char *slot = word(cmdline, "openflip.slot="), *ram = word(cmdline, "openflip.ram=");
    if (!slot == !ram) fail("cmdline", EINVAL);    /* exactly one of them */
    int rc;
    if (ram) {
        const char *gauge = word(cmdline, "openflip.gauge=");
        gauge_needed = !gauge || strncmp(gauge, "none", 4);
        if ((rc = ram_root(ram))) fail("ram", -rc);
    } else {
        if ((rc = slot_root(root))) fail("slot", -rc);
        if (mount(root, "/root", "squashfs", MS_RDONLY, NULL)) fail("root", errno);
    }

    /* The system becomes / before the data is looked at, so that e2fsck and
     * mke2fs are the checked ones from there. systemd keeps what is mounted. */
    unlink("/init");
    if (mount("tmpfs", "/root/run", "tmpfs", MS_NOSUID | MS_NODEV | MS_STRICTATIME, "mode=755,size=20%") ||
        mount("/dev", "/root/dev", NULL, MS_MOVE, NULL) || mount("/proc", "/root/proc", NULL, MS_MOVE, NULL) ||
        mount("/sys", "/root/sys", NULL, MS_MOVE, NULL) || chdir("/root") ||
        mount(".", "/", NULL, MS_MOVE, NULL) || chroot(".") || chdir("/"))
        fail("switch", errno);
    if (access(SYSTEMD, X_OK)) fail("systemd", errno);

    const char *failed = NULL, *state = ram ? "none" : data_start(&failed);
    if (!strcmp(state, "failed") || ram) {
        if (mount("tmpfs", "/var", "tmpfs", MS_NOSUID | MS_NODEV, "mode=755,size=25%")) fail("var", errno);
    }
    if (!strcmp(state, "failed")) {
        mkdir("/run/openflip", 0755);
        int fd = open(DATA_FAILED, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
        if (fd < 0 || dprintf(fd, "%s\n", failed) < 0) note("<2>OPENFLIP_DATA %s", strerror(errno));
        if (fd >= 0) close(fd);
        state = failed;
    }
    data_directories();
    machine_id();
    note("<5>OPENFLIP_BOOT %lld %.*s %s", (long long)now_ms(), ram ? 3 : 1, ram ? "ram" : slot, state);
    execl(SYSTEMD, "systemd", (char *)NULL);
    fail("systemd", errno);
}
