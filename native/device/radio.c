/* Which radio services run, mobile data and the time of day.
 *
 * Nothing transmits until somebody asked for it with SetRadio. The units
 * pull in the modem, its storage service and the Wi-Fi and Bluetooth
 * processor, and let go of them in the reverse order. Errors name neither
 * the network, the SIM nor an address. */
#define _GNU_SOURCE
#include "internal.h"
#include "radio.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <sys/timex.h>
#include <time.h>
#include <unistd.h>

#define SYSTEMD "org.freedesktop.systemd1"
#define SYSTEMD_PATH "/org/freedesktop/systemd1"
#define SYSTEMD_MANAGER SYSTEMD ".Manager"
#define PROPERTIES "org.freedesktop.DBus.Properties"
#define OBJECTS "org.freedesktop.DBus.ObjectManager"
#define MM "org.freedesktop.ModemManager1"
#define MM_PATH "/org/freedesktop/ModemManager1"
#define MODEM MM ".Modem"
#define BEARER MM ".Bearer"
#define NETWORK "org.freedesktop.network1"

#ifndef NETWORK_DIR
#define NETWORK_DIR "/run/systemd/network"
#endif
#ifndef PROVIDERS
#define PROVIDERS "/usr/share/mobile-broadband-provider-info/serviceproviders.xml"
#endif
#define SECOND (UINT64_C(1000000) / hurry) /* the tests run faster */

static const char *const names[DEVICE_RADIOS] = {"wifi", "bluetooth", "cellular", "flight", "hotspot"};
static bool wanted[DEVICE_RADIOS];
static void cellular_unit(struct device *, int link);

/* One systemd unit for each radio. Flight mode has none. */
static struct unit {
    const char *name;
    void (*tell)(struct device *, int link);
    char *path, job[96];
    bool want, up;
    unsigned crashes;
    uint64_t first_crash;
    sd_event_source *again;
} units[DEVICE_RADIOS] = {
    [DEVICE_WIFI] = {.name = "openflip-wifi.service", .tell = wifi_unit},
    [DEVICE_BT] = {.name = "bluetooth.service", .tell = bluetooth_unit},
    [DEVICE_CELLULAR] = {.name = "ModemManager.service", .tell = cellular_unit},
    [DEVICE_HOTSPOT] = {.name = "openflip-hotspot.service", .tell = hotspot_unit},
};
static struct device *self; /* this process has one device */

static int after(sd_event_source **source, uint64_t usec, sd_event_time_handler_t done, void *data)
{
    sd_event_source_disable_unref(*source);
    *source = NULL;
    return sd_event_add_time_relative(self->event, source, CLOCK_MONOTONIC, usec, usec / 10, done, data);
}

static void cancel(sd_event_source **source)
{
    *source = sd_event_source_disable_unref(*source);
}

/* ---- units ---- */

static int job_queued(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct unit *u = data;
    const char *job = "";
    if (sd_bus_message_is_method_error(m, NULL) || sd_bus_message_read(m, "o", &job) < 0) {
        if (u->want) u->tell(self, DEVICE_FAILED);
        return 0;
    }
    snprintf(u->job, sizeof u->job, "%s", job);
    return 0;
}

static void request(struct unit *u, bool start)
{
    u->job[0] = 0;
    int r = sd_bus_call_method_async(self->bus, NULL, SYSTEMD, SYSTEMD_PATH, SYSTEMD_MANAGER,
                                     start ? "StartUnit" : "StopUnit", start ? job_queued : NULL, u,
                                     "ss", u->name, "replace");
    if (r < 0 && start) u->tell(self, DEVICE_FAILED);
}

static void unit_up(struct unit *u)
{
    if (!u->want || u->up) return;
    u->up = true;
    u->tell(self, DEVICE_ON);
}

static int start_again(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now;
    struct unit *u = data;
    cancel(&u->again);
    if (u->want && !u->up) {
        u->tell(self, DEVICE_STARTING);
        request(u, true);
    }
    return 0;
}

/* A start that never worked stays failed until the owner tries again. One
 * that worked and then stopped, such as a modem crash, gets three more
 * chances an hour, so that calls still arrive. */
