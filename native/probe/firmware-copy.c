// One-shot RAM backup. Called only after the internal TA-1168 disk and all
// 33 partitions match. The peer cannot specify a device, partition or range.
#define _GNU_SOURCE
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

struct partition {
    const char *name;
    unsigned start, sectors;
};
#include "storage-map.h"
#include "copy-token.h"

struct item { unsigned index; const char *name; };
static const struct item backup[] = {
    {2, "tunning"}, {3, "modemst1"}, {4, "modemst2"}, {5, "fsc"},
    {7, "sbl1"}, {8, "sbl1bak"}, {9, "aboot"}, {10, "abootbak"},
    {11, "rpm"}, {12, "rpmbak"}, {13, "tz"}, {14, "tzbak"},
    {17, "splash"}, {21, "hwcfg"}, {22, "modem"}, {24, "DDR"},
    {25, "fsg"}, {27, "boot"}, {28, "recovery"}, {29, "persist"},
    {32, "oem"}, {30, "system"}
};
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
_Static_assert(COUNT(expected) == 33 && COUNT(backup) == 22, "Unexpected partition count");
_Static_assert(sizeof(COPY_TOKEN) == 33, "Expected a 32-character copy token");

static bool allowed(const char *disk)
{
    if (!disk || strncmp(disk, "mmcblk", 6)) return false;
    size_t digits = strspn(disk + 6, "0123456789");
    if (!digits || digits > 3 || disk[6 + digits] || (digits > 1 && disk[6] == '0')) return false;
    if (capacity != 7634944 || strspn(COPY_TOKEN, "0123456789abcdefABCDEF") != 32) return false;
    for (size_t i = 0; i < COUNT(backup); ++i) {
        unsigned n = backup[i].index;
        if (!n || n > COUNT(expected) || strcmp(expected[n-1].name, backup[i].name))
            return false;
    }
    return true;
}

// Match the opened descriptor against sysfs again on each pass. MMC
// partitions can use extended device numbers, so compare both components.
static bool identity(const char *disk, const struct item *item, dev_t device)
{
    char path[96], data[1024], devname[48], maj[32], min[32], index[32], label[64];
    snprintf(path, sizeof path, "/sys/block/%s/%sp%u/uevent", disk, disk, item->index);
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    ssize_t n = read(fd, data, sizeof data);
    close(fd);
    if (n <= 0 || (size_t)n >= sizeof data || data[n-1] != '\n') return false;
    data[n] = 0;
    snprintf(devname, sizeof devname, "DEVNAME=%sp%u", disk, item->index);
    snprintf(maj, sizeof maj, "MAJOR=%u", major(device));
    snprintf(min, sizeof min, "MINOR=%u", minor(device));
    snprintf(index, sizeof index, "PARTN=%u", item->index);
    snprintf(label, sizeof label, "PARTNAME=%s", item->name);
    const char *fields[] = {devname, maj, min, "DEVTYPE=partition", index, label};
    unsigned seen = 0;
    char *save;
    for (char *line = strtok_r(data, "\n", &save); line; line = strtok_r(NULL, "\n", &save))
        for (size_t i = 0; i < COUNT(fields); ++i)
            if (!strcmp(fields[i], line)) seen |= 1u << i;
    return seen == (1u << COUNT(fields)) - 1;
}

static int64_t milliseconds(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return -1;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// The same absolute deadline covers every partial read/write of one chunk.
static bool transfer(int tty, bool sending, void *buffer, size_t size, int timeout)
{
    int64_t now = milliseconds();
    if (now < 0) return false;
    int64_t end = now + timeout;
    unsigned char *p = buffer;
    struct pollfd io = {.fd = tty, .events = sending ? POLLIN | POLLOUT : POLLIN};
    while (size) {
        now = milliseconds();
        if (now < 0 || now >= end) return false;
        int ready = poll(&io, 1, (int)(end - now));
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0 || io.revents & (POLLERR | POLLHUP | POLLNVAL)) return false;
        if (sending && (io.revents & POLLIN)) return false; // no commands during transfer
        ssize_t n = sending ? write(tty, p, size) : read(tty, p, size);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (n <= 0) return false;
        size -= n;
        p += n;
    }
    return true;
}

