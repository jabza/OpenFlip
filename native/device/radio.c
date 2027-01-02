/* Which radio services run, the mobile network's address and the time of day.
 *
 * Nothing transmits until somebody asked for it with SetRadio. The modem's
 * processor runs all the time, because sound needs it, with its transmitter
 * off. Errors name neither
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

#define TIMESYNC "systemd-timesyncd.service"

#define SECOND (UINT64_C(1000000) / hurry) /* the tests run faster */

static const char *const names[DEVICE_RADIOS] = {"wifi", "bluetooth", "cellular", "flight", "hotspot"};
static bool wanted[DEVICE_RADIOS];
static void cellular_unit(struct device *, int link);
static void timesync_gone(void);

/* One systemd unit for each radio. Flight mode has none. */
static struct unit {
    const char *name;
    void (*tell)(struct device *, int link);
    char *path, job[96];
    bool want, up, second; /* second: one more start was asked for by itself */
    unsigned crashes;
    uint64_t first_crash, asked;
    sd_event_source *again;
} units[DEVICE_RADIOS] = {
    [DEVICE_WIFI] = {.name = "openflip-wifi.service", .tell = wifi_unit},
    [DEVICE_BT] = {.name = "bluetooth.service", .tell = bluetooth_unit},
    [DEVICE_CELLULAR] = {.name = "ModemManager.service", .tell = cellular_unit},
    [DEVICE_HOTSPOT] = {.name = "openflip-hotspot.service", .tell = hotspot_unit},
};
static struct device *self; /* this process has one device */

/* The modem's own processor. It has a unit, but no switch. */
static struct {
    sd_event_source *look;
    bool busy; /* our own restart, which takes the card away once more */
    char job[96];
    unsigned crashes;
    uint64_t first_crash;
} processor;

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
    if (start) sd_event_now(self->event, CLOCK_BOOTTIME, &u->asked);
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

/* Not more than three in an hour. */
static bool try_again(unsigned *crashes, uint64_t *first)
{
    uint64_t now = 0;
    sd_event_now(self->event, CLOCK_BOOTTIME, &now);
    if (!*crashes || now - *first > 3600 * SECOND) {
        *crashes = 0;
        *first = now;
    }
    return (*crashes)++ < 3;
}

/* A start that never worked stays failed until the owner tries again. One
 * that worked and then stopped, such as a modem crash, gets three more
 * chances an hour, so that calls still arrive. */
static void unit_lost(struct unit *u)
{
    if (!u->want || !u->up) return;
    u->up = false;
    u->tell(self, DEVICE_FAILED);
    /* Stopping it takes what hangs on it away and, for the modem, turns the
     * transmitter off. */
    request(u, false);
    if (try_again(&u->crashes, &u->first_crash)) after(&u->again, 10 * SECOND, start_again, u);
}

/* Turned on while its processor was still going down, systemd takes the
 * interface that is about to vanish for the new one, and gives the start up
 * when it has gone. Then a second start waits for the right one. A failure
 * that took longer is a real one. */
static bool start_soon(struct unit *u, const char *result)
{
    uint64_t now = 0;
    sd_event_now(self->event, CLOCK_BOOTTIME, &now);
    if (u->second || strcmp(result, "dependency") || now - u->asked > 15 * SECOND) return false;
    u->second = true;
    return after(&u->again, 2 * SECOND, start_again, u) >= 0;
}

static int job_removed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    uint32_t id;
    const char *job, *name, *result;
    if (sd_bus_message_read(m, "uoss", &id, &job, &name, &result) < 0) return 0;
    if (!strcmp(processor.job, job)) processor.busy = false;
    for (int i = 0; i < DEVICE_RADIOS; i++) {
        struct unit *u = &units[i];
        if (!u->name || strcmp(u->job, job)) continue;
        u->job[0] = 0;
        if (!u->want) continue;
        if (!strcmp(result, "done")) unit_up(u);
        else if (strcmp(result, "canceled") && !start_soon(u, result)) {
            u->up = false;
            u->tell(self, DEVICE_FAILED);
        }
    }
    if (!strcmp(name, TIMESYNC) && !strcmp(result, "done")) timesync_gone();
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

