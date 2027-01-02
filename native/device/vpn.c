/* One WireGuard tunnel at a time. The kernel does the work, systemd-networkd
 * sets it up from files below /run, and this module writes those files from
 * the configuration that a VPN provider hands out (wg-quick's .conf).
 *
 * Nothing of a configuration is copied unseen: each value is read, checked
 * and printed again. Names, servers and keys never reach the journal. */
#define _GNU_SOURCE
#include "internal.h"
#include "client.h"
#include "radio.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <grp.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define LINK "vpn0"
#define NETDEV NETWORK_DIR "/40-openflip-vpn.netdev"
#define NETFILE NETWORK_DIR "/40-openflip-vpn.network"
#define WIFI_DROPIN NETWORK_DIR "/50-openflip-wlan0.network.d"
#define NETWORK "org.freedesktop.network1"
#define RESOLVE "org.freedesktop.resolve1"
#define TEXT_OF(number) #number
#define TEXT(number) TEXT_OF(number)
#define MARK TEXT(TUNNEL_MARK)
#define TABLE "51820"

enum { CONFIG_MAX = 4096, PEERS = 8, LINES = 64, NAME = 33, CHECK_MS = 10000, LINK_MS = 1000, FIRST_MS = 2000,
       SLOW_MS = 60000, TRIES = 6, FRESH_S = 180 };

struct peer { uint8_t key[32]; char host[254]; uint16_t port; bool keyed, resolved; sd_bus_slot *question; };
struct tunnel {
    FILE *netdev, *network;     /* what becomes of it */
    struct peer peers[PEERS];
    unsigned count;
    int mtu, probe_family;
    unsigned char probe[16];    /* an address behind the tunnel */
    bool private, address, dns, full[2];
};

static struct {
    char want[NAME], have[NAME];    /* switched on, and in networkd's files */
    struct tunnel now;
    bool again;                     /* the same name has a new configuration */
    sd_bus_slot *reload;
    sd_event_source *timer;
    const char *network;
    unsigned tries;
    int guarded;                    /* 1 closed, 0 open, -1 as an earlier run left it */
    char through[16];
} vpn = {.guarded = -1};

/* ---- the configuration ---- */

static bool key_decode(const char *text, uint8_t out[32])
{
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint32_t bits = 0;
    unsigned have = 0, n = 0;
    if (strlen(text) != 44 || text[43] != '=') return false;
    for (int i = 0; i < 43; i++) {
        const char *at = strchr(digits, text[i]);
        if (!at) return false;
        bits = bits << 6 | (uint32_t)(at - digits);
        if ((have += 6) >= 8) out[n++] = (uint8_t)(bits >> (have -= 8));
    }
    return n == 32 && !(bits & 3);
}

static bool decimal(const char *text, int min, int max, int *out)
{
    size_t n = strlen(text);
    if (!n || n > 5 || text[strspn(text, "0123456789")]) return false;
    *out = atoi(text);
    return *out >= min && *out <= max;
}

/* "address" or "address/prefix", printed again in the kernel's spelling. */
static int address(char *text, char out[INET6_ADDRSTRLEN], unsigned char binary[16], int *prefix)
{
    char *slash = strchr(text, '/');
    if (slash) *slash++ = 0;
    int family = strchr(text, ':') ? AF_INET6 : AF_INET, longest = family == AF_INET ? 32 : 128;
    memset(binary, 0, 16);
    if (inet_pton(family, text, binary) != 1 || !inet_ntop(family, binary, out, INET6_ADDRSTRLEN)) return 0;
    *prefix = longest;
    return slash && !decimal(slash, 0, longest, prefix) ? 0 : family;
}