static void unit_lost(struct unit *u)
{
    if (!u->want || !u->up) return;
    uint64_t now = 0;
    sd_event_now(self->event, CLOCK_BOOTTIME, &now);
    u->up = false;
    u->tell(self, DEVICE_FAILED);
    /* Stopping it also releases the processor behind it, which then starts
     * from nothing. */
    request(u, false);
    if (!u->crashes || now - u->first_crash > 3600 * SECOND) {
        u->crashes = 0;
        u->first_crash = now;
    }
    if (u->crashes++ < 3) after(&u->again, 10 * SECOND, start_again, u);
}

static int job_removed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    uint32_t id;
    const char *job, *name, *result;
    if (sd_bus_message_read(m, "uoss", &id, &job, &name, &result) < 0) return 0;
    for (int i = 0; i < DEVICE_RADIOS; i++) {
        struct unit *u = &units[i];
        if (!u->name || strcmp(u->job, job)) continue;
        u->job[0] = 0;
        if (!u->want) continue;
        if (!strcmp(result, "done")) unit_up(u);
        else if (strcmp(result, "canceled")) {
            u->up = false;
            u->tell(self, DEVICE_FAILED);
        }
    }
    return 0;
}

static int unit_changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct unit *u = data;
    const char *interface, *key, *state;
    if (sd_bus_message_read(m, "s", &interface) < 0 || strcmp(interface, SYSTEMD ".Unit")) return 0;
    if (sd_bus_message_enter_container(m, 'a', "{sv}") < 0) return 0;
    while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
        if (sd_bus_message_read(m, "s", &key) < 0) return 0;
        if (strcmp(key, "ActiveState")) sd_bus_message_skip(m, "v");
        else if (sd_bus_message_read(m, "v", "s", &state) >= 0) {
            if (!strcmp(state, "active")) unit_up(u);
            else if (!strcmp(state, "failed") || !strcmp(state, "inactive")) unit_lost(u);
            else if (!strcmp(state, "activating") && u->want && u->up) {
                u->up = false; /* systemd restarts it by itself */
                u->tell(self, DEVICE_STARTING);
            }
        }
        sd_bus_message_exit_container(m);
    }
    return 0;
}

static void apply(bool first)
{
    bool air = !wanted[DEVICE_FLIGHT], changed[DEVICE_RADIOS] = {false};
    for (int i = 0; i < DEVICE_RADIOS; i++) {
        struct unit *u = &units[i];
        if (!u->name) continue;
        /* One radio chip: it is either a client or an access point. */
        bool want = air && wanted[i] && !(i == DEVICE_WIFI && wanted[DEVICE_HOTSPOT]);
        if (want == u->want && !first) continue;
        changed[i] = true;
        u->want = want;
        u->up = false;
        u->crashes = 0;
        cancel(&u->again);
        u->tell(self, want ? DEVICE_STARTING : DEVICE_OFF);
    }
    for (int start = 0; start < 2; start++)
        for (int i = 0; i < DEVICE_RADIOS; i++)
            if (changed[i] && units[i].want == start) request(&units[i], start);
}

int radio_set(struct device *d, const char *radio, bool on)
{
    int i = 0;
    while (i < DEVICE_RADIOS && strcmp(radio, names[i])) i++;
    if (i == DEVICE_RADIOS) return -EINVAL;
    char key[32];
    snprintf(key, sizeof key, "radio_%s", radio);
    struct unit *u = &units[i];
    bool retry = on && u->want && !u->up && !u->job[0];
    wanted[i] = on;
    /* A hotspot that comes back by itself after a restart would only
     * surprise its owner. Everything else is kept. */
    if (i != DEVICE_HOTSPOT) setting_set(d, key, on);
    state_int(d, key, on);
    apply(false);
    if (retry) { /* asking once more is how the owner retries a failed one */
        u->crashes = 0;
        cancel(&u->again);
        u->tell(d, DEVICE_STARTING);
        request(u, true);
    }
    return 0;
}

/* ---- mobile data ---- */

enum { MODEM_FAILED = -1, MODEM_DISABLED = 3, MODEM_REGISTERED = 8 }; /* MMModemState */
struct apn { char name[101], user[65], password[65]; };
static struct {
    char path[96], sim[96], bearer[96], operator_id[8];
    int state;
    bool running, online, waiting;
    unsigned tries, choice; /* failures in a row, which access point of the list */
    sd_bus_slot *call;      /* one question at a time, dropped with the modem */
    sd_event_source *again, *lost;
} cell;
static void cell_step(void);

