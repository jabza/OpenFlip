// What Tools offers, and in which order. Seven fit on the screen. Notices isn't
// one of them: Home's right softkey opens it.
#include "lang.h"
#include "os.h"
#include "platform.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "web/tool.h"
#include "web-tools.h"

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define APP_TOOL(key, sign, a) { .id = key, .icon = UI_ICON_##sign, .app = &a }
static const struct tool native[] = {
    APP_TOOL("phone", PHONE, phone_app),
    APP_TOOL("messages", MESSAGES, messages_app),
    APP_TOOL("flipchat", MESSAGES, flipchat_app),
    APP_TOOL("mail", MAIL, mail_app),
    APP_TOOL("contacts", CONTACTS, contacts_app),
    APP_TOOL("alarms", ALARM, alarms_app),
    APP_TOOL("calendar", CALENDAR, calendar_app),
    APP_TOOL("calculator", CALCULATOR, calculator_app),
    APP_TOOL("timer", TIMER, timer_app),
    APP_TOOL("gallery", GALLERY, gallery_app),
    APP_TOOL("pdf", TEXT, pdf_app),
    APP_TOOL("torch", TORCH, torch_app),
    APP_TOOL("hue", BRIGHTNESS, hue_app),
    APP_TOOL("settings", SETTINGS, settings_app),
    { .id = "browser", .name = N_("Browser"), .icon = UI_ICON_BROWSER, .kind = TOOL_BROWSER },
    { .id = "camera", .name = N_("Camera"), .icon = UI_ICON_CAMERA, .kind = TOOL_CAMERA },
    { .id = "qr", .name = N_("QR Scanner"), .icon = UI_ICON_QR, .kind = TOOL_QR },
};
// An id that this build doesn't have is skipped. Web tools that aren't listed
// follow at the end, so a new one shows up without a change here.
// People first, then time, getting about, reading and listening, and
// what the phone itself can do. Settings is last, so Up goes straight to it.
static const char *const order[] = {
    "phone", "messages", "flipchat", "mail", "contacts", "calendar", "alarms", "timer", "calculator",
    "maps", "uber", "browser", "wikipedia", "pdf", "spotify",
    "camera", "gallery", "qr", "torch", "hue"
};
static struct tool tools[COUNT(native) + COUNT(web_tools)];
static int count;
_Static_assert(COUNT(native) + COUNT(web_tools) <= TOOLS_MAX, "room for all tools");

static void add(const char *id)
{
    for (int i = 0; i < count; ++i)
        if (!strcmp(tools[i].id, id)) return;
    for (int i = 0; i < COUNT(native); ++i)
        if (!strcmp(native[i].id, id)) {
            tools[count] = native[i];
            if (native[i].app) tools[count].name = native[i].app->name;
            ++count;
            return;
        }
    for (int i = 0; i < COUNT(web_tools); ++i)
        if (!strcmp(web_tools[i].id, id)) {
            tools[count++] = (struct tool){ .id = id, .name = web_tools[i].name, .icon = web_tools[i].icon,
                                            .kind = TOOL_WEB, .web = &web_tools[i] };
            return;
        }
}

int tool_count(void)
{
    if (!count) {
        for (int i = 0; i < COUNT(order); ++i) add(order[i]);
        for (int i = 0; i < COUNT(native); ++i) if (strcmp(native[i].id, "settings")) add(native[i].id);
        for (int i = 0; i < COUNT(web_tools); ++i) add(web_tools[i].id);
        add("settings");
    }
    return count;
}

const struct tool *tool_at(int index) { return index >= 0 && index < tool_count() ? &tools[index] : NULL; }

int tool_find(const char *id)
{
    for (int i = 0; i < tool_count(); ++i)
        if (!strcmp(tools[i].id, id)) return i;
    return -1;
}

// Kept by name, as an update may bring new tools or move them.
static char left_out[TOOLS_MAX][16];
static bool loaded;

static int place(const char *id)
{
    if (!loaded) {
        loaded = true;
        int size = store_load("tools", left_out, sizeof left_out);
        if (size < 0) size = 0;
        memset((char *)left_out + size, 0, sizeof left_out - (size_t)size);
        for (int i = 0; i < TOOLS_MAX; ++i) left_out[i][sizeof *left_out - 1] = 0;
    }
    int i = 0;
    while (i < TOOLS_MAX && strcmp(left_out[i], id)) ++i;
    return i;
}

bool tool_stays(int index)
{
    const char *id = tool_at(index)->id;
    return !strcmp(id, "phone") || !strcmp(id, "messages") || !strcmp(id, "settings");
}

bool tool_listed(int index) { return tool_stays(index) || place(tool_at(index)->id) == TOOLS_MAX; }

void tool_list(int index, bool on)
{
    if (tool_stays(index) || on == tool_listed(index)) return;
    int i = place(on ? tool_at(index)->id : "");
    if (i == TOOLS_MAX) return;
    memset(left_out[i], 0, sizeof *left_out);
    if (!on) snprintf(left_out[i], sizeof *left_out, "%s", tool_at(index)->id);
    store_save("tools", left_out, sizeof left_out);
}

int tools_listed(int *out)
{
    int n = 0;
    for (int i = 0; i < tool_count(); ++i) if (tool_listed(i)) out[n++] = i;
    return n;
}
