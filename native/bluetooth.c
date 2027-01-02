// The Bluetooth page: the switch, the owner's devices and what is nearby. It
// looks for new ones only while it's open.
#include "hardware.h"
#include "lang.h"
#include "networks.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>

enum { MOST = 24, NOTE_MS = 3000, PATIENCE = 30000 };
static struct ui_list list;
static struct device_bluetooth around[MOST];
static int count;
static char at[18];
static bool forgetting, looking;
static const char *note;
static int64_t note_until;
static struct { char address[18]; bool connect; int64_t until; } asked; // Until the list shows it

static bool on(void) { return radio_on(DEVICE_BT) && !radio_missing(); }
static const struct device_bluetooth *peer(int row) { return row > 0 && row <= count ? &around[row-1] : NULL; }

// Devices come and go while the owner looks. Stay on the same one.
static void follow(int64_t now)
{
    bool ready = on() && os_hardware.bluetooth >= DEVICE_ON;
    count = ready ? (int)device_bluetooth_list(os_device, around, MOST) : 0;
    list.count = on() ? count + 1 : 1;
    if (ready && !looking) looking = device_bluetooth_scan(os_device, true);
    if (!ready) looking = false;
    bool found = false;
    for (int i = 1; i <= count; ++i) {
        if (!strcmp(peer(i)->address, at)) list.selected = i, found = true;
        if (!strcmp(peer(i)->address, asked.address) && peer(i)->connected == asked.connect) asked.until = 0;
    }
    if (!found && list.selected >= list.count) list.selected = list.count - 1;
    if (asked.until && now >= asked.until) {
        asked.until = 0;
        note = N_("It didn't answer. Is it on and close by?");
        note_until = now + NOTE_MS;
    }
}

const char *bluetooth_tag(void)
{
    struct device_bluetooth all[MOST];
    static char name[33];
    if (!on()) return T("Off");
    if (os_hardware.bluetooth == DEVICE_STARTING) return T("Starting");
    if (os_hardware.bluetooth == DEVICE_FAILED) return T("Failed");
    for (int i = 0, n = (int)device_bluetooth_list(os_device, all, MOST); i < n; ++i)
        if (all[i].connected) return memcpy(name, all[i].name, sizeof name);
    return T("On");
}

static void choose(int64_t now)
{
    const struct device_bluetooth *p = peer(list.selected);
    if (!p && radio_missing()) {
        note = radio_missing();
        note_until = now + NOTE_MS;
    } else if (!p) radio_set(DEVICE_BT, !radio_on(DEVICE_BT));
    else if (!asked.until) {
        asked.connect = !p->connected;
        if (p->paired ? device_bluetooth_connect(os_device, p->address, asked.connect) : device_bluetooth_pair(os_device, p->address)) {
            snprintf(asked.address, sizeof asked.address, "%s", p->address);
            asked.until = now + PATIENCE;
        }
    }
}

static enum app_action key(enum handset_key k, int64_t now)
{
    bool back = k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT, open = k == HS_OK || k == HS_RIGHT, said = note;
    note = NULL;
    follow(now);
    const struct device_bluetooth *p = peer(list.selected);
    if (forgetting) {
        if (k == HS_OK) device_bluetooth_forget(os_device, at);
        else if (!back) return APP_IGNORED;
        forgetting = false;
        return APP_DRAW;
    }
    if (back) return APP_BACK;
    if (ui_list_key(&list, k)) {
        p = peer(list.selected);
        snprintf(at, sizeof at, "%s", p ? p->address : "");
    } else if (open) choose(now);
    else if (k == HS_RIGHT_SOFT && p && p->paired) forgetting = true;
    else return said ? APP_DRAW : APP_IGNORED;
    return APP_DRAW;
}

static void row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    const struct device_bluetooth *p = peer(i);
    if (!p) {
        out->text = T("Bluetooth");
        out->mark = on() ? UI_ON : UI_OFF;
        out->dim = radio_missing();
        return;
    }
    bool waits = asked.until && !strcmp(asked.address, p->address);
    out->text = *p->name ? p->name : p->address;
    out->strong = p->connected;
    if (waits) out->tag = !p->paired ? T("Pairing") : asked.connect ? T("Connecting") : T("Leaving");
    else if (p->connected) out->mark = UI_CHOSEN;
    else out->tag = p->paired ? T("Paired") : T("New|device");
}

static void draw(int64_t now)
{
    follow(now);
    const struct device_bluetooth *p = peer(list.selected);
    if (forgetting) {
        ui_confirm(UI_ICON_BLUETOOTH, "Forget this device?", p ? p->name : NULL);
        ui_keys("Back", "Forget", NULL);
        return;
    }
    ui_list_draw(&list, 1, row, NULL);
    if (on() && list.count < 6)
        ui_para(UI_PAD, UI_BOTTOM - 44, UI_W - 2*UI_PAD, UI_CENTRE, UI_SMALL, UI_MUTED, T("Looking for devices. Switch yours to pairing."));
    ui_keys("Back", !p ? on() ? "Turn off" : "Turn on" : !p->paired ? "Pair" : p->connected ? "Disconnect" : "Connect",
            p && p->paired ? "Forget" : NULL);
    if (note && now < note_until) ui_note(note);
}

static int64_t next(int64_t now)
{
    int64_t due = asked.until ? asked.until : APP_IDLE;
    return note && now < note_until && note_until < due ? note_until : due;
}

static void open(int64_t now)
{
    (void)now;
    list = (struct ui_list){0};
    *at = 0;
    forgetting = looking = false;
    note = NULL;
    asked.until = 0;
}
static void leave(void)
{
    if (looking) device_bluetooth_scan(os_device, false);
    looking = false;
}

const struct app bluetooth_app = { .name = N_("Bluetooth"), .open = open, .close = leave, .key = key, .draw = draw, .next = next };