/* ---- the modem's processor ----
 * It runs in flight mode too, for the sound, whose card goes when it stops. If
 * systemd still takes it for running two seconds later, it crashed. The kernel
 * starts it again, but without a word about its transmitter, and not at all
 * while a program holds on to the old card. Stopping and starting its unit
 * sees to both, and takes ModemManager along. */
#define MODEM_UNIT "openflip-modem.service"
static int processor_job(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *job;
    processor.busy = !sd_bus_message_is_method_error(m, NULL) && sd_bus_message_read(m, "o", &job) >= 0;
    if (processor.busy) snprintf(processor.job, sizeof processor.job, "%s", job);
    return 0;
}

static int processor_state(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *state;
    if (sd_bus_message_is_method_error(m, NULL) || sd_bus_message_read(m, "v", "s", &state) < 0 ||
        strcmp(state, "active") || processor.busy) return 0;
    if (!try_again(&processor.crashes, &processor.first_crash)) return 0;
    note("radio: the modem stopped by itself, starting it again");
    processor.job[0] = 0;
    processor.busy = sd_bus_call_method_async(self->bus, NULL, SYSTEMD, SYSTEMD_PATH, SYSTEMD_MANAGER, "RestartUnit",
                                              processor_job, NULL, "ss", MODEM_UNIT, "replace") >= 0;
    return 0;
}

static int processor_look(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now; (void)data;
    cancel(&processor.look);
    char *path = NULL;
    if (sd_bus_path_encode(SYSTEMD_PATH "/unit", MODEM_UNIT, &path) >= 0)
        sd_bus_call_method_async(self->bus, NULL, SYSTEMD, path, PROPERTIES, "Get", processor_state, NULL,
                                 "ss", SYSTEMD ".Unit", "ActiveState");
    free(path);
    return 0;
}

void radio_sound_lost(void)
{
    if (!processor.busy) after(&processor.look, 2 * SECOND, processor_look, NULL);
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
        u->up = u->second = false;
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
        u->second = false;
        cancel(&u->again);
        u->tell(d, DEVICE_STARTING);
        request(u, true);
    }
    return 0;
}

/* ---- mobile network ----
 * openflip-phone owns the modem: it enables it, registers, and connects with
 * the right access point if the owner wants mobile data. This part only
 * gives the address of a connected bearer to systemd-networkd. */

enum { MODEM_FAILED = -1, MODEM_REGISTERED = 8 }; /* MMModemState */
enum { BEARER_ATTACH = 2 };     /* MM_BEARER_TYPE_DEFAULT_ATTACH carries no data of ours */
static struct {
    char path[96], bearer[96], interface[16]; /* bearer: the one in the file, or empty */
    int state;
    bool running;
    sd_event_source *lost;
} cell;

static const char *radio_modem(void)
{
    return cell.running && cell.path[0] ? cell.path : NULL;
}

const char *radio_network(struct device *d)
{
    return state_get(d, "wifi") == DEVICE_ONLINE ? "wlan0" : cell.bearer[0] ? cell.interface : NULL;
}

static void network_changed(void)
{
    sd_bus_call_method_async(self->bus, NULL, NETWORK, "/org/freedesktop/network1", NETWORK ".Manager",
                             "Reload", NULL, NULL, NULL);
    vpn_check(self);
    location_check(self);
}

static void cell_state(void)
{
    if (!cell.running) return;
    state_int(self, "cellular", !cell.path[0] ? DEVICE_STARTING :
                                cell.state == MODEM_FAILED ? DEVICE_FAILED :
                                cell.bearer[0] || cell.state >= MODEM_REGISTERED ? DEVICE_ONLINE : DEVICE_ON);
}

#define MOBILE_FILE NETWORK_DIR "/50-openflip-mobile.network"