static int ask(const char *path, const char *interface, const char *method, sd_bus_message_handler_t done,
               const char *types, const char *a, const char *b)
{
    return sd_bus_call_method_async(self->bus, &cell.call, MM, path, interface, method, done, NULL, types, a, b);
}

static bool answered(sd_bus_message *m)
{
    cell.call = sd_bus_slot_unref(cell.call);
    return !sd_bus_message_is_method_error(m, NULL);
}

/* The element text or attribute is plain data we ship. Only &amp; occurs. */
static void unescape(char *s)
{
    for (char *p; (p = strstr(s, "&amp;")); s = p + 1) memmove(p + 1, p + 5, strlen(p + 5) + 1);
}

static bool attribute(const char *tag, const char *name, char *out, size_t size)
{
    char key[16];
    int n = snprintf(key, sizeof key, " %s=\"", name);
    const char *p = strstr(tag, key), *end = p ? strchr(p + n, '"') : NULL;
    if (!end || (size_t)(end - p - n) >= size) return false;
    memcpy(out, p + n, end - p - n);
    out[end - p - n] = 0;
    unescape(out);
    return true;
}

/* The n-th internet access point of this operator. Small operators share
 * a number with the network they rent, so the caller tries the next one. */
static bool find_apn(const char *file, const char *operator_id, unsigned n, struct apn *out)
{
    FILE *f = *operator_id ? fopen(file, "re") : NULL;
    if (!f) return false;
    char *line = NULL, mcc[4], mnc[4], text[65];
    size_t room = 0;
    bool match = false, inside = false, internet = false, found = false;
    while (!found && getline(&line, &room, f) > 0) {
        char *tag = strchr(line, '<');
        if (!tag) continue;
        if (!strncmp(tag, "<gsm", 4)) match = false;
        else if (!strncmp(tag, "<network-id", 11)) {
            size_t k = 0;
            if (attribute(tag, "mcc", mcc, sizeof mcc) && attribute(tag, "mnc", mnc, sizeof mnc))
                k = strlen(mcc);
            if (k && !strncmp(operator_id, mcc, k) && !strcmp(operator_id + k, mnc)) match = true;
        } else if (match && !strncmp(tag, "<apn", 4)) {
            memset(out, 0, sizeof *out);
            inside = attribute(tag, "value", out->name, sizeof out->name);
            internet = false;
        } else if (inside && strstr(tag, "<usage type=\"internet\"")) internet = true;
        else if (inside && sscanf(tag, "<username>%64[^<]", text) == 1) strcpy(out->user, text);
        else if (inside && sscanf(tag, "<password>%64[^<]", text) == 1) strcpy(out->password, text);
        else if (inside && !strncmp(tag, "</apn", 5)) {
            found = internet && !n--;
            inside = false;
        }
    }
    free(line);
    fclose(f);
    unescape(out->user);
    unescape(out->password);
    return found;
}

static int network_reloaded(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)m; (void)error;
    if (data && cell.online) state_int(self, "cellular", DEVICE_ONLINE);
    return 0;
}

static void reload_network(bool up)
{
    sd_bus_call_method_async(self->bus, NULL, NETWORK, "/org/freedesktop/network1", NETWORK ".Manager",
                             "Reload", network_reloaded, up ? &cell : NULL, NULL);
}

#define MOBILE_FILE NETWORK_DIR "/50-openflip-mobile.network"

static void data_down(void)
{
    if (!cell.online) return;
    cell.online = false;
    cell.bearer[0] = 0;
    /* The file of the same name in /usr/lib has no address. */
    unlink(MOBILE_FILE);
    reload_network(false);
}

struct address { char address[INET6_ADDRSTRLEN], dns[3][INET6_ADDRSTRLEN]; unsigned prefix, mtu, method; };

static void copy_address(char out[INET6_ADDRSTRLEN], const char *text, int family)
{
    unsigned char binary[16];
    /* Checked and printed again, so no odd text can reach the file. */
    if (inet_pton(family, text, binary) != 1 || !inet_ntop(family, binary, out, INET6_ADDRSTRLEN)) *out = 0;
}

