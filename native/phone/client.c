// The shell observes Phone1. Only that service may query a modem.
#define _POSIX_C_SOURCE 200809L
#include "client.h"
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>
#include <time.h>

#define PHONE "org.openflip.Phone1"
#define PATH "/org/openflip/Phone1"
#define DBUS "org.freedesktop.DBus"
#define BUS_PATH "/org/freedesktop/DBus"
#define OWNER_MATCH "type='signal',sender='" DBUS "',interface='" DBUS "',path='" BUS_PATH \
                    "',member='NameOwnerChanged',arg0='" PHONE "'"
#define STATUS_MATCH "type='signal',sender='" PHONE "',interface='" PHONE "',path='" PATH \
                     "',member='StatusChanged'"

struct phone_client {
    sd_bus *bus;
    sd_bus_slot *pending;
    char owner[256];
    struct phone_snapshot value;
    uint64_t retry_at;
    bool failed, more;
};

static uint64_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static struct phone_snapshot decode(sd_bus_message *m)
{
    struct phone_snapshot s = PHONE_SNAPSHOT_UNKNOWN;
    int available;
    if (sd_bus_message_has_signature(m, "biiii") <= 0 ||
        sd_bus_message_read(m, "biiii", &available, &s.modem, &s.sim,
                            &s.registration, &s.signal) <= 0 ||
        s.modem < -1 || s.modem > PHONE_MODEM_FAILED || s.sim < -1 || s.sim > PHONE_SIM_READY ||
        s.registration < -1 || s.registration > 11 || s.registration == 4 ||
        s.signal < -1 || s.signal > 100 ||
        (!available && (s.modem != -1 || s.sim != -1)) ||
        (s.modem == PHONE_MODEM_ABSENT && s.sim != -1) ||
        (s.modem != PHONE_MODEM_ENABLED && (s.registration != -1 || s.signal != -1)))
        return PHONE_SNAPSHOT_UNKNOWN;
    s.known = true;
    s.available = available;
    return s;
}

static int status(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct phone_client *c = data;
    const char *sender = sd_bus_message_get_sender(m);
    bool signal = sd_bus_message_is_signal(m, PHONE, "StatusChanged") > 0;
    if (!signal) c->pending = sd_bus_slot_unref(c->pending);
    if (!sender || !c->owner[0] || strcmp(sender, c->owner)) return 0;
    // A change supersedes even a delayed initial reply from the same owner.
    if (signal) c->pending = sd_bus_slot_unref(c->pending);
    c->value = sd_bus_message_is_method_error(m, NULL) > 0 ? PHONE_SNAPSHOT_UNKNOWN : decode(m);
    return 0;
}

static int owner(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct phone_client *c = data;
    const char *sender = sd_bus_message_get_sender(m), *name = NULL;
    bool signal = sd_bus_message_is_signal(m, DBUS, "NameOwnerChanged") > 0;
    // Ignore directed signals from unrelated peers before touching any state.
    if (!sender || strcmp(sender, DBUS)) {
        if (!signal) c->failed = true;
        return 0;
    }
    c->pending = sd_bus_slot_unref(c->pending);
    c->owner[0] = 0;
    c->value = PHONE_SNAPSHOT_UNKNOWN;
    if (sd_bus_message_is_method_error(m, SD_BUS_ERROR_NAME_HAS_NO_OWNER) > 0) return 0;
    if (signal) {
        if (sd_bus_message_skip(m, "ss") < 0) return -EBADMSG;
    } else if (sd_bus_message_is_method_error(m, NULL) > 0) {
        c->failed = true;
        return 0;
    }
    if (sd_bus_message_read(m, "s", &name) <= 0) return -EBADMSG;
    if (!*name) return 0;
    if (*name != ':' || strlen(name) >= sizeof c->owner ||
        sd_bus_service_name_is_valid(name) <= 0) return -EBADMSG;
    strcpy(c->owner, name);

    // Never request activation, even if ownership changes mid-call.
    sd_bus_message *request = NULL;
    if (sd_bus_message_new_method_call(c->bus, &request, name, PATH, PHONE, "GetStatus") < 0 ||
        sd_bus_message_set_auto_start(request, false) < 0 ||
        sd_bus_call_async(c->bus, &c->pending, request, status, c, 0) < 0)
        c->failed = true;
    sd_bus_message_unref(request);
    return 0;
}