// CRC-32/ISO-HDLC, as used by zlib.crc32. This sender is single threaded.
static uint32_t chunk_crc(const unsigned char *data, size_t length)
{
    static uint32_t table[256];
    if (!table[1]) {
        for (unsigned i = 0; i < COUNT(table); ++i) {
            uint32_t word = i;
            for (int bit = 0; bit < 8; ++bit)
                word = (word >> 1) ^ ((word & 1) ? 0xedb88320u : 0);
            table[i] = word;
        }
    }
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < length; ++i) crc = (crc >> 8) ^ table[(crc ^ data[i]) & 255];
    return ~crc;
}

static bool copy_one(int tty, const char *disk, const struct item *item, unsigned pass)
{
    // Bypass the page cache so pass two actually re-reads the media.
    static unsigned char buffer[65536] __attribute__((aligned(4096)));
    char path[48], header[64];
    unsigned index = item->index;
    uint64_t left = (uint64_t)expected[index-1].sectors * 512, bytes;
    snprintf(path, sizeof path, "/dev/%sp%u", disk, index);
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_DIRECT);
    if (fd < 0) return false;
    struct stat st;
    bool ok = !fstat(fd, &st) && S_ISBLK(st.st_mode) && identity(disk, item, st.st_rdev) &&
              !ioctl(fd, BLKGETSIZE64, &bytes) && bytes == left;
    int len = snprintf(header, sizeof header, "OF2 %u %u %llu\n",
                       pass, index, (unsigned long long)left);
    ok = ok && len > 0 && (size_t)len < sizeof header && transfer(tty, true, header, len, 30000);
    while (ok && left) {
        size_t chunk = left > sizeof buffer ? sizeof buffer : (size_t)left;
        ssize_t n = read(fd, buffer, chunk);
        if (n < 0 && errno == EINTR) continue;
        if (n != (ssize_t)chunk) { ok = false; break; }
        uint32_t crc = htole32(chunk_crc(buffer, chunk));
        char ack;
        ok = transfer(tty, true, &crc, sizeof crc, 30000) &&
             transfer(tty, true, buffer, chunk, 30000) &&
             transfer(tty, false, &ack, 1, 12000) && ack == '+';
        left -= chunk;
    }
    close(fd);
    return ok;
}

static bool session(int tty, const char *disk)
{
    struct termios raw;
    if (tcgetattr(tty, &raw)) return false;
    cfmakeraw(&raw);
    raw.c_iflag = 0;
    raw.c_cflag = (raw.c_cflag & ~(CRTSCTS | CSTOPB)) | CLOCAL | CREAD;
    if (tcsetattr(tty, TCSANOW, &raw)) return false;
    char request[36], ack;
    if (!transfer(tty, false, request, sizeof request, 90000) ||
        memcmp(request, "OF2 " COPY_TOKEN, sizeof request) ||
        !transfer(tty, true, "OF2 READY\n", 10, 30000)) return false;
    for (unsigned pass = 1; pass <= 2; ++pass)
        for (size_t i = 0; i < COUNT(backup); ++i)
            if (!copy_one(tty, disk, &backup[i], pass)) return false;
    return transfer(tty, true, "OF2 DONE\n", 9, 30000) &&
           transfer(tty, false, &ack, 1, 10000) && ack == '!';
}

int send_firmware(const char *disk)
{
    if (!allowed(disk)) return 1;
    int tty = open("/dev/ttyGS0", O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (tty < 0) return 1;
    bool ok = session(tty, disk);
    if (!ok) tcflush(tty, TCOFLUSH);
    close(tty);
    return ok ? 0 : 1;
}
