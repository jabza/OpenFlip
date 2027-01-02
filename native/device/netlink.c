/* The questions for the kernel that systemd-networkd does not answer: take a
 * link away, let nothing out beside a tunnel, when the tunnel's server
 * answered last, and where that server is now. Each waits at most 0.2 s for an answer that the kernel
 * gives at once. */
#define _GNU_SOURCE
#include "internal.h"
#include <arpa/inet.h>
#include <errno.h>
#include <linux/fib_rules.h>
#include <linux/genetlink.h>
#include <linux/rtnetlink.h>
#include <linux/wireguard.h>
#include <net/if.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

struct ask { struct nlmsghdr h; char body[1024]; };
typedef void answer(const struct nlmsghdr *h, void *out);

static void *put(struct ask *a, int type, const void *data, size_t size)
{
    struct nlattr *at = (void *)((char *)a + NLMSG_ALIGN(a->h.nlmsg_len));
    at->nla_type = (unsigned short)type;
    at->nla_len = (unsigned short)(NLA_HDRLEN + size);
    if (size) memcpy((char *)at + NLA_HDRLEN, data, size);
    a->h.nlmsg_len = NLMSG_ALIGN(a->h.nlmsg_len) + NLA_ALIGN(at->nla_len);
    return at;
}

static void *nest(struct ask *a, int type) { return put(a, type | NLA_F_NESTED, NULL, 0); }
static void close_nest(struct ask *a, struct nlattr *at)
{
    at->nla_len = (unsigned short)((char *)a + a->h.nlmsg_len - (char *)at);
}

static int talk(int protocol, struct ask *a, answer *read_it, void *out)
{
    _Alignas(struct nlmsghdr) char text[16384];
    int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, protocol), rc = 1;
    if (fd < 0) return -errno;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &(struct timeval){.tv_usec = 200000}, sizeof(struct timeval));
    if (send(fd, a, a->h.nlmsg_len, 0) < 0) rc = -errno;
    while (rc > 0) {
        ssize_t n = recv(fd, text, sizeof text, 0);
        if (n <= 0) rc = n < 0 ? -errno : -EIO;
        for (char *at = text; rc > 0 && text + n - at >= NLMSG_HDRLEN;) {
            struct nlmsghdr *h = (void *)at;
            if (h->nlmsg_len < (unsigned)NLMSG_HDRLEN || h->nlmsg_len > (size_t)(text + n - at)) break;
            at += NLMSG_ALIGN(h->nlmsg_len);
            if (h->nlmsg_type == NLMSG_DONE) rc = 0;
            else if (h->nlmsg_type == NLMSG_ERROR)
                rc = h->nlmsg_len < NLMSG_LENGTH(sizeof(struct nlmsgerr)) ? -EIO :
                     ((struct nlmsgerr *)NLMSG_DATA(h))->error;
            else if (read_it) read_it(h, out);
        }
    }
    close(fd);
    explicit_bzero(text, sizeof text);  /* the kernel also sends the private key */
    return rc;
}