static bool host_name(const char *text)
{
    size_t n = strlen(text);
    return n && n < 254 && isalnum((unsigned char)*text) &&
           !text[strspn(text, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_")];
}

static const char *endpoint(struct tunnel *t, struct peer *p, char *text)
{
    static const char wrong[] = "the server is not NAME:PORT, ADDRESS:PORT or [ADDRESS]:PORT";
    char shown[INET6_ADDRSTRLEN], *colon = strrchr(text, ':');
    unsigned char binary[16];
    int port, prefix;
    if (!colon || !decimal(colon + 1, 1, 65535, &port)) return wrong;
    *colon = 0;
    size_t n = strlen(text);
    bool six = n > 2 && *text == '[' && text[n - 1] == ']';
    if (six) text[n - 1] = 0, text++;
    if (strchr(text, '/') || (strchr(text, ':') && !six)) return wrong;
    if (address(text, shown, binary, &prefix)) {
        fprintf(t->netdev, strchr(shown, ':') ? "Endpoint=[%s]:%d\n" : "Endpoint=%s:%d\n", shown, port);
        return NULL;
    }
    /* Digits alone are a broken address, no name. */
    if (six || !host_name(text) || !text[strspn(text, "0123456789.")]) return wrong;
    strcpy(p->host, text);
    p->port = (uint16_t)port;
    return NULL;
}

static void probe(struct tunnel *t, int family, const unsigned char binary[16])
{
    static const unsigned char none[16];
    if (t->probe_family || !memcmp(binary, none, 16)) return;
    t->probe_family = family;
    memcpy(t->probe, binary, 16);
}

/* Address, DNS and AllowedIPs are lists with commas. */
static const char *each(struct tunnel *t, const char *key, char *list)
{
    for (char *item; (item = strsep(&list, ","));) {
        char shown[INET6_ADDRSTRLEN];
        unsigned char binary[16];
        int prefix;
        item += strspn(item, " \t");
        item[strcspn(item, " \t")] = 0;
        bool dns = !strcmp(key, "DNS");
        if (dns && host_name(item) && item[strspn(item, "0123456789.")]) {
            fprintf(t->network, "Domains=%s\n", item);
            continue;
        }
        if (dns && strchr(item, '/')) return "a name server is not an address";
        int family = address(item, shown, binary, &prefix);
        if (!family) return "not an address";
        if (dns) {
            fprintf(t->network, "DNS=%s\n", shown);
            probe(t, family, binary);
            t->dns = true;
        } else if (!strcmp(key, "Address")) {
            fprintf(t->network, "Address=%s/%d\n", shown, prefix);
            t->address = true;
        } else {
            fprintf(t->netdev, "AllowedIPs=%s/%d\n", shown, prefix);
            probe(t, family, binary);
            /* Some providers write "everything" as two halves. */
            if (prefix <= 1) t->full[family == AF_INET6] = true;
        }
    }
    return NULL;
}

static const char *setting(struct tunnel *t, bool interface, const char *key, char *value)
{
    static const char *const commands[] = {"PreUp", "PostUp", "PreDown", "PostDown", NULL};
    struct peer *p = t->count ? t->peers + t->count - 1 : NULL;
    uint8_t binary[32];
    const char *wrong = NULL;
    int n;
#define IS(text) (!strcasecmp(key, text))
    for (int i = 0; commands[i]; i++)
        if (IS(commands[i])) return "commands are not allowed";
    if (!*value) return IS("AllowedIPs") && !interface ? NULL : "no value";
    if (interface && IS("PrivateKey")) {
        if (t->private || !key_decode(value, binary)) wrong = "the private key is not valid";
        else fprintf(t->netdev, "PrivateKey=%s\n", value);
        t->private = true;
    } else if (interface && IS("Address")) return each(t, "Address", value);
    else if (interface && IS("DNS")) return each(t, "DNS", value);
    else if (interface && IS("MTU")) return decimal(value, 576, 9000, &t->mtu) ? NULL : "MTU: 576 to 9000";
    else if (interface && IS("ListenPort")) {
        if (!decimal(value, 0, 65535, &n)) return "not a port";
        fprintf(t->netdev, "ListenPort=%d\n", n);
    } else if (!interface && IS("PublicKey")) {
        if (p->keyed || !key_decode(value, p->key)) return "the public key is not valid";
        p->keyed = true;
        fprintf(t->netdev, "PublicKey=%s\n", value);
    } else if (!interface && IS("PresharedKey")) {
        if (!key_decode(value, binary)) wrong = "the preshared key is not valid";
        else fprintf(t->netdev, "PresharedKey=%s\n", value);
    } else if (!interface && IS("AllowedIPs")) return each(t, "AllowedIPs", value);
    else if (!interface && IS("Endpoint")) return p->port ? "two servers" : endpoint(t, p, value);
    else if (!interface && IS("PersistentKeepalive")) {
        if (!strcasecmp(value, "off")) return NULL;
        if (!decimal(value, 0, 65535, &n)) return "not a number of seconds";
        fprintf(t->netdev, "PersistentKeepalive=%d\n", n);
    } else return "unknown setting";
#undef IS
    explicit_bzero(binary, sizeof binary);
    return wrong;
}

static const char *line_read(struct tunnel *t, char *line, int *section)
{
    line[strcspn(line, "#")] = 0;
    line += strspn(line, " \t");
    for (size_t n = strlen(line); n && strchr(" \t\r", line[n - 1]);) line[--n] = 0;
    for (const char *c = line; *c; c++)
        if ((unsigned char)*c < ' ' && *c != '\t') return "a control character";
    if (!*line) return NULL;
    if (!strcasecmp(line, "[Interface]")) {
        if (*section) return "[Interface] comes first, and once";
        *section = 1;
        return NULL;
    }
    if (t->count && !t->peers[t->count - 1].keyed && *line == '[') return "the peer before has no public key";
    if (!strcasecmp(line, "[Peer]")) {
        if (!*section) return "[Interface] comes first";
        if (t->count == PEERS) return "more than 8 peers";
        *section = 2;
        t->count++;
        fputs("\n[WireGuardPeer]\n", t->netdev);
        return NULL;
    }
    char *value = strchr(line, '=');
    if (!value || !*section) return "not a WireGuard configuration";
    line[strcspn(line, " \t=")] = 0;
    *value++ = 0;
    return setting(t, *section == 1, line, value + strspn(value, " \t"));
}

/* 0 and both files as text, or -EINVAL and the reason. */
static int parse(const char *config, struct tunnel *t, char **netdev, char **network, char why[96])
{
    size_t size[2];
    int section = 0, number = 0;
    const char *wrong = NULL;
    char *copy = strdup(config), *rest = copy;
    memset(t, 0, sizeof *t);
    *netdev = *network = NULL;
    t->mtu = 1420;
    t->netdev = open_memstream(netdev, &size[0]);
    t->network = open_memstream(network, &size[1]);
    if (!copy || !t->netdev || !t->network) abort();
    fputs("[NetDev]\nName=" LINK "\nKind=wireguard\n\n[WireGuard]\nFirewallMark=" MARK "\nRouteTable=" TABLE "\n",
          t->netdev);
    fputs("[Match]\nName=" LINK "\n\n[Network]\nLinkLocalAddressing=no\nIPv6AcceptRA=no\nLLMNR=no\n"
          "MulticastDNS=no\n", t->network);
    if (strlen(config) > CONFIG_MAX) wrong = "larger than 4 KB";
    for (char *line; !wrong && (line = strsep(&rest, "\n"));) {
        number++;
        wrong = line_read(t, line, &section);
    }
    if (wrong) snprintf(why, 96, "line %d: %s", number, wrong);
    else if (!t->private || !t->address || !t->count || !t->peers[t->count - 1].keyed) {
        wrong = "";
        snprintf(why, 96, "a private key, an address or a peer with its public key is missing");
    }
    /* Names are asked through the tunnel alone. */
    if (t->dns) fputs("Domains=~.\n", t->network);
    fprintf(t->network, "\n[Link]\nMTUBytes=%d\nRequiredForOnline=no\n", t->mtu);
    /* As wg-quick does it: what is not the tunnel's own traffic asks the
     * tunnel's table, except for neighbours, which the main table knows
     * without its default route. The hotspot's devices go out as they would
     * without a tunnel. */
    fputs("\n[RoutingPolicyRule]\nPriority=100\nIncomingInterface=ap0\nTable=main\n"
          "\n[RoutingPolicyRule]\nPriority=101\nFamily=both\nTable=main\nSuppressPrefixLength=0\n"
          "\n[RoutingPolicyRule]\nPriority=102\nFamily=both\nFirewallMark=" MARK "\nInvertRule=yes\nTable=" TABLE "\n",
          t->network);
    /* A tunnel for all of one protocol must not leave the other one open. */
    if (t->full[0] != t->full[1])
        fprintf(t->network, "\n[Route]\nDestination=%s\nType=unreachable\nTable=" TABLE "\nMetric=4096\n",
                t->full[0] ? "::/0" : "0.0.0.0/0");
    bool good = !ferror(t->netdev) && !ferror(t->network);
    if (fclose(t->netdev) || fclose(t->network) || !good) abort(); /* out of memory */
    t->netdev = t->network = NULL;
    explicit_bzero(copy, strlen(config));
    free(copy);
    return wrong ? -EINVAL : 0;
}

static void wipe(char *text)
{
    if (text) explicit_bzero(text, strlen(text));
    free(text);
}

/* ---- kept configurations ---- */

static bool good_name(const char *name)
{
    size_t n = strlen(name);
    if (!n || n >= NAME) return false;
    for (const char *c = name; *c; c++)
        if ((unsigned char)*c < ' ' || *c == 0x7f || *c == '/') return false;
    return true;
}

/* Everything but plain letters and digits as %XX. */
static void config_path(struct device *d, const char *name, char out[512])
{
    char file[16 + 3 * NAME] = "vpn/", *to = file + 4;
    for (; *name; name++)
        to += sprintf(to, isalnum((unsigned char)*name) && !(*name & 0x80) ? "%c" : "%%%02X", (unsigned char)*name);
    strcpy(to, ".conf");
    kept_path(d, file, out);
}

static bool config_name(const char *file, char out[NAME])
{
    size_t n = 0;
    unsigned c;
    const char *end = strrchr(file, '.');
    if (!end || strcmp(end, ".conf")) return false;
    for (; file < end && n < NAME - 1; out[n++] = (char)c)
        if (*file != '%') c = (unsigned char)*file++;
        else if (sscanf(file, "%%%2X", &c) == 1) file += 3;
        else return false;
    out[n] = 0;
    return file == end && good_name(out);
}

int vpn_list(struct device *d, sd_bus_message *reply)
{
    char path[512], name[NAME];
    kept_path(d, "vpn", path);
    struct dirent **files;
    int n = scandir(path, &files, NULL, alphasort), rc = sd_bus_message_open_container(reply, 'a', "(sb)");
    for (int i = 0; i < n; i++) {
        if (rc >= 0 && config_name(files[i]->d_name, name))
            rc = sd_bus_message_append(reply, "(sb)", name, (int)!strcmp(name, vpn.want));
        free(files[i]);
    }
    if (n >= 0) free(files);
    return rc < 0 ? rc : sd_bus_message_close_container(reply);
}

/* ---- the tunnel ---- */

static void apply(struct device *d);

static void drop_questions(void)
{
    for (int i = 0; i < PEERS; i++) vpn.now.peers[i].question = sd_bus_slot_unref(vpn.now.peers[i].question);
}

static int reloaded(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)m; (void)error;   /* not running: it reads the files when it starts */
    vpn.reload = sd_bus_slot_unref(vpn.reload);
    apply(data);
    return 0;
}

/* Reads and checks the kept file. The texts are the caller's to wipe. */
static int load(struct device *d, const char *name, char **netdev, char **network)
{
    char path[512], config[CONFIG_MAX + 2], why[96];
    *netdev = *network = NULL;
    config_path(d, name, path);
    ssize_t n = file_read(path, config, sizeof config);
    drop_questions();
    int rc = n < 0 ? (int)n : parse(config, &vpn.now, netdev, network, why);
    explicit_bzero(config, sizeof config);
    return rc;
}

static int write_files(struct device *d, const char *name)
{
    char *netdev, *network;
    struct group *networkd = getgrnam("systemd-network");
    unsigned group = networkd ? networkd->gr_gid : 0;
    int rc = load(d, name, &netdev, &network);
    public_dir(NETWORK_DIR);
    /* Wi-Fi asks its own name server for everything as well. Now only for the
     * tunnel's server, as resolved answers nothing else for a link that is
     * no default, not even to who asks for that link. */
    if (rc >= 0 && vpn.now.dns) {
        char text[64 + PEERS * 264] = "[Network]\nDomains=\nDNSDefaultRoute=no\n";
        size_t n = strlen(text);
        for (unsigned i = 0; i < vpn.now.count; i++)
            if (vpn.now.peers[i].host[0]) n += (size_t)sprintf(text + n, "Domains=~%s\n", vpn.now.peers[i].host);
        public_dir(WIFI_DROPIN);
        rc = file_write(WIFI_DROPIN "/vpn.conf", text, n, group, false);
    }
    if (rc >= 0) rc = file_write(NETFILE, network, strlen(network), group, false);
    if (rc >= 0) rc = file_write(NETDEV, netdev, strlen(netdev), group, false);
    wipe(netdev);
    wipe(network);
    return rc;
}

static void remove_files(void)
{
    unlink(NETDEV);
    unlink(NETFILE);
    unlink(WIFI_DROPIN "/vpn.conf");
    rmdir(WIFI_DROPIN);
}

/* Switched on, everything stays inside from this moment, whether there's a
 * tunnel, none yet or none at all. Only a tunnel for some addresses lets the
 * others by. */
static void guard(void)
{
    bool some = vpn.want[0] && !strcmp(vpn.have, vpn.want) && vpn.now.count && !vpn.now.full[0] && !vpn.now.full[1];
    int closed = vpn.want[0] && !some;
    const char *through = closed && vpn.network && if_nametoindex(LINK) ? vpn.network : "";
    if (vpn.guarded == closed && !strcmp(vpn.through, through)) return;
    int rc = tunnel_guard(closed, *through ? through : NULL);
    if (rc < 0) note("vpn: closing the way around: %s", strerror(-rc));
    vpn.guarded = rc < 0 ? -1 : closed;
    snprintf(vpn.through, sizeof vpn.through, "%s", through);
}

/* One step towards what is wanted. networkd has to see the old tunnel gone
 * before the next one, so the next step waits for its answer. */
static void apply(struct device *d)
{
    if (vpn.reload) return;
    if (vpn.have[0] && (vpn.again || strcmp(vpn.have, vpn.want))) {
        vpn.have[0] = 0;
        vpn.again = false;
        vpn.network = NULL;
        guard();
        drop_questions();
        timer_stop(vpn.timer);
        remove_files();
        int rc = link_delete(LINK);
        if (rc < 0 && rc != -ENODEV) note("vpn: interface: %s", strerror(-rc));
    } else if (vpn.want[0] && !vpn.have[0]) {
        int rc = write_files(d, vpn.want);
        if (rc < 0) {
            note("vpn: not set up: %s", strerror(-rc));
            remove_files();
            state_int(d, "vpn", DEVICE_FAILED);
            return;
        }
        strcpy(vpn.have, vpn.want);
        vpn.network = NULL;
        guard();
        state_int(d, "vpn", DEVICE_STARTING);
    } else {
        vpn_check(d);
        return;
    }
    if (sd_bus_call_method_async(d->bus, &vpn.reload, NETWORK, "/org/freedesktop/network1", NETWORK ".Manager",
                                 "Reload", reloaded, d, NULL) < 0)
        state_int(d, "vpn", vpn.want[0] ? DEVICE_FAILED : DEVICE_OFF);
}

/* WireGuard says nothing until somebody sends. One byte to nobody will do. */
static void knock(void)
{
    struct sockaddr_in v4 = {.sin_family = AF_INET, .sin_port = htons(9), .sin_addr.s_addr = htonl(0xc0000201)};
    struct sockaddr_in6 v6 = {.sin6_family = AF_INET6, .sin6_port = htons(9)};
    bool six = vpn.now.probe_family == AF_INET6;
    if (six) memcpy(&v6.sin6_addr, vpn.now.probe, 16);
    else if (vpn.now.probe_family) memcpy(&v4.sin_addr, vpn.now.probe, 4);
    int fd = socket(six ? AF_INET6 : AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return;
    /* Without the link it must not go anywhere else. */
    if (!setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, LINK, sizeof LINK) &&
        !connect(fd, six ? (void *)&v6 : (void *)&v4, six ? sizeof v6 : sizeof v4))
        send(fd, "", 1, MSG_NOSIGNAL);
    close(fd);
}

static int resolved(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct peer *p = data;
    int32_t index, family;
    const void *address;
    size_t size;
    p->question = sd_bus_slot_unref(p->question);
    if (sd_bus_message_is_method_error(m, NULL) || sd_bus_message_enter_container(m, 'a', "(iiay)") < 0 ||
        sd_bus_message_enter_container(m, 'r', "iiay") <= 0 ||
        sd_bus_message_read(m, "ii", &index, &family) < 0 ||
        sd_bus_message_read_array(m, 'y', &address, &size) < 0 ||
        size != (family == AF_INET ? 4u : family == AF_INET6 ? 16u : 0u)) return 0;
    /* The link may still be on its way. The next look asks again. */
    p->resolved = tunnel_endpoint(LINK, p->key, family, address, p->port) >= 0;
    if (p->resolved) knock();
    return 0;
}

/* networkd would look the server up through the tunnel that needs it. Ask
 * the network below the tunnel instead. */
static void find_servers(struct device *d)
{
    for (unsigned i = 0; i < vpn.now.count; i++) {
        struct peer *p = vpn.now.peers + i;
        if (!p->host[0] || p->resolved || p->question) continue;
        sd_bus_call_method_async(d->bus, &p->question, RESOLVE, "/org/freedesktop/resolve1", RESOLVE ".Manager",
                                 "ResolveHostname", resolved, p, "isit", (int)if_nametoindex(vpn.network), p->host,
                                 AF_UNSPEC, UINT64_C(0));
    }
}

static bool servers_known(void)
{
    for (unsigned i = 0; i < vpn.now.count; i++)
        if (vpn.now.peers[i].host[0] && !vpn.now.peers[i].resolved) return false;
    return true;
}

static int check(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now;
    struct device *d = data;
    if (!vpn.have[0] || !vpn.network) return 0;
    unsigned wait = vpn.tries < TRIES ? CHECK_MS : SLOW_MS;
    /* Nobody sees the answer on a dark screen. */
    if (!lights_dark(d)) {
        if (!vpn.tries) wait = FIRST_MS;    /* the link is only just there */
        else if (servers_known()) {
            int64_t age = time(NULL) - tunnel_handshake(LINK);
            if (age <= FRESH_S && age >= -FRESH_S) {
                state_int(d, "vpn", DEVICE_ONLINE);
                return 0;       /* and no more looking until the network changes */
            }
        }
        guard();
        find_servers(d);
        knock();
        if (vpn.tries < TRIES && ++vpn.tries == TRIES) state_int(d, "vpn", DEVICE_FAILED);
    }
    timer_arm(d, &vpn.timer, wait, check);
    return 0;
}

void vpn_check(struct device *d)
{
    if (vpn.reload) return;
    if (!vpn.have[0]) {
        if (!vpn.want[0]) state_int(d, "vpn", DEVICE_OFF);
        return;
    }
    const char *network = radio_network(d);
    if (network == vpn.network || (network && vpn.network && !strcmp(network, vpn.network))) return;
    vpn.network = network;
    vpn.tries = 0;
    timer_stop(vpn.timer);
    for (int i = 0; i < PEERS; i++) vpn.now.peers[i].resolved = false;
    drop_questions();
    state_int(d, "vpn", network ? DEVICE_JOINING : DEVICE_STARTING);
    guard();
    if (!network) return;
    find_servers(d);
    timer_arm(d, &vpn.timer, LINK_MS, check);
}

static void want(struct device *d, const char *name)
{
    snprintf(vpn.want, sizeof vpn.want, "%s", name);
    setting_set_string(d, "vpn", name);
    state_string(d, "vpn_name", name);
    emit_changed(d, "VpnChanged");
    guard();
    apply(d);
}

int vpn_switch(struct device *d, const char *name, bool on)
{
    char path[512];
    if (!good_name(name)) return -EINVAL;
    config_path(d, name, path);
    if (access(path, F_OK)) return -ENOENT;
    if (on) want(d, name);
    else if (!strcmp(vpn.want, name)) want(d, "");
    return 0;
}

int vpn_add(struct device *d, const char *name, const char *config, char why[96])
{
    struct tunnel t;
    char path[512], *netdev, *network;
    *why = 0;
    if (!good_name(name)) {
        strcpy(why, "name: 1 to 32 bytes without /");
        return -EINVAL;
    }
    int rc = parse(config, &t, &netdev, &network, why);
    wipe(netdev);
    wipe(network);
    if (rc < 0) return rc;
    kept_path(d, "vpn", path);
    if (mkdir(path, 0700) && errno != EEXIST) return -errno;
    config_path(d, name, path);
    if ((rc = file_write(path, config, strlen(config), 0, true)) < 0) return rc;
    emit_changed(d, "VpnChanged");
    if (!strcmp(vpn.want, name)) {
        vpn.again = vpn.have[0] != 0;
        apply(d);
    }
    return 0;
}

int vpn_forget(struct device *d, const char *name)
{
    char path[512];
    if (!good_name(name)) return -EINVAL;
    config_path(d, name, path);
    if (unlink(path)) return -errno;
    if (!strcmp(vpn.want, name)) want(d, "");
    else emit_changed(d, "VpnChanged");
    return 0;
}

int vpn_start(struct device *d)
{
    char *netdev = NULL, *network = NULL;
    if (!setting_string(d, "vpn", vpn.want, sizeof vpn.want)) vpn.want[0] = 0;
    state_string(d, "vpn_name", vpn.want);
    if (!access(NETDEV, F_OK)) {
        /* This service restarted. The tunnel it left behind goes on, so that
         * nothing gets out beside it meanwhile. */
        bool goes_on = vpn.want[0] && load(d, vpn.want, &netdev, &network) >= 0;
        strcpy(vpn.have, goes_on ? vpn.want : "?");
        wipe(netdev);
        wipe(network);
        state_int(d, "vpn", DEVICE_STARTING);
    }
    guard();
    apply(d);
    return 0;
}
