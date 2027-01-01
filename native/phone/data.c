// Mobile data and the network's clock.
//
// The connection is made once when there's a network, and again only if that
// changed, the owner changed something or it had worked for a while. A wrong
// access point name must not make the phone dial all day.
#define _GNU_SOURCE // timegm
#include "service.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum { LASTED = 60000, FRESH = 12*3600*1000 }; // ms
enum { IPV4 = 1, STATIC = 2 }; // MMBearerIpFamily and MMBearerIpMethod

static int append_link(sd_bus_message *m, const struct service *s)
{
    const struct link *l = &s->link;
    int r = sd_bus_message_append(m, "ssus", l->interface, l->address, l->prefix, l->gateway);
    if (r >= 0) r = sd_bus_message_open_container(m, 'a', "s");
    for (int i = 0; r >= 0 && i < 3; ++i) if (*l->dns[i]) r = sd_bus_message_append(m, "s", l->dns[i]);
    if (r >= 0) r = sd_bus_message_close_container(m);
    return r < 0 ? r : sd_bus_message_append(m, "u", l->mtu);
}

int link_get(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    return answer(m, data, append_link);
}

static void link_set(struct service *s, const struct link *link)
{
    if (!memcmp(link, &s->link, sizeof *link)) return;
    s->link = *link;
    announce(s, "LinkChanged", append_link);
}

static void unlink_bearer(struct service *s)
{
    static const struct link none;
    *s->bearer = 0;
    link_set(s, &none);
}

static int bearer_read(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    const char *interface = "", *address = "", *gateway = "", *dns[3] = {"", "", ""};
    unsigned method = 0, prefix = 0, mtu = 0;
    int connected = false;
    const struct field ip[] = {
        {"method", "u", &method}, {"address", "s", &address}, {"prefix", "u", &prefix},
        {"gateway", "s", &gateway}, {"dns1", "s", &dns[0]}, {"dns2", "s", &dns[1]}, {"dns3", "s", &dns[2]},
        {"mtu", "u", &mtu}, {0}
    };
    const struct field fields[] = {
        {"Interface", "s", &interface}, {"Connected", "b", &connected}, {"Ip4Config", "a{sv}", (void *)ip}, {0}
    };
    s->data_asked = sd_bus_slot_unref(s->data_asked);
    if (failed(m) || read_fields(m, fields) < 0 || !connected || !*interface) {
        if (s->data_since && now_ms() - s->data_since >= LASTED) s->data_tried = false;
        s->data_since = 0;
        unlink_bearer(s);
    } else {
        struct link l = {0};
        snprintf(l.interface, sizeof l.interface, "%s", interface);
        if (method == STATIC) {
            snprintf(l.address, sizeof l.address, "%s", address);
            snprintf(l.gateway, sizeof l.gateway, "%s", gateway);
            l.prefix = prefix;
        }
        for (int i = 0; i < 3; ++i) snprintf(l.dns[i], sizeof l.dns[i], "%s", dns[i]);
        l.mtu = mtu;
        if (!s->data_since) s->data_since = now_ms();
        link_set(s, &l);
    }
    data_update(s);
    return 0;
}

static void read_bearer(struct service *s)
{
    if (GET_ALL(s, &s->data_asked, s->bearer, BEARER, bearer_read, s) < 0) unlink_bearer(s);
}

int link_changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    // While a question is open its answer may be older than this signal.
    if (!*s->bearer || strcmp(sd_bus_message_get_path(m), s->bearer)) return 0;
    s->data_asked = sd_bus_slot_unref(s->data_asked);
    read_bearer(s);
    return 0;
}

static int connected(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    const char *path;
    s->data_asked = sd_bus_slot_unref(s->data_asked);
    if (!failed(m) && sd_bus_message_read(m, "o", &path) > 0 && strlen(path) < sizeof s->bearer) {
        strcpy(s->bearer, path);
        read_bearer(s);
    }
    data_update(s);
    return 0;
}

static int connect_data(struct service *s)
{
    char apn[101], user[65], password[65];
    records_get(&s->records, "apn", apn, sizeof apn);
    records_get(&s->records, "apn_user", user, sizeof user);
    records_get(&s->records, "apn_password", password, sizeof password);
    // Without a name the network chooses its usual one.
    const char *optional[][2] = {{"apn", apn}, {"user", user}, {"password", password}};
    sd_bus_message *m = NULL;
    int r = sd_bus_message_new_method_call(s->bus, &m, s->owner, s->modem, SIMPLE, "Connect");
    if (r >= 0) r = sd_bus_message_open_container(m, 'a', "{sv}");
    if (r >= 0) r = sd_bus_message_append(m, "{sv}{sv}", "ip-type", "u", IPV4, "allow-roaming", "b", s->roaming);
    for (int i = 0; r >= 0 && i < 3; ++i)
        if (*optional[i][1]) r = sd_bus_message_append(m, "{sv}", optional[i][0], "s", optional[i][1]);
    if (r >= 0) r = sd_bus_message_close_container(m);
    if (r >= 0) r = sd_bus_message_set_auto_start(m, false);
    if (r >= 0) r = sd_bus_call_async(s->bus, &s->data_asked, m, connected, s, 190000000);
    sd_bus_message_unref(m);
    return r;
}

