// Lights that exist only here. Bluetooth is on when the setting is.
#define _POSIX_C_SOURCE 200809L
#include "fake.h"
#include "hue.h"
#include "settings.h"
#include "text.h"
#include <limits.h>
#include <poll.h>
#include <string.h>

enum { COUNT = 5, CONNECT = 400, FOUND = 1500, PAIR = 1500, SCAN = 30000, IDLE = 300000, LINGER = 15000 };
static const struct sim {
    struct hue_light light;
    bool known;
    int away;      // It answers only this long after the Tool is opened.
    bool refuses;  // It belongs to somebody else.
} first[COUNT] = {
    {{.name = "Kitchen", .dims = true, .on = true, .brightness = 80, .warmth = 50}, .known = true},
    {{.name = "Hallway", .dims = true, .warms = true, .brightness = 40, .warmth = 70}, .known = true, .away = 20000},
    {{.name = "Desk lamp", .dims = true, .warms = true, .colours = true, .on = true, .brightness = 50, .warmth = 60,
      .colour = {5430, 4070}}, .known = true},
    {{.name = "Hue color lamp", .dims = true, .warms = true, .colours = true, .on = true, .brightness = 100, .warmth = 60}, .known = false},
    {{.name = "Hue white lamp", .dims = true, .on = true, .brightness = 100, .warmth = 50}, .refuses = true},
};
static struct {
    bool started, changed;
    int64_t now, opened, until; // In use until then
    bool scanning;
    int found;
    int64_t scan_from, add_at;
    enum hue_adding adding;
    int add;
    bool flip[COUNT];
    struct sim sims[COUNT];
} f;

void fake_hue_start(void)
{
    int64_t now = f.now;
    memset(&f, 0, sizeof f);
    f.now = now;
    f.started = f.changed = true;
    memcpy(f.sims, first, sizeof first);
    for (int i = 0; i < COUNT; ++i) f.sims[i].light.id = i + 1;
}

enum hue_bluetooth hue_bluetooth(void) { return setting(SET_bluetooth) ? HUE_READY : HUE_OFF; }

void hue_open(void)
{
    if (!f.started) fake_hue_start();
    if (f.now >= f.until) {
        f.opened = f.now;
        for (int i = 0; i < COUNT; ++i) f.sims[i].light.state = HUE_CONNECTING;
    }
    f.until = f.now + IDLE;
}

void hue_close(void)
{
    hue_scan(false);
    if (f.now < f.until) f.until = f.now + LINGER;
}

// When light i next changes by itself, or 0.
static int64_t due(int i)
{
    const struct sim *s = &f.sims[i];
    bool waits = s->light.state == HUE_CONNECTING || s->light.state == HUE_AWAY;
    if (!s->known || !waits || f.now >= f.until || hue_bluetooth() != HUE_READY) return 0;
    return f.opened + (s->away ? s->light.state == HUE_AWAY ? s->away : 4000 : CONNECT * (i + 1));
}

static void step(int i)
{
    struct hue_light *l = &f.sims[i].light;
    l->state = f.sims[i].away && l->state == HUE_CONNECTING ? HUE_AWAY : HUE_CONNECTED;
    if (f.flip[i] && l->state == HUE_CONNECTED) l->on = !l->on;
    f.flip[i] = false;
    f.changed = true;
}

// When the next light answers the search, or when that ends.
static int64_t search_due(void)
{
    int left = 0;
    for (int i = 0; i < COUNT; ++i) left += !f.sims[i].known;
    return f.scan_from + (f.found < left ? FOUND * (f.found + 1) : SCAN);
}