static int read_address(sd_bus_message *m, struct address *a, int family)
{
    const char *key, *text;
    int r = sd_bus_message_enter_container(m, 'v', "a{sv}");
    if (r < 0 || (r = sd_bus_message_enter_container(m, 'a', "{sv}")) < 0) return r;
    while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        if ((r = sd_bus_message_read(m, "s", &key)) < 0) return r;
        int dns = !strncmp(key, "dns", 3) && key[3] >= '1' && key[3] <= '3' && !key[4] ? key[3] - '1' : -1;
        if (!strcmp(key, "method")) r = sd_bus_message_read(m, "v", "u", &a->method);
        else if (!strcmp(key, "prefix")) r = sd_bus_message_read(m, "v", "u", &a->prefix);
        else if (!strcmp(key, "mtu")) r = sd_bus_message_read(m, "v", "u", &a->mtu);
        else if (!strcmp(key, "address") || dns >= 0) {
            if ((r = sd_bus_message_read(m, "v", "s", &text)) >= 0)
                copy_address(dns < 0 ? a->address : a->dns[dns], text, family);
        } else r = sd_bus_message_skip(m, "v");
        if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0) return r;
    }
    if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0) return r;
    return sd_bus_message_exit_container(m);
}

static bool print_address(FILE *f, const struct address *a, unsigned longest)
{
    /* MM_BEARER_IP_METHOD_STATIC. This data path knows no other. */
    if (!a->address[0] || a->method != 2 || !a->prefix || a->prefix > longest) return false;
    fprintf(f, "Address=%s/%u\n", a->address, a->prefix);
    for (int i = 0; i < 3; i++)
        if (a->dns[i][0]) fprintf(f, "DNS=%s\n", a->dns[i]);
    return true;
}

/* ModemManager knows the address, systemd-networkd applies it. Wi-Fi has
 * a lower metric and so goes first. */
static bool write_network(const char *interface, const struct address *v4, const struct address *v6)
{
    if (!*interface || strlen(interface) > 15 ||
        interface[strspn(interface, "abcdefghijklmnopqrstuvwxyz0123456789_")]) return false;
    mkdir(NETWORK_DIR, 0755);
    FILE *f = fopen(MOBILE_FILE ".new", "we");
    if (!f) return false;
    unsigned mtu = v4->mtu ? v4->mtu : v6->mtu;
    fprintf(f, "[Match]\nName=%s\n[Link]\nActivationPolicy=manual\nRequiredForOnline=no\n", interface);
    if (mtu >= 1280 && mtu <= 1500) fprintf(f, "MTUBytes=%u\n", mtu);
    fputs("[Network]\nLinkLocalAddressing=no\nIPv6AcceptRA=no\nLLMNR=no\nMulticastDNS=no\n", f);
    bool four = print_address(f, v4, 32), six = print_address(f, v6, 128);
    if (four) fputs("[Route]\nDestination=0.0.0.0/0\nScope=link\nMetric=2000\n", f);
    if (six) fputs("[Route]\nDestination=::/0\nMetric=2000\n", f);
    bool ok = (four || six) && !ferror(f);
    if (fclose(f) || !ok || rename(MOBILE_FILE ".new", MOBILE_FILE)) {
        unlink(MOBILE_FILE ".new");
        return false;
    }
    return true;
}

static int try_again(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now; (void)data;
    cancel(&cell.again);
    cell.waiting = false;
    cell_step();
    return 0;
}

static void back_off(void)
{
    /* 15 s, 30 s, then up to half an hour. A lost network is not an error
     * the owner can mend, so it never becomes DEVICE_FAILED. */
    unsigned shift = cell.tries < 7 ? cell.tries : 7;
    cell.tries++;
    cell.waiting = true;
    after(&cell.again, (15 * SECOND) << shift, try_again, NULL);
}

static int bearer_read(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    struct address v4 = {0}, v6 = {0};
    const char *key, *interface = "";
    int connected = 0, r = -EIO;
    if (!answered(m) || sd_bus_message_enter_container(m, 'a', "{sv}") < 0) goto out;
    while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        if ((r = sd_bus_message_read(m, "s", &key)) < 0) goto out;
        if (!strcmp(key, "Interface")) r = sd_bus_message_read(m, "v", "s", &interface);
        else if (!strcmp(key, "Connected")) r = sd_bus_message_read(m, "v", "b", &connected);
        else if (!strcmp(key, "Ip4Config")) r = read_address(m, &v4, AF_INET);
        else if (!strcmp(key, "Ip6Config")) r = read_address(m, &v6, AF_INET6);
        else r = sd_bus_message_skip(m, "v");
        if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0) goto out;
    }
