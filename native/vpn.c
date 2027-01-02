// The VPN page: the tunnels, and which one is on. A new one is a WireGuard file
// that the owner copied to the memory card.
#include "hardware.h"
#include "lang.h"
#include "networks.h"
#include "platform.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>

enum { MOST = 16, NOTE_MS = 3000, PATIENCE = 3000, FILE_SIZE = 4097 };

static enum { LIST, ADD, FORGET } page;
static struct ui_list list, files;
static struct device_vpn tunnels[MOST];
static char names[MOST][CARD_NAME];  // Files with a tunnel in them
static char name[33];                // To forget, or added just now
static int64_t added_until;          // The list shows it by then, or it was refused
static const char *note;
static int64_t note_until;

static void say(const char *what, int64_t now)
{
    note = what;
    note_until = now + NOTE_MS;
}

// The last row adds one.
static void look(int64_t now)
{
    int count = (int)device_vpn_list(os_device, tunnels, MOST);
    list.count = count + 1;
    if (added_until)
        for (int i = 0; i < count; ++i)
            if (!strcmp(tunnels[i].name, name)) list.selected = i, added_until = 0;
    if (added_until && now >= added_until) {
        added_until = 0;
        say("The phone can't use this file", now);
    }
    if (list.selected >= list.count) list.selected = count;
}
static const struct device_vpn *chosen(void) { return list.selected < list.count - 1 ? &tunnels[list.selected] : NULL; }

const char *vpn_tag(void)
{
    if (os_hardware.vpn <= DEVICE_OFF) return T("Off");
    return os_hardware.vpn == DEVICE_ONLINE || os_hardware.vpn == DEVICE_ON ? os_hardware.vpn_name :
           os_hardware.vpn == DEVICE_FAILED ? T("Failed") : T("Connecting");
}

static void find_files(void)
{
    char all[MOST][CARD_NAME], text[FILE_SIZE];
    files = (struct ui_list){0};
    for (int i = 0, n = card_find(".conf", all, MOST); i < n; ++i)
        if (card_load(all[i], text, sizeof text) > 0 && strstr(text, "[Interface]")) strcpy(names[files.count++], all[i]);
}

// The name of the file without its ending, as far as there is room
static void short_name(const char *file, char out[sizeof name])
{
    size_t n = strlen(file) - strlen(".conf");
    if (n >= sizeof name) {
        n = sizeof name - 1;
        while (n && ((unsigned char)file[n] & 0xc0) == 0x80) --n;
    }
    memcpy(out, file, n);
    out[n] = 0;
}

static void add(int64_t now)
{
    char text[FILE_SIZE];
    short_name(names[files.selected], name);
    page = LIST;
    if (card_load(names[files.selected], text, sizeof text) > 0 && device_vpn_add(os_device, name, text)) added_until = now + PATIENCE;
    else say("The phone can't read this file", now);
}

static enum app_action key(enum handset_key k, int64_t now)
{
    bool back = k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT, open = k == HS_OK || k == HS_RIGHT;
    note = NULL;
    if (page == FORGET) {
        if (k == HS_OK) device_vpn_forget(os_device, name);
        else if (!back) return APP_IGNORED;
        page = LIST;
        return APP_DRAW;
    }
    if (page == ADD) {
        if (back) page = LIST;
        else if (open && files.count) add(now);
        else if (!files.count || !ui_list_key(&files, k)) return APP_IGNORED;
        return APP_DRAW;
    }
    look(now);
    const struct device_vpn *v = chosen();
    if (back) return APP_BACK;
    if (open && hardware_missing()) say(hardware_missing(), now);
    else if (open && v) device_vpn_switch(os_device, v->name, !v->on);
    else if (open && list.count > MOST) say("Forget one first", now);
    else if (open) {
        find_files();
        page = ADD;
    } else if (k == HS_RIGHT_SOFT && v) {
        snprintf(name, sizeof name, "%s", v->name);
        page = FORGET;
    } else if (!ui_list_key(&list, k)) return APP_IGNORED;
    return APP_DRAW;
}

static void row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    if (i == list.count - 1) {
        out->text = T("Add from card");
        return;
    }
    bool waits = tunnels[i].on && os_hardware.vpn != DEVICE_ONLINE && os_hardware.vpn != DEVICE_ON;
    out->text = tunnels[i].name;
    if (waits) out->tag = os_hardware.vpn == DEVICE_FAILED ? T("Failed") : T("Connecting");
    else out->mark = tunnels[i].on ? UI_ON : UI_OFF;
}

static void file_row(int i, struct ui_row *out, void *ctx)
{
    static char text[sizeof name];
    (void)ctx;
    short_name(names[i], text);
    out->text = text;
}

static void draw(int64_t now)
{
    look(now);
    const struct device_vpn *v = chosen();
    if (page == FORGET) {
        ui_confirm(UI_ICON_SHIELD, "Forget this VPN?", name);
        ui_keys("Back", "Forget", NULL);
    } else if (page == ADD && !files.count) {
        ui_empty(UI_ICON_SHIELD, os_hardware.card == 0 ? "No memory card" : "No VPN file on the card",
                 T("Get a WireGuard file from your VPN provider, such as Proton, and copy it to the memory card."));
        ui_keys("Back", NULL, NULL);
    } else if (page == ADD) {
        ui_title(T("Add VPN"));
        ui_list_draw(&files, 1, file_row, NULL);
        ui_keys("Back", "Add", NULL);
    } else {
        ui_list_draw(&list, 1, row, NULL);
        int w = UI_W - 2*UI_PAD, h = ui_para_height(w, UI_SMALL,
                 T("Get a WireGuard file from your VPN provider, such as Proton, and copy it to the memory card."));
        if (list.count == 1) ui_para(UI_PAD, UI_BOTTOM - h - 12, w, UI_LEFT, UI_SMALL, UI_MUTED,
                 T("Get a WireGuard file from your VPN provider, such as Proton, and copy it to the memory card."));
        if (note && now < note_until) ui_note(note);
        ui_keys("Back", !v ? "Add" : v->on ? "Turn off" : "Turn on", v ? "Forget" : NULL);
    }
}

static int64_t next(int64_t now)
{
    int64_t due = added_until ? added_until : APP_IDLE;
    return note && now < note_until && note_until < due ? note_until : due;
}

static void open(int64_t now)
{
    (void)now;
    list = (struct ui_list){0};
    page = LIST;
    note = NULL;
    added_until = 0;
}

const struct app vpn_app = { .name = N_("VPN"), .open = open, .key = key, .draw = draw, .next = next };
