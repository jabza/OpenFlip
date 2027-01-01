// The shell's side of org.openflip.Update1.
#define _POSIX_C_SOURCE 200809L
#include "client.h"
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>
#include <time.h>

struct update_client {
    sd_bus *bus;
    struct update_snapshot value;
    bool failed;
};

static void decode(struct update_client *c, sd_bus_message *m)
{
    const char *current, *available, *problem;
    unsigned state, progress;
    int automatic;
    if (sd_bus_message_has_signature(m, UPDATE_STATUS) <= 0 ||
        sd_bus_message_read(m, UPDATE_STATUS, &state, &current, &available, &progress, &problem,
                            &automatic) <= 0 ||
        state >= UPDATE_STATES || progress > 100 || strlen(current) >= sizeof c->value.current ||
        strlen(available) >= sizeof c->value.available || strlen(problem) >= sizeof c->value.problem) {
        c->failed = true;
        return;
    }
    // Compared as a whole, so clear the padding and string tails as well.
    memset(&c->value, 0, sizeof c->value);
    c->value.known = true;
    c->value.state = state;
    c->value.progress = (int)progress;
    c->value.automatic = automatic;
    strcpy(c->value.current, current);
    strcpy(c->value.available, available);
    strcpy(c->value.problem, problem);
}

static int reply(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct update_client *c = data;
    if (sd_bus_message_is_method_error(m, NULL) > 0) memset(&c->value, 0, sizeof c->value);
    else decode(c, m);
    return 0;
}

static int changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    decode(data, m);
    return 0;
}

static void disconnect(struct update_client *c)
{
    c->bus = sd_bus_close_unref(c->bus);
    memset(&c->value, 0, sizeof c->value);
    c->failed = false;
}

struct update_client *update_client_open(void)
{
    return calloc(1, sizeof(struct update_client));
}

void update_client_close(struct update_client *c)
{
    if (c) disconnect(c);
    free(c);
}

bool update_client_send(struct update_client *c, enum update_request request)
{
    static const char *const methods[] = {
        [UPDATE_REFRESH] = "GetStatus", [UPDATE_CHECK] = "Check", [UPDATE_INSTALL] = "Install",
        [UPDATE_RESTART] = "Restart", [UPDATE_AUTOMATIC_ON] = "SetAutomatic",
        [UPDATE_AUTOMATIC_OFF] = "SetAutomatic"
    };
    if (!c) return false;
    if (!c->bus && (sd_bus_open_system(&c->bus) < 0 ||
                    sd_bus_add_match_async(c->bus, NULL, "type='signal',sender='" UPDATE "',path='"
                                           UPDATE_PATH "',interface='" UPDATE "',member='Changed'",
                                           changed, NULL, c) < 0)) {
        disconnect(c);
        return false;
    }
    int rc = request >= UPDATE_AUTOMATIC_ON ?
        sd_bus_call_method_async(c->bus, NULL, UPDATE, UPDATE_PATH, UPDATE, methods[request], reply, c,
                                 "b", request == UPDATE_AUTOMATIC_ON) :
        sd_bus_call_method_async(c->bus, NULL, UPDATE, UPDATE_PATH, UPDATE, methods[request], reply, c, "");
    return rc >= 0;
}

bool update_client_update(struct update_client *c, struct update_snapshot *snapshot)
{
    for (unsigned i = 0; c && c->bus && i < 16; ++i) {
        int rc = sd_bus_process(c->bus, NULL);
        if (c->failed || (rc < 0 && rc != -EINTR)) disconnect(c);
        if (rc == 0) break;
    }
    struct update_snapshot empty, *value = c ? &c->value : memset(&empty, 0, sizeof empty);
    if (!memcmp(snapshot, value, sizeof *value)) return false;
    memcpy(snapshot, value, sizeof *value);
    return true;
}

int update_client_poll(struct update_client *c, struct pollfd *peer, int timeout_ms)
{
    uint64_t until;
    *peer = (struct pollfd){.fd = -1};
    if (!c || !c->bus) return timeout_ms;
    int fd = sd_bus_get_fd(c->bus), events = sd_bus_get_events(c->bus);
    if (fd < 0 || events < 0 || sd_bus_get_timeout(c->bus, &until) < 0) {
        disconnect(c);
        return 0;
    }
    *peer = (struct pollfd){.fd = fd, .events = (short)events};
    if (until == UINT64_MAX) return timeout_ms;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    uint64_t now = (uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_nsec / 1000;
    uint64_t delay = until > now ? (until - now + 999) / 1000 : 0;
    return timeout_ms < 0 || delay < (unsigned)timeout_ms ? (int)(delay < INT_MAX ? delay : INT_MAX)
                                                          : timeout_ms;
}

void update_label(const struct update_snapshot *s, char text[23])
{
    static const struct { const char *problem, *text; } problems[] = {
        {"wifi", "Connect to Wi-Fi"}, {"power", "Charge the phone"}, {"space", "Storage is full"},
        {"download", "Download failed"}, {"bundle", "Update was rejected"},
    };
    for (unsigned i = 0; s->known && i < sizeof problems / sizeof *problems; ++i)
        if (!strcmp(s->problem, problems[i].problem)) {
            strcpy(text, problems[i].text);
            return;
        }
    if (!s->known) strcpy(text, "Not available");
    else switch (s->state) {
    case UPDATE_CHECKING: strcpy(text, "Checking"); break;
    case UPDATE_AVAILABLE: snprintf(text, 23, "Get %.18s", s->available); break;
    case UPDATE_DOWNLOADING: snprintf(text, 23, "Downloading %d%%", s->progress); break;
    case UPDATE_INSTALLING: snprintf(text, 23, "Installing %d%%", s->progress); break;
    case UPDATE_READY: strcpy(text, "Restart to update"); break;
    case UPDATE_TRIAL: strcpy(text, "Finishing update"); break;
    case UPDATE_ROLLED_BACK: snprintf(text, 23, "%.12s failed", s->available); break;
    default: strcpy(text, "Up to date"); break;
    }
}

enum update_request update_action(const struct update_snapshot *s)
{
    if (!s->known) return UPDATE_REFRESH;
    switch (s->state) {
    case UPDATE_IDLE: case UPDATE_ROLLED_BACK: return UPDATE_CHECK;
    case UPDATE_AVAILABLE: return UPDATE_INSTALL;
    case UPDATE_READY: return UPDATE_RESTART;
    default: return UPDATE_REFRESH;
    }
}