out:
    if (r < 0 || !connected || !write_network(interface, &v4, &v6)) {
        back_off();
    } else {
        cell.online = true;
        cell.tries = 0;
        reload_network(true);
    }
    cell_step();
    return 0;
}

static int data_connected(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *bearer;
    if (answered(m) && sd_bus_message_read(m, "o", &bearer) >= 0) {
        snprintf(cell.bearer, sizeof cell.bearer, "%s", bearer);
        if (ask(cell.bearer, PROPERTIES, "GetAll", bearer_read, "s", BEARER, NULL) >= 0) return 0;
    } else cell.choice++;
    back_off();
    cell_step();
    return 0;
}

static int connect_data(void)
{
    struct apn apn = {0};
    sd_bus_message *m = NULL;
    /* The owner's own access point, else the SIM's operator, else an empty
     * name, which leaves the choice to the network. */
    if (setting_string(self, "apn", apn.name, sizeof apn.name) && apn.name[0]) {
        if (!setting_string(self, "apn_user", apn.user, sizeof apn.user)) apn.user[0] = 0;
        if (!setting_string(self, "apn_password", apn.password, sizeof apn.password)) apn.password[0] = 0;
    } else if (!find_apn(PROVIDERS, cell.operator_id, cell.choice, &apn)) {
        memset(&apn, 0, sizeof apn);
        cell.choice = -1; /* after this one, the first of the list again */
    }
    int r = sd_bus_message_new_method_call(self->bus, &m, MM, cell.path, MODEM ".Simple", "Connect");
    if (r >= 0) r = sd_bus_message_open_container(m, 'a', "{sv}");
    if (r >= 0) r = sd_bus_message_append(m, "{sv}{sv}{sv}", "apn", "s", apn.name,
        "ip-type", "u", 4u /* MM_BEARER_IP_FAMILY_IPV4V6 */,
        "allow-roaming", "b", setting_get(self, "mobile_roaming", 0) == 1);
    if (r >= 0 && apn.user[0])
        r = sd_bus_message_append(m, "{sv}{sv}", "user", "s", apn.user, "password", "s", apn.password);
    if (r >= 0) r = sd_bus_message_close_container(m);
    if (r >= 0) r = sd_bus_call_async(self->bus, &cell.call, m, data_connected, NULL, 200 * UINT64_C(1000000));
    sd_bus_message_unref(m);
    explicit_bzero(&apn, sizeof apn);
    return r;
}

static int sim_read(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *id = "";
    if (!answered(m) || sd_bus_message_read(m, "v", "s", &id) < 0) id = "";
    /* "-" means asked and unknown, which still allows an empty name. */
    bool plain = strlen(id) >= 5 && strlen(id) <= 6 && !id[strspn(id, "0123456789")];
    snprintf(cell.operator_id, sizeof cell.operator_id, "%s", plain ? id : "-");
    cell_step();
    return 0;
}

static int enabled(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    if (answered(m)) return 0; /* its new state is on the way */
    back_off();
    cell_step();
    return 0;
}

static int disconnected(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    answered(m);
    cell_step();
    return 0;
}

static void cell_step(void)
{
    if (!cell.running) return;
    bool data = setting_get(self, "mobile_data", 1) == 1;
    if (!cell.path[0]) state_int(self, "cellular", DEVICE_STARTING);
    else if (cell.state == MODEM_FAILED) state_int(self, "cellular", DEVICE_FAILED);
    else if (!cell.online) state_int(self, "cellular", cell.call && cell.state >= MODEM_REGISTERED ?
                                                       DEVICE_JOINING : DEVICE_ON);
    if (!cell.path[0] || cell.call || cell.waiting) return;
    int r = 0;
    if (cell.state == MODEM_DISABLED)
        r = sd_bus_call_method_async(self->bus, &cell.call, MM, cell.path, MODEM, "Enable", enabled, NULL, "b", 1);
    else if (cell.state < MODEM_REGISTERED) return; /* also a SIM that waits for its PIN */
    else if (cell.online && !data) {
        data_down();
        r = ask(cell.path, MODEM ".Simple", "Disconnect", disconnected, "o", "/", NULL);
    } else if (cell.online || !data) return;
    else if (!cell.operator_id[0] && cell.sim[1])
        r = ask(cell.sim, PROPERTIES, "Get", sim_read, "ss", MM ".Sim", "OperatorIdentifier");
    else {
        r = connect_data();
        if (r >= 0) state_int(self, "cellular", DEVICE_JOINING);
    }
    if (r < 0) back_off();
}