/* The attributes in size bytes at p, one after the other. */
static const struct nlattr *step(const char **p, size_t *size)
{
    const struct nlattr *at = (const void *)*p;
    if (*size < NLA_HDRLEN || at->nla_len < NLA_HDRLEN || at->nla_len > *size) return NULL;
    size_t whole = ((size_t)at->nla_len + 3) & ~(size_t)3;
    if (whole > *size) whole = *size;
    *p += whole;
    *size -= whole;
    return at;
}
#define EACH(at, from, bytes) \
    for (const char *p_##at = (from), *q_##at = p_##at; q_##at; q_##at = NULL) \
    for (size_t n_##at = (bytes); (at = step(&p_##at, &n_##at));)
#define TYPE(at) ((at)->nla_type & NLA_TYPE_MASK)
#define INSIDE(at, outer) EACH(at, (const char *)(outer) + NLA_HDRLEN, (size_t)(outer)->nla_len - NLA_HDRLEN)

int link_delete(const char *interface)
{
    struct ask a = {.h = {.nlmsg_len = NLMSG_LENGTH(sizeof(struct ifinfomsg)), .nlmsg_type = RTM_DELLINK,
                          .nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK}};
    put(&a, IFLA_IFNAME, interface, strlen(interface) + 1);
    return talk(NETLINK_ROUTE, &a, NULL, NULL);
}

enum { NEIGHBOURS = 103, BELOW, NOWHERE };  /* our rules by their priority */

static int rule(int family, int kind, uint32_t priority, const char *through)
{
    struct ask a = {.h = {.nlmsg_len = NLMSG_LENGTH(sizeof(struct fib_rule_hdr)), .nlmsg_type = (unsigned short)kind,
                          .nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK}};
    struct fib_rule_hdr *h = NLMSG_DATA(&a.h);
    h->family = (unsigned char)family;
    put(&a, FRA_PRIORITY, &priority, sizeof priority);
    if (kind == RTM_NEWRULE) {
        a.h.nlmsg_flags |= NLM_F_CREATE | NLM_F_EXCL;
        h->action = priority == NOWHERE ? FR_ACT_UNREACHABLE : FR_ACT_TO_TBL;
        h->table = priority == NOWHERE ? RT_TABLE_UNSPEC : RT_TABLE_MAIN;
        /* networkd takes away every rule it didn't make, but for the kernel's. */
        put(&a, FRA_PROTOCOL, &(uint8_t){RTPROT_KERNEL}, 1);
        if (priority == NEIGHBOURS) put(&a, FRA_SUPPRESS_PREFIXLEN, &(uint32_t){0}, 4);
        if (priority == BELOW) put(&a, FRA_OIFNAME, through, strlen(through) + 1);
        if (priority == NOWHERE) {
            h->flags = FIB_RULE_INVERT;
            put(&a, FRA_FWMARK, &(uint32_t){TUNNEL_MARK}, 4);
        }
    }
    int rc = talk(NETLINK_ROUTE, &a, NULL, NULL);
    return rc == -EEXIST ? 0 : rc;
}

static void drop_rule(int family, uint32_t priority)
{
    for (int i = 0; i < 4 && rule(family, RTM_DELRULE, priority, NULL) >= 0; i++) {}
}

/* Closed: what is not the tunnel's own traffic, and found no way by networkd's
 * rules for the tunnel, 100 to 102, goes nowhere. It doesn't fall through to
 * the ordinary routes, whether the tunnel is there or not. Two ways stay open.
 * The same network: without it the kernel refuses the router's own address and
 * with that the route of Wi-Fi. And THROUGH, the network below the tunnel, for
 * who asks for exactly that one, as systemd-resolved does for the server's name. */
int tunnel_guard(bool closed, const char *through)
{
    static const int families[] = {AF_INET, AF_INET6};
    int first = 0;
    for (int i = 0; i < 2; i++) {
        int family = families[i], rc = closed ? rule(family, RTM_NEWRULE, NEIGHBOURS, NULL) : 0;
        if (closed && rc >= 0) rc = rule(family, RTM_NEWRULE, NOWHERE, NULL);
        if (rc < 0 && !first) first = rc;
        drop_rule(family, BELOW);
        if (closed && through) rule(family, RTM_NEWRULE, BELOW, through);
        if (!closed) drop_rule(family, NOWHERE), drop_rule(family, NEIGHBOURS);
    }
    return first;
}

static void family_id(const struct nlmsghdr *h, void *out)
{
    const struct nlattr *at;
    if (h->nlmsg_len < NLMSG_LENGTH(GENL_HDRLEN)) return;
    EACH(at, (const char *)NLMSG_DATA(h) + GENL_HDRLEN, h->nlmsg_len - NLMSG_LENGTH(GENL_HDRLEN))
        if (TYPE(at) == CTRL_ATTR_FAMILY_ID && at->nla_len >= NLA_HDRLEN + 2)
            memcpy(out, (const char *)at + NLA_HDRLEN, 2);
}

static int wireguard(struct ask *a, int command, int flags, const char *interface)
{
    uint16_t family = 0;
    struct ask who = {.h = {.nlmsg_len = NLMSG_LENGTH(GENL_HDRLEN), .nlmsg_type = GENL_ID_CTRL,
                            .nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK}};
    *(struct genlmsghdr *)NLMSG_DATA(&who.h) = (struct genlmsghdr){.cmd = CTRL_CMD_GETFAMILY, .version = 1};
    put(&who, CTRL_ATTR_FAMILY_NAME, WG_GENL_NAME, sizeof WG_GENL_NAME);
    int rc = talk(NETLINK_GENERIC, &who, family_id, &family);
    if (rc < 0 || !family) return rc < 0 ? rc : -ENOENT;
    *a = (struct ask){.h = {.nlmsg_len = NLMSG_LENGTH(GENL_HDRLEN), .nlmsg_type = family,
                            .nlmsg_flags = (unsigned short)(NLM_F_REQUEST | flags)}};
    *(struct genlmsghdr *)NLMSG_DATA(&a->h) = (struct genlmsghdr){.cmd = (unsigned char)command,
                                                                 .version = WG_GENL_VERSION};
    put(a, WGDEVICE_A_IFNAME, interface, strlen(interface) + 1);
    return 0;
}

static void newest_handshake(const struct nlmsghdr *h, void *out)
{
    const struct nlattr *device, *peer, *at;
    int64_t when, *newest = out;
    if (h->nlmsg_len < NLMSG_LENGTH(GENL_HDRLEN)) return;
    EACH(device, (const char *)NLMSG_DATA(h) + GENL_HDRLEN, h->nlmsg_len - NLMSG_LENGTH(GENL_HDRLEN)) {
        if (TYPE(device) != WGDEVICE_A_PEERS) continue;
        INSIDE(peer, device)
            INSIDE(at, peer) {
                if (TYPE(at) != WGPEER_A_LAST_HANDSHAKE_TIME || at->nla_len < NLA_HDRLEN + sizeof when) continue;
                memcpy(&when, (const char *)at + NLA_HDRLEN, sizeof when);  /* a __kernel_timespec */
                if (when > *newest) *newest = when;
            }
    }
}

int64_t tunnel_handshake(const char *interface)
{
    struct ask a;
    int64_t newest = 0;
    int rc = wireguard(&a, WG_CMD_GET_DEVICE, NLM_F_DUMP, interface);
    if (rc >= 0) rc = talk(NETLINK_GENERIC, &a, newest_handshake, &newest);
    return rc < 0 ? rc : newest;
}

int tunnel_endpoint(const char *interface, const uint8_t key[32], int family, const void *address, uint16_t port)
{
    struct ask a;
    struct sockaddr_in v4 = {.sin_family = AF_INET, .sin_port = htons(port)};
    struct sockaddr_in6 v6 = {.sin6_family = AF_INET6, .sin6_port = htons(port)};
    uint32_t only = WGPEER_F_UPDATE_ONLY;
    if (family == AF_INET) memcpy(&v4.sin_addr, address, sizeof v4.sin_addr);
    else memcpy(&v6.sin6_addr, address, sizeof v6.sin6_addr);
    int rc = wireguard(&a, WG_CMD_SET_DEVICE, NLM_F_ACK, interface);
    if (rc < 0) return rc;
    struct nlattr *peers = nest(&a, WGDEVICE_A_PEERS), *peer = nest(&a, 0);
    put(&a, WGPEER_A_PUBLIC_KEY, key, 32);
    put(&a, WGPEER_A_FLAGS, &only, sizeof only);
    if (family == AF_INET) put(&a, WGPEER_A_ENDPOINT, &v4, sizeof v4);
    else put(&a, WGPEER_A_ENDPOINT, &v6, sizeof v6);
    close_nest(&a, peer);
    close_nest(&a, peers);
    return talk(NETLINK_GENERIC, &a, NULL, NULL);
}