static int installed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct phone_client *c = data;
    if (sd_bus_message_is_method_error(m, NULL) > 0) c->failed = true;
    return 0;
}

static void disconnect(struct phone_client *c)
{
    c->pending = sd_bus_slot_unref(c->pending);
    c->bus = sd_bus_close_unref(c->bus);
    c->owner[0] = 0;
    c->value = PHONE_SNAPSHOT_UNKNOWN;
    c->failed = c->more = false;
    c->retry_at = now_us() + 5000000;
}

struct phone_client *phone_client_open(void)
{
    struct phone_client *c = calloc(1, sizeof *c);
    if (c) c->value = PHONE_SNAPSHOT_UNKNOWN;
    return c;
}

void phone_client_close(struct phone_client *c)
{
    if (c) disconnect(c);
    free(c);
}

static void dispatch(struct phone_client *c)
{
    if (!c->bus) {
        if (now_us() < c->retry_at) return;
        // Install both matches before resolving the current owner. No
        // synchronous AddMatch, name query or flush in the foreground loop.
        if (sd_bus_open_system(&c->bus) < 0 ||
            sd_bus_set_method_call_timeout(c->bus, 2000000) < 0 ||
            sd_bus_add_match_async(c->bus, NULL, STATUS_MATCH, status, installed, c) < 0 ||
            sd_bus_add_match_async(c->bus, NULL, OWNER_MATCH, owner, installed, c) < 0 ||
            sd_bus_call_method_async(c->bus, &c->pending, DBUS, BUS_PATH, DBUS,
                                     "GetNameOwner", owner, c, "s", PHONE) < 0) {
            disconnect(c);
            return;
        }
    }
    c->more = false;
    for (unsigned i = 0; i < 16; ++i) {
        int rc = sd_bus_process(c->bus, NULL);
        if (c->failed || (rc < 0 && rc != -EINTR)) {
            disconnect(c);
            return;
        }
        if (!rc) return;
    }
    c->more = true;
}

bool phone_client_update(struct phone_client *c, struct phone_snapshot *snapshot)
{
    if (c) dispatch(c);
    struct phone_snapshot old = *snapshot;
    *snapshot = c ? c->value : PHONE_SNAPSHOT_UNKNOWN;
    return old.known != snapshot->known || old.available != snapshot->available ||
           old.modem != snapshot->modem || old.sim != snapshot->sim ||
           old.registration != snapshot->registration || old.signal != snapshot->signal;
}

int phone_client_poll(struct phone_client *c, struct pollfd *peer, int timeout_ms)
{
    *peer = (struct pollfd){.fd = -1};
    if (!c) return timeout_ms;
    if (c->more) return 0;
    uint64_t until = c->retry_at;
    if (c->bus) {
        int fd = sd_bus_get_fd(c->bus), events = sd_bus_get_events(c->bus);
        if (fd < 0 || events < 0 || sd_bus_get_timeout(c->bus, &until) < 0) {
            disconnect(c);
            return 0;
        }
        *peer = (struct pollfd){.fd = fd, .events = events};
    }
    if (until == UINT64_MAX) return timeout_ms;
    uint64_t now = now_us();
    uint64_t delay = until > now ? (until - now + 999) / 1000 : 0;
    if (delay > INT_MAX) delay = INT_MAX;
    return timeout_ms < 0 || delay < (unsigned)timeout_ms ? (int)delay : timeout_ms;
}