static void forget_modem(void)
{
    data_down();
    cancel(&cell.again);
    cancel(&cell.lost);
    sd_bus_slot_unref(cell.call);
    bool running = cell.running;
    memset(&cell, 0, sizeof cell);
    cell.running = running;
}

/* After a crash the modem starts again without a data port and a chosen
 * SIM. Starting ModemManager again repeats both steps. */
static int modem_gone(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now; (void)data;
    cancel(&cell.lost);
    if (cell.running) unit_lost(&units[DEVICE_CELLULAR]);
    return 0;
}

static void network_time(const char *text);

/* Properties of one interface, the iterator stands on its a{sv}. */
static int read_modem(sd_bus_message *m, const char *path, const char *interface)
{
    const char *key, *text;
    int r = sd_bus_message_enter_container(m, 'a', "{sv}");
    bool ours = !strcmp(path, cell.path);
    while (r >= 0 && (r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        if ((r = sd_bus_message_read(m, "s", &key)) < 0) return r;
        if (ours && !strcmp(interface, MODEM) && !strcmp(key, "State"))
            r = sd_bus_message_read(m, "v", "i", &cell.state);
        else if (ours && !strcmp(interface, MODEM) && !strcmp(key, "Sim")) {
            if ((r = sd_bus_message_read(m, "v", "o", &text)) >= 0 && strcmp(cell.sim, text)) {
                snprintf(cell.sim, sizeof cell.sim, "%s", text);
                cell.operator_id[0] = 0;
            }
        } else r = sd_bus_message_skip(m, "v");
        if (r >= 0) r = sd_bus_message_exit_container(m);
    }
    return r < 0 ? r : sd_bus_message_exit_container(m);
}

static int time_read(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *text;
    if (!sd_bus_message_is_method_error(m, NULL) && sd_bus_message_read(m, "s", &text) >= 0) network_time(text);
    return 0;
}

static int read_object(sd_bus_message *m)
{
    const char *path, *interface;
    int r = sd_bus_message_read(m, "o", &path);
    if (r >= 0) r = sd_bus_message_enter_container(m, 'a', "{sa{sv}}");
    bool modem = r >= 0 && !strncmp(path, MM_PATH "/Modem/", sizeof MM_PATH + 6) && strlen(path) < sizeof cell.path;
    if (modem && strcmp(cell.path, path)) {
        /* One SIM slot group, one modem. The newest one is the living one. */
        forget_modem();
        strcpy(cell.path, path);
    }
    while (r >= 0 && (r = sd_bus_message_enter_container(m, 'e', "sa{sv}")) > 0) {
        r = sd_bus_message_read(m, "s", &interface);
        if (r >= 0) r = modem ? read_modem(m, path, interface) : sd_bus_message_skip(m, "a{sv}");
        if (r >= 0) r = sd_bus_message_exit_container(m);
    }
    if (r >= 0) r = sd_bus_message_exit_container(m);
    if (modem) {
        sd_bus_call_method_async(self->bus, NULL, MM, cell.path, MODEM ".Time", "GetNetworkTime",
                                 time_read, NULL, NULL);
        cell_step();
    }
    return r;
}

static int modem_list(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    if (sd_bus_message_is_method_error(m, NULL) ||
        sd_bus_message_enter_container(m, 'a', "{oa{sa{sv}}}") < 0) return 0;
    while (sd_bus_message_enter_container(m, 'e', "oa{sa{sv}}") > 0) {
        if (read_object(m) < 0 || sd_bus_message_exit_container(m) < 0) break;
    }
    return 0;
}

static int modem_added(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    if (cell.running) read_object(m);
    return 0;
}

static int modem_removed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *path;
    if (sd_bus_message_read(m, "o", &path) < 0 || strcmp(path, cell.path)) return 0;
    forget_modem();
    after(&cell.lost, 20 * SECOND, modem_gone, NULL);
    cell_step();
    return 0;
}

