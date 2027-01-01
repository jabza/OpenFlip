// RAM-only BusyBox udhcpc hook. wlan0 is the only uplink in this namespace.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <net/route.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#define RESOLVER "/etc/resolv.conf"
enum { MAX_SERVERS = 3 };
struct lease {
    struct in_addr ip, mask, gateway;
    char resolver[MAX_SERVERS * (sizeof("nameserver ") + INET_ADDRSTRLEN)];
};

static bool parse(const char *text, struct in_addr *out)
{
    return text && strnlen(text, INET_ADDRSTRLEN) < INET_ADDRSTRLEN &&
           inet_pton(AF_INET, text, out) == 1;
}

static bool usable(struct in_addr addr, const struct lease *lease, bool local)
{
    uint32_t a = ntohl(addr.s_addr);
    // Reject unspecified, loopback, link-local, multicast and reserved addresses.
    if (a < 0x01000000 || a >> 24 == 127 || a >> 16 == 0xa9fe || a >= 0xe0000000)
        return false;
    uint32_t mask = lease->mask.s_addr;
    if ((addr.s_addr ^ lease->ip.s_addr) & mask) return !local;
    uint32_t host = addr.s_addr & ~mask;
    return host && host != ~mask;
}

static bool read_lease(struct lease *lease)
{
    if (!parse(getenv("ip"), &lease->ip) || !parse(getenv("subnet"), &lease->mask))
        return false;
    uint32_t hosts = ~ntohl(lease->mask.s_addr);
    if (!lease->mask.s_addr || hosts < 3 || (hosts & (hosts + 1)) ||
        !usable(lease->ip, lease, true)) return false;

    // Validate every offered address. Install the first on-link router only.
    for (int routers = 1; routers >= 0; --routers) {
        const char *input = getenv(routers ? "router" : "dns");
        char value[MAX_SERVERS * INET_ADDRSTRLEN];
        if (!input || strnlen(input, sizeof value) == sizeof value) return false;
        strcpy(value, input);
        char *tail = value, *word;
        size_t used = 0;
        unsigned count = 0;
        while ((word = strsep(&tail, " "))) {
            struct in_addr addr;
            if (++count > MAX_SERVERS || !parse(word, &addr) ||
                addr.s_addr == lease->ip.s_addr || !usable(addr, lease, routers)) return false;
            if (routers) {
                if (count == 1) lease->gateway = addr;
            } else {
                char numeric[INET_ADDRSTRLEN];
                if (!inet_ntop(AF_INET, &addr, numeric, sizeof numeric)) return false;
                int n = snprintf(lease->resolver + used, sizeof lease->resolver - used,
                                 "nameserver %s\n", numeric);
                if (n <= 0 || (size_t)n >= sizeof lease->resolver - used) return false;
                used += (size_t)n;
            }
        }
    }
    return true;
}

static struct sockaddr ipv4(struct in_addr address)
{
    struct sockaddr_in in = {.sin_family = AF_INET, .sin_addr = address};
    struct sockaddr result;
    _Static_assert(sizeof result == sizeof in, "IPv4 sockaddr size");
    memcpy(&result, &in, sizeof in);
    return result;
}

static bool address(int fd, unsigned long op, struct in_addr value)
{
    struct ifreq req = {.ifr_name = "wlan0"};
    req.ifr_addr = ipv4(value);
    return ioctl(fd, op, &req) == 0;
}

static bool route(int fd, unsigned long op, struct in_addr gateway)
{
    struct rtentry r = {
        .rt_dst = ipv4((struct in_addr){0}),
        .rt_genmask = ipv4((struct in_addr){0}),
        .rt_gateway = ipv4(gateway),
        .rt_flags = RTF_UP | (op == SIOCADDRT ? RTF_GATEWAY : 0),
        .rt_dev = "wlan0"
    };
    return ioctl(fd, op, &r) == 0 || (op == SIOCDELRT && errno == ESRCH);
}

static bool resolver(const char *data)
{
    // The initramfs owns /etc. A rename replaces the entry without following it.
    char path[] = RESOLVER ".XXXXXX";
    int fd = mkostemp(path, O_CLOEXEC);
    if (fd < 0) return false;
    size_t size = strlen(data);
    bool ok = write(fd, data, size) == (ssize_t)size && fchmod(fd, 0644) == 0;
    if (close(fd) == 0 && ok && rename(path, RESOLVER) == 0) return true;
    unlink(path);
    return false;
}

int main(int argc, char **argv)
{
    const char *dev = getenv("interface");
    if (argc != 2 || !dev || strcmp(dev, "wlan0")) return 1;
    bool clear = !strcmp(argv[1], "deconfig");
    struct lease lease = {0};
    if (!clear && ((strcmp(argv[1], "bound") && strcmp(argv[1], "renew")) ||
                   !read_lease(&lease))) return 1;

    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return 1;
    struct in_addr zero = {0};
    bool removed = route(fd, SIOCDELRT, zero);
    bool ok = !clear && removed && address(fd, SIOCSIFADDR, lease.ip) &&
              address(fd, SIOCSIFNETMASK, lease.mask) &&
              route(fd, SIOCADDRT, lease.gateway) && resolver(lease.resolver);
    if (!ok) {
        // Clean up a partial apply as well as normal udhcpc deconfiguration.
        if (!clear) route(fd, SIOCDELRT, zero);
        bool empty = address(fd, SIOCSIFADDR, zero) || errno == EADDRNOTAVAIL;
        bool cleared = resolver("");
        ok = clear && removed && empty && cleared;
    }
    close(fd);
    return ok ? 0 : 1;
}