static void data_down(void)
{
    if (!cell.bearer[0]) return;
    cell.bearer[0] = 0;
    /* The file of the same name in /usr/lib has no address. */
    unlink(MOBILE_FILE);
    network_changed();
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
    public_dir(NETWORK_DIR);
    FILE *f = fopen(MOBILE_FILE ".new", "we");
    if (!f) return false;
    unsigned mtu = v4->mtu ? v4->mtu : v6->mtu;
    fprintf(f, "[Match]\nName=%s\n[Link]\nActivationPolicy=manual\nRequiredForOnline=no\n", interface);
    if (mtu >= 1280 && mtu <= 1500) fprintf(f, "MTUBytes=%u\n", mtu);
    fputs("[Network]\nLinkLocalAddressing=no\nIPv6AcceptRA=no\nLLMNR=no\nMulticastDNS=no\n", f);
    bool four = print_address(f, v4, 32), six = print_address(f, v6, 128);
    if (four) fputs("[Route]\nDestination=0.0.0.0/0\nScope=link\nMetric=2000\n", f);
    if (six) fputs("[Route]\nDestination=::/0\nMetric=2000\n", f);
    bool ok = (four || six) && !ferror(f) && !fchmod(fileno(f), 0644);
    if (fclose(f) || !ok || rename(MOBILE_FILE ".new", MOBILE_FILE)) {
        unlink(MOBILE_FILE ".new");
        return false;
    }
    return true;
}

/* Every answer names one bearer by its path, which comes along as data. */
static int bearer_read(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct address v4 = {0}, v6 = {0};
    const char *path = data, *key, *interface = "";
    uint32_t type = 0;
    int connected = 0, r = -EIO;
    bool ours = !strcmp(path, cell.bearer);
    char before[1024], after[1024];
    if (!radio_modem()) return 0;
    if (sd_bus_message_is_method_error(m, NULL) || sd_bus_message_enter_container(m, 'a', "{sv}") < 0) goto out;
    while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        if ((r = sd_bus_message_read(m, "s", &key)) < 0) goto out;
        if (!strcmp(key, "Interface")) r = sd_bus_message_read(m, "v", "s", &interface);
        else if (!strcmp(key, "Connected")) r = sd_bus_message_read(m, "v", "b", &connected);
        else if (!strcmp(key, "BearerType")) r = sd_bus_message_read(m, "v", "u", &type);
        else if (!strcmp(key, "Ip4Config")) r = read_address(m, &v4, AF_INET);
        else if (!strcmp(key, "Ip6Config")) r = read_address(m, &v6, AF_INET6);
        else r = sd_bus_message_skip(m, "v");
        if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0) goto out;
    }
out:
    if (r < 0 || !connected || type == BEARER_ATTACH) {
        if (ours) data_down();
    } else if (ours || !cell.bearer[0]) { /* the first one counts, a second may be for MMS */
        file_read(MOBILE_FILE, before, sizeof before);
        if (write_network(interface, &v4, &v6)) {
            snprintf(cell.bearer, sizeof cell.bearer, "%s", path);
            snprintf(cell.interface, sizeof cell.interface, "%s", interface);
            file_read(MOBILE_FILE, after, sizeof after);
            if (!ours || strcmp(before, after)) network_changed();
        } else data_down();
    }
    cell_state();
    return 0;
}

static void ask_bearer(const char *path)
{
    sd_bus_slot *slot = NULL;
    char *copy = strdup(path);
    if (!copy || sd_bus_call_method_async(self->bus, &slot, MM, path, PROPERTIES, "GetAll", bearer_read, copy,
                                          "s", BEARER) < 0) {
        free(copy);
        return;
    }
    sd_bus_slot_set_destroy_callback(slot, free);
    sd_bus_slot_set_floating(slot, true);
    sd_bus_slot_unref(slot);
}

static void forget_modem(void)
{
    data_down();
    cancel(&cell.lost);
    bool running = cell.running;
    memset(&cell, 0, sizeof cell);
    cell.running = running;
}