static int modem_changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *path = sd_bus_message_get_path(m), *interface, *key;
    if (!cell.path[0] || sd_bus_message_read(m, "s", &interface) < 0) return 0;
    if (!strcmp(path, cell.path)) {
        read_modem(m, path, interface);
        if (cell.state < MODEM_REGISTERED) data_down();
        cell_step();
    } else if (!strcmp(path, cell.bearer) && !strcmp(interface, BEARER)) {
        int connected = 1;
        if (sd_bus_message_enter_container(m, 'a', "{sv}") < 0) return 0;
        while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
            if (sd_bus_message_read(m, "s", &key) < 0) return 0;
            if (strcmp(key, "Connected")) sd_bus_message_skip(m, "v");
            else sd_bus_message_read(m, "v", "b", &connected);
            sd_bus_message_exit_container(m);
        }
        if (!connected && cell.online) {
            data_down();
            back_off();
            cell_step();
        }
    }
    return 0;
}

static int modem_time(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *text;
    if (sd_bus_message_read(m, "s", &text) >= 0) network_time(text);
    return 0;
}

static void cellular_unit(struct device *d, int link)
{
    forget_modem();
    cell.running = link == DEVICE_ON;
    if (!cell.running) state_int(d, "cellular", link);
    else {
        cell_step();
        /* It looks for its ports first. One that finds none is no use. */
        after(&cell.lost, 120 * SECOND, modem_gone, NULL);
        sd_bus_call_method_async(d->bus, NULL, MM, MM_PATH, OBJECTS, "GetManagedObjects", modem_list, NULL, NULL);
    }
}

static void data_settings_changed(void)
{
    cancel(&cell.again);
    cell.waiting = false;
    cell.tries = cell.choice = 0;
    cell_step();
}

int mobile_data(struct device *d, bool on, bool roaming)
{
    setting_set(d, "mobile_data", on);
    setting_set(d, "mobile_roaming", roaming);
    data_settings_changed();
    return 0;
}

int mobile_apn(struct device *d, const char *apn, const char *user, const char *password)
{
    const char *const text[] = {apn, user, password};
    for (int i = 0; i < 3; i++) {
        size_t n = strlen(text[i]);
        if (n > (i ? 64 : 100)) return -EINVAL;
        for (size_t k = 0; k < n; k++)
            if ((unsigned char)text[i][k] < (i ? ' ' : '!') || text[i][k] == 0x7f) return -EINVAL;
    }
    setting_set_string(d, "apn", apn);
    setting_set_string(d, "apn_user", user);
    setting_set_string(d, "apn_password", password);
    data_settings_changed();
    return 0;
}

/* ---- time of day ----
 * The phone's own clock counts on but cannot be set. Keep the difference
 * in a file. systemd-timesyncd sets the time once there is a network, the
 * operator's time helps until then. */

static bool counter(int64_t *seconds)
{
    char text[32];
    if (attr_read(self, "class/rtc/rtc0/since_epoch", text, sizeof text)) return false;
    *seconds = strtoll(text, NULL, 10);
    return *seconds > 0;
}

static bool synchronised(void)
{
    struct timex t = {0};
    return adjtimex(&t) >= 0 && !(t.status & STA_UNSYNC);
}

static void keep_offset(void)
{
    int64_t count, offset;
    char text[32];
    if (!counter(&count)) return;
    offset = time(NULL) - count;
    if (setting_string(self, "clock_offset", text, sizeof text)) {
        int64_t old = strtoll(text, NULL, 10);
        if (old - offset < 2 && offset - old < 2) return;
    }
    snprintf(text, sizeof text, "%lld", (long long)offset);
    setting_set_string(self, "clock_offset", text);
}

static void set_time(int64_t seconds)
{
#ifdef OPENFLIP_TEST_CLOCK /* never move the clock of the build machine */
    state_string(self, "test_clock", seconds > time(NULL) ? "later" : "earlier");
#else
    if (!clock_settime(CLOCK_REALTIME, &(struct timespec){.tv_sec = seconds})) keep_offset();
#endif
}

