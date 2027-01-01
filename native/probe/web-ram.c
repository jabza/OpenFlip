/* The handset accepts one build-pinned /usr from ACM. The QEMU guest
 * replays the same bytes from a read-only virtio fixture. Neither the peer
 * nor a command line can select a file, size, destination or hash. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/if_alg.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "../power.h"
#include "voltage.h"
#include "web-ram-config.h"

_Static_assert(OPENFLIP_WEB_BYTES >= 4096 && OPENFLIP_WEB_BYTES <= 120 * 1024 * 1024 &&
               OPENFLIP_WEB_BYTES % 4096 == 0, "Expected a padded web SquashFS");
_Static_assert(sizeof(OPENFLIP_WEB_SHA256) == 65, "Expected a hex SHA-256 digest");

static int64_t now_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) return -1;
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static bool ready(int fd, short events, int64_t end)
{
    struct pollfd p = {.fd = fd, .events = events};
    for (;;) {
        int64_t now = now_ms();
        if (now < 0 || now >= end) return false;
        int rc = poll(&p, 1, (int)(end - now));
        if (rc < 0 && errno == EINTR) continue;
        return rc > 0 && p.revents == events;
    }
}

static bool reply(int tty, const char *line)
{
    int64_t end = now_ms() + 1000;
    while (*line) {
        if (!ready(tty, POLLOUT, end)) return false;
        ssize_t n = write(tty, line, strlen(line));
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (n <= 0) return false;
        line += n;
    }
    return true;
}

static bool handshake(int tty)
{
    struct termios raw;
    if (tcgetattr(tty, &raw)) return false;
    cfmakeraw(&raw);
    raw.c_iflag &= ~IXOFF;
    raw.c_cflag &= ~CRTSCTS;
    raw.c_cflag |= CLOCAL | CREAD;
    if (tcsetattr(tty, TCSANOW, &raw)) return false;

    char offer[104], request[104], input[104];
    snprintf(offer, sizeof offer, "OPENFLIP_WEB_READY %u %s\r\n",
             (unsigned)OPENFLIP_WEB_BYTES, OPENFLIP_WEB_SHA256);
    snprintf(request, sizeof request, "OPENFLIP_WEB_SEND %u %s\n",
             (unsigned)OPENFLIP_WEB_BYTES, OPENFLIP_WEB_SHA256);
    int64_t end = now_ms() + 30000;
    size_t used = 0, length = strlen(request);
    while (used < length) {
        int64_t now = now_ms();
        if (now < 0 || now >= end) return false;
        if (!used && !reply(tty, offer)) return false;
        int64_t next = !used && now + 500 < end ? now + 500 : end;
        if (!ready(tty, POLLIN, next)) {
            if (now_ms() < next) return false;
            continue;
        }
        ssize_t n = read(tty, input, length - used);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (n <= 0 || memcmp(input, request + used, n)) return false;
        used += n;
    }
    return true;
}

static bool check_power(int tty)
{
    struct power_snapshot state;
    char record[64];
    int status = web_voltage(record, &state);
    if (status == VOLT_OK) return true;
    char report[POWER_REPORT_SIZE];
    power_report(report, &state);
    reply(tty, report);
    return false;
}

static int sha256_begin(void)
{
    struct sockaddr_alg address = {
        .salg_family = AF_ALG, .salg_type = "hash", .salg_name = "sha256"
    };
    int alg = socket(AF_ALG, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (alg < 0) return -1;
    int hash = -1;
    if (!bind(alg, (struct sockaddr *)&address, sizeof address))
        hash = accept4(alg, NULL, NULL, SOCK_CLOEXEC);
    close(alg);
    return hash;
}

static bool receive_image(int fd, bool guest, int image, int hash)
{
    if (!guest && (!handshake(fd) || !check_power(fd) || !reply(fd, "OPENFLIP_WEB_GO\r\n")))
        return false;

    int64_t end = now_ms() + 150000, next_check = now_ms() + 1000;
    unsigned char data[32768];
    size_t remaining = OPENFLIP_WEB_BYTES;
    while (remaining) {
        int64_t now = now_ms();
        if (now < 0 || now >= end) return false;
        if (!guest && now >= next_check) {
            if (!check_power(fd)) return false;
            next_check = now + 1000;
        }
        size_t need = remaining > sizeof data ? sizeof data : remaining;
        ssize_t n = read(fd, data, need);
        if (n < 0 && errno == EINTR) continue;
        if (!guest && n < 0 && errno == EAGAIN) {
            int64_t until = next_check < end ? next_check : end;
            if (!ready(fd, POLLIN, until) && now_ms() < until) return false;
            continue;
        }
        if (n <= 0 || write(image, data, n) != n ||
            send(hash, data, n, MSG_MORE | MSG_NOSIGNAL) != n) return false;
        remaining -= n;
    }

    // Seal before validation. Only this anonymous RAM file reaches loop0.
    unsigned seals = F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL;
    if (fcntl(image, F_ADD_SEALS, seals) ||
        pread(image, data, 4, 0) != 4 || memcmp(data, "hsqs", 4)) return false;
    unsigned char digest[32];
    char hex[65];
    if (recv(hash, digest, sizeof digest, 0) != sizeof digest) return false;
    for (unsigned i = 0; i < sizeof digest; ++i)
        snprintf(hex + i * 2, 3, "%02x", digest[i]);
    if (strcmp(hex, OPENFLIP_WEB_SHA256)) return false;
    if (guest) return true;
    struct pollfd extra = {.fd = fd, .events = POLLIN};
    return !poll(&extra, 1, 0) && check_power(fd);
}

static bool session(int fd, bool guest, bool (*mount_image)(int))
{
    int image = memfd_create("web-usr.squashfs", MFD_ALLOW_SEALING | MFD_CLOEXEC);
    int hash = sha256_begin();
    bool success = image >= 0 && hash >= 0 && receive_image(fd, guest, image, hash) &&
                   mount_image(image);
    if (hash >= 0) close(hash);
    if (image >= 0) close(image);
    if (!guest) {
        tcflush(fd, TCIFLUSH);
        if (!reply(fd, success ? "OPENFLIP_WEB_OK\r\n" : "OPENFLIP_WEB_FAIL\r\n"))
            return false;
    }
    return success;
}

static int guest_drive(void)
{
    int fd = -1;
    for (int n = 0; n < 50; ++n) {
        fd = open("/dev/vda", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd >= 0) break;
        if (errno != ENOENT) return -1;
        usleep(100000);
    }
    if (fd < 0) return -1;
    struct stat st;
    uint64_t length;
    int readonly;
    if (!fstat(fd, &st) && S_ISBLK(st.st_mode) &&
        !ioctl(fd, BLKROGET, &readonly) && readonly == 1 &&
        !ioctl(fd, BLKGETSIZE64, &length) && length == OPENFLIP_WEB_BYTES)
        return fd;
    close(fd);
    return -1;
}

static int phone_port(void)
{
    // devtmpfs and the host's USB enumeration can lag the gadget bind.
    // Retry only before a session starts. A mid-transfer disconnect aborts.
    int64_t end = now_ms() + 5000;
    for (;;) {
        int64_t now = now_ms();
        if (now < 0 || now >= end) return -1;
        int fd = open("/dev/ttyGS0", O_RDWR | O_NONBLOCK | O_NOCTTY | O_CLOEXEC | O_NOFOLLOW);
        if (fd >= 0) {
            if (ready(fd, POLLOUT, now + 100)) return fd;
            close(fd);
        } else if (errno != ENOENT && errno != EIO && errno != ENODEV) {
            return -1;
        }
        usleep(100000);
    }
}

bool mount_web_ram(bool guest, bool (*mount_image)(int))
{
    int fd = guest ? guest_drive() : phone_port();
    if (fd < 0) return false;
    bool ok = session(fd, guest, mount_image);
    close(fd);
    return ok;
}