/* After a crash the kernel starts the modem again, but without a data port
 * and a chosen SIM. Starting ModemManager again repeats both steps. */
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
        else if (ours && !strcmp(interface, MODEM) && !strcmp(key, "Bearers")) {
            r = sd_bus_message_enter_container(m, 'v', "ao");
            if (r >= 0) r = sd_bus_message_enter_container(m, 'a', "o");
            while (r >= 0 && (r = sd_bus_message_read(m, "o", &text)) > 0) ask_bearer(text);
            if (r >= 0) r = sd_bus_message_exit_container(m);
            if (r >= 0) r = sd_bus_message_exit_container(m);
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
        cell_state();
        location_check(self);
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
    cell_state();
    location_check(self);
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
        cell_state();
    } else if (!strcmp(interface, BEARER)) {
        bool news = false; /* its counters change all the time, those are not */
        if (sd_bus_message_enter_container(m, 'a', "{sv}") < 0) return 0;
        while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
            if (sd_bus_message_read(m, "s", &key) < 0) return 0;
            news |= !strcmp(key, "Connected") || !strcmp(key, "Ip4Config") || !strcmp(key, "Ip6Config");
            sd_bus_message_skip(m, "v");
            sd_bus_message_exit_container(m);
        }
        if (news) ask_bearer(path);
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
        cell_state();
        /* It looks for its ports first. One that finds none is no use. */
        after(&cell.lost, 120 * SECOND, modem_gone, NULL);
        sd_bus_call_method_async(d->bus, NULL, MM, MM_PATH, OBJECTS, "GetManagedObjects", modem_list, NULL, NULL);
    }
}

/* ---- time of day ----
 * The phone's own clock counts on but cannot be set. Keep the difference
 * in a file. systemd-timesyncd sets the time once there is a network, the
 * operator's time helps until then. Neither does while the owner sets it. */

static struct { bool on; int64_t ahead; } by_hand; /* ahead of the seconds since the start, until checked */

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

bool radio_clock_right(void) { return !by_hand.on && synchronised(); }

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
    if (by_hand.on || synchronised()) return;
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

static int64_t since_start(void)
{
    struct timespec t = {0};
    clock_gettime(CLOCK_BOOTTIME, &t);
    return t.tv_sec;
}

/* timesyncd asks at once when somebody sets the clock. An answer that came
 * before it was stopped must not win over the owner. */
static void timesync_gone(void)
{
    if (!by_hand.on || !by_hand.ahead) return;
    int64_t when = since_start() + by_hand.ahead, wrong = when - time(NULL);
    by_hand.ahead = 0;
    if (wrong > 1 || wrong < -1) set_time(when);
}

/* While this file is there, systemd doesn't start timesyncd with a network. */
static int hand_path(struct device *d, char out[512])
{
    return snprintf(out, 512, "%s/clock-by-hand", d->state_dir) < 512 ? 0 : -ENAMETOOLONG;
}

int time_by_hand(struct device *d, int64_t now)
{
    char path[512];
    bool on = now > 0;
    int rc = hand_path(d, path);
    if (rc || on == by_hand.on) return rc;
    if (on) rc = file_write(path, "", 0, 0, true);
    else if (unlink(path) && errno != ENOENT) rc = -errno;
    if (rc) return rc;
    by_hand.on = on;
    by_hand.ahead = on ? now - since_start() : 0;
    if (on || units[DEVICE_WIFI].up || units[DEVICE_CELLULAR].up)
        sd_bus_call_method_async(d->bus, NULL, SYSTEMD, SYSTEMD_PATH, SYSTEMD_MANAGER, on ? "StopUnit" : "StartUnit",
                                 NULL, NULL, "ss", TIMESYNC, "replace");
    return 0;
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
    char text[32], path[512];
    int64_t count;
    by_hand.on = !hand_path(self, path) && !access(path, F_OK);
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