bool hue_update(int64_t now)
{
    f.now = now;
    for (int i = 0; i < COUNT; ++i) if (due(i) && now >= due(i)) step(i);
    if (f.scanning && now >= f.scan_from + SCAN) hue_scan(false);
    else if (f.scanning && now >= search_due()) {
        ++f.found;
        f.changed = true;
    }
    if (f.adding == HUE_ADDING && now >= f.add_at) {
        struct sim *s = &f.sims[f.add-1];
        f.adding = s->refuses ? HUE_REFUSED : HUE_ADDED;
        s->known = !s->refuses;
        s->light.state = HUE_CONNECTED;
        f.changed = true;
    }
    bool changed = f.changed;
    f.changed = false;
    return changed;
}

int hue_wait(struct pollfd *peer, int timeout, int64_t now)
{
    *peer = (struct pollfd){.fd = -1};
    if (f.changed) return 0;
    int64_t next = INT64_MAX;
    for (int i = 0; i < COUNT; ++i) if (due(i) && due(i) < next) next = due(i);
    if (f.adding == HUE_ADDING && f.add_at < next) next = f.add_at;
    if (f.scanning && search_due() < next) next = search_due();
    if (next == INT64_MAX) return timeout;
    int64_t left = next > now ? next - now : 0;
    return timeout < 0 || left < timeout ? (int)left : timeout;
}

int hue_lights(struct hue_light out[HUE_LIGHTS])
{
    int n = 0;
    for (int i = 0; i < COUNT; ++i) if (f.sims[i].known) out[n++] = f.sims[i].light;
    return n;
}

// The next light that a command is for.
static struct hue_light *target(int id, struct hue_light *after)
{
    for (int i = after ? after->id : 0; i < COUNT; ++i) {
        struct hue_light *l = &f.sims[i].light;
        // What isn't done by the time it's out of reach is never done.
        bool listens = l->state == HUE_CONNECTED || (l->state == HUE_CONNECTING && !f.sims[i].away);
        if (f.sims[i].known && (!id || l->id == id) && listens) return l;
    }
    return NULL;
}

void hue_toggle(int id)
{
    bool any = false;
    for (struct hue_light *l = NULL; (l = target(id, l));) any |= l->on;
    for (struct hue_light *l = NULL; (l = target(id, l));) {
        if (!id || l->state == HUE_CONNECTED) l->on = !any;
        else f.flip[l->id-1] = !f.flip[l->id-1];
    }
    f.changed = true;
}

void hue_brightness(int id, int percent)
{
    for (struct hue_light *l = NULL; (l = target(id, l));) {
        l->on = true;
        l->brightness = percent;
    }
    f.changed = true;
}

void hue_warmth(int id, int warmth)
{
    for (struct hue_light *l = NULL; (l = target(id, l));) {
        if (!l->warms) continue;
        l->on = true;
        l->warmth = warmth;
        l->colour = (struct hue_colour){0};
    }
    f.changed = true;
}

void hue_colour(int id, struct hue_colour colour)
{
    for (struct hue_light *l = NULL; (l = target(id, l));) {
        if (!l->colours) continue;
        l->on = true;
        l->colour = colour;
    }
    f.changed = true;
}

void hue_rename(int id, const char *name)
{
    COPY(f.sims[id-1].light.name, name);
    f.changed = true;
}

void hue_forget(int id)
{
    f.sims[id-1].known = false;
    f.changed = true;
}

void hue_scan(bool on)
{
    f.changed |= on || f.scanning;
    f.scanning = on;
    if (!on) return;
    f.adding = HUE_IDLE;
    f.scan_from = f.now;
    f.found = 0;
}

bool hue_scanning(void) { return f.scanning; }

int hue_found(struct hue_light out[HUE_LIGHTS])
{
    int n = 0;
    for (int i = 0; i < COUNT && n < f.found; ++i) if (!f.sims[i].known) out[n++] = f.sims[i].light;
    return n;
}

void hue_add(int id)
{
    hue_scan(false);
    f.add = id;
    f.add_at = f.now + PAIR;
    f.adding = HUE_ADDING;
}

enum hue_adding hue_adding(void) { return f.adding; }
void fake_hue_state(int id, enum hue_state state) { f.sims[id-1].light.state = state; }