void data_update(struct service *s)
{
    // ModemManager ends a connection that was made at home.
    bool barred = (s->current.registration == 5 || s->current.registration == 10) && !s->roaming;
    if (!registered(s)) s->data_tried = false;
    else if (s->data && s->radio && !barred && !s->data_asked && !*s->bearer && !s->data_tried) {
        s->data_tried = true;
        connect_data(s);
    }
    int state = !s->data ? PHONE_DATA_OFF : *s->link.interface ? PHONE_DATA_ON :
                (s->data_tried && !s->data_asked) || barred ? PHONE_DATA_FAILED : PHONE_DATA_CONNECTING;
    if (state == s->data_state) return;
    s->data_state = state;
    detail_changed(s);
}

static int disconnected(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)m, (void)error;
    struct service *s = data;
    s->data_asked = sd_bus_slot_unref(s->data_asked);
    data_update(s);
    return 0;
}

void data_again(struct service *s)
{
    bool open = s->data_asked || *s->bearer;
    s->data_asked = sd_bus_slot_unref(s->data_asked);
    s->data_tried = false;
    s->data_since = 0;
    unlink_bearer(s);
    // This also stops one that's still being made.
    if (open) ask(s, &s->data_asked, s->modem, SIMPLE, "Disconnect", disconnected, s, 60, "o", "/");
    data_update(s);
}

void data_lost(struct service *s)
{
    s->data_asked = sd_bus_slot_unref(s->data_asked);
    s->data_tried = s->time_tried = false;
    s->data_since = 0;
    unlink_bearer(s);
    s->time_asked = sd_bus_slot_unref(s->time_asked);
}

int data_set(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    int on, r = sd_bus_message_read(m, "b", &on);
    if (r < 0) return r;
    if (!records_set(&s->records, "data", on ? "1" : "0")) return refuse(error, PHONE_ERROR_STORE);
    s->data = on;
    data_again(s);
    return done(m, 0);
}

int apn_set(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    const char *apn, *user, *password;
    int roaming, r = sd_bus_message_read(m, "sssb", &apn, &user, &password, &roaming);
    if (r < 0) return r;
    if (strlen(apn) > 100 || strlen(user) > 64 || strlen(password) > 64) return refuse(error, INVALID);
    if (!records_set(&s->records, "apn", apn) || !records_set(&s->records, "apn_user", user) ||
        !records_set(&s->records, "apn_password", password) ||
        !records_set(&s->records, "roaming", roaming ? "1" : "0")) return refuse(error, PHONE_ERROR_STORE);
    s->roaming = roaming;
    records_changed(s, RECORDS_SETTINGS);
    data_again(s);
    return done(m, 0);
}

// The clock

static int64_t boot_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int append_time(sd_bus_message *m, const struct service *s)
{
    int64_t age = boot_ms() - s->network_at;
    bool fresh = s->network_time && age < FRESH;
    return sd_bus_message_append(m, PHONE_TIME, fresh ? s->network_time + age : INT64_C(0), s->network_offset);
}

int time_get(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    return answer(m, data, append_time);
}

int64_t read_time(const char *text, int *offset)
{
    struct tm t = {0};
    int hours = 0, minutes = 0;
    *offset = 0;
    const char *zone = strptime(text, "%Y-%m-%dT%H:%M:%S", &t);
    if (!zone || (*zone != '+' && *zone != '-' && *zone != 'Z' && *zone)) return 0;
    if (*zone && *zone != 'Z' && sscanf(zone + 1, "%2d:%2d", &hours, &minutes) < 1) return 0;
    *offset = (*zone == '-' ? -1 : 1) * (hours * 60 + minutes);
    return ((int64_t)timegm(&t) - *offset * 60) * 1000;
}

int time_changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    const char *text;
    int offset;
    s->time_asked = sd_bus_slot_unref(s->time_asked);
    int64_t time = !failed(m) && sd_bus_message_read(m, "s", &text) > 0 ? read_time(text, &offset) : 0;
    if (!time) return 0;
    s->network_time = time;
    s->network_at = boot_ms();
    s->network_offset = offset;
    announce(s, "TimeChanged", append_time);
    return 0;
}

// Asked once for each time the phone finds a network. Changes come by signal.
void time_update(struct service *s)
{
    if (!registered(s) || !s->radio) s->time_tried = false;
    else if (!s->time_tried) {
        s->time_tried = true;
        ask(s, &s->time_asked, s->modem, CLOCK, "GetNetworkTime", time_changed, s, 10, "");
    }
}