static void network_time(const char *text)
{
    struct tm t = {0};
    int hours = 0, minutes = 0;
    char sign = '+';
    if (synchronised()) return;
    /* 2027-01-31T12:34:56+01:00, local time with its distance from UTC. */
    int n = sscanf(text, "%4d-%2d-%2dT%2d:%2d:%2d%c%2d:%2d", &t.tm_year, &t.tm_mon, &t.tm_mday,
                   &t.tm_hour, &t.tm_min, &t.tm_sec, &sign, &hours, &minutes);
    /* An operator that sends nonsense must not move the clock to 1980. */
    if (n < 6 || t.tm_year < 2026 || t.tm_year > 2099 || (sign != '+' && sign != '-' && sign != 'Z')) return;
    t.tm_year -= 1900;
    t.tm_mon -= 1;
    int64_t when = timegm(&t) - (sign == '-' ? -1 : 1) * (hours * 3600 + minutes * 60);
    int64_t wrong = when - time(NULL);
    if (wrong > 5 || wrong < -5) set_time(when);
}

static int clock_fd = -1;

static void watch_clock(void)
{
    /* Every six hours, and at once whenever somebody sets the clock. */
    struct itimerspec at = {.it_value.tv_sec = time(NULL) + 6 * 3600};
    timerfd_settime(clock_fd, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET, &at, NULL);
}

static int clock_event(sd_event_source *s, int fd, uint32_t events, void *data)
{
    (void)s; (void)events; (void)data;
    uint64_t n;
    if (read(fd, &n, sizeof n) < 0 && errno != ECANCELED) return 0;
    keep_offset();
    watch_clock();
    return 0;
}

static void time_start(void)
{
    char text[32];
    int64_t count;
    if (!synchronised() && counter(&count) && setting_string(self, "clock_offset", text, sizeof text)) {
        /* systemd starts no earlier than the last known time. A counter
         * that lost its battery is behind that and says nothing. */
        int64_t when = count + strtoll(text, NULL, 10);
        if (when > time(NULL) + 2) set_time(when);
    }
    clock_fd = timerfd_create(CLOCK_REALTIME, TFD_CLOEXEC | TFD_NONBLOCK);
    if (clock_fd < 0) return;
    watch_clock();
    sd_event_add_io(self->event, NULL, clock_fd, EPOLLIN, clock_event, NULL);
}

/* ---- start ---- */

int radio_start(struct device *d)
{
    self = d;
    for (int i = 0; i < DEVICE_RADIOS; i++) {
        char key[32];
        snprintf(key, sizeof key, "radio_%s", names[i]);
        wanted[i] = i != DEVICE_HOTSPOT && setting_get(d, key, 0) == 1;
        state_int(d, key, wanted[i]);
        struct unit *u = &units[i];
        if (!u->name) continue;
        int r = sd_bus_path_encode(SYSTEMD_PATH "/unit", u->name, &u->path);
        if (r < 0) return r;
        sd_bus_match_signal_async(d->bus, NULL, SYSTEMD, u->path, PROPERTIES, "PropertiesChanged",
                                  unit_changed, NULL, u);
    }
    sd_bus_match_signal_async(d->bus, NULL, SYSTEMD, SYSTEMD_PATH, SYSTEMD_MANAGER, "JobRemoved",
                              job_removed, NULL, NULL);
    sd_bus_call_method_async(d->bus, NULL, SYSTEMD, SYSTEMD_PATH, SYSTEMD_MANAGER, "Subscribe", NULL, NULL, NULL);
    sd_bus_match_signal_async(d->bus, NULL, MM, MM_PATH, OBJECTS, "InterfacesAdded", modem_added, NULL, NULL);
    sd_bus_match_signal_async(d->bus, NULL, MM, MM_PATH, OBJECTS, "InterfacesRemoved", modem_removed, NULL, NULL);
    sd_bus_match_signal_async(d->bus, NULL, MM, NULL, PROPERTIES, "PropertiesChanged", modem_changed, NULL, NULL);
    sd_bus_match_signal_async(d->bus, NULL, MM, NULL, MODEM ".Time", "NetworkTimeChanged", modem_time, NULL, NULL);
    unlink(MOBILE_FILE); /* of a service that ended without a word */
    time_start();
    apply(true);
    return 0;
}
