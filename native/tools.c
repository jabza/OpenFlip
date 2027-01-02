// What Tools offers, and in which order. Seven fit on the screen.
#include "lang.h"
#include "os.h"
#include <stddef.h>
#include <string.h>
#include "web/tool.h"
#include "web-tools.h"

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define APP_TOOL(key, sign, a) { .id = key, .icon = UI_ICON_##sign, .app = &a }
static const struct tool native[] = {
    APP_TOOL("notices", BELL, notices_app),
    APP_TOOL("phone", PHONE, phone_app),
    APP_TOOL("messages", MESSAGES, messages_app),
    APP_TOOL("contacts", CONTACTS, contacts_app),
    APP_TOOL("recents", RECENTS, recents_app),
    APP_TOOL("alarms", ALARM, alarms_app),
    APP_TOOL("calendar", CALENDAR, calendar_app),
    APP_TOOL("notes", NOTES, notes_app),
    APP_TOOL("calculator", CALCULATOR, calculator_app),
    APP_TOOL("timer", TIMER, timer_app),
    APP_TOOL("stopwatch", STOPWATCH, stopwatch_app),
    APP_TOOL("torch", TORCH, torch_app),
    APP_TOOL("hue", BRIGHTNESS, hue_app),
    APP_TOOL("settings", SETTINGS, settings_app),
    { .id = "browser", .name = N_("Browser"), .icon = UI_ICON_BROWSER, .kind = TOOL_BROWSER },
    { .id = "camera", .name = N_("Camera"), .icon = UI_ICON_CAMERA, .kind = TOOL_CAMERA },
    { .id = "qr", .name = N_("Scan code"), .icon = UI_ICON_QR, .kind = TOOL_QR },
};
// An id that this build doesn't have is skipped. Web tools that aren't listed
// follow at the end, so a new one shows up without a change here.
static const char *const order[] = {
    "notices", "phone", "messages", "contacts", "whatsapp", "browser", "uber", "alarms", "calendar", "settings",
    "camera", "torch", "hue", "notes", "calculator", "timer", "stopwatch", "recents", "wikipedia", "youtube", "spotify",
    "qr"
};
static const struct { const char *id; enum ui_icon icon; } web_icons[] = {
    { "whatsapp", UI_ICON_WHATSAPP }, { "uber", UI_ICON_UBER }, { "wikipedia", UI_ICON_WIKIPEDIA },
    { "youtube", UI_ICON_YOUTUBE }, { "spotify", UI_ICON_SPOTIFY }, { "maps", UI_ICON_MAP }
};
static struct tool tools[COUNT(native) + COUNT(web_tools)];
static int count;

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
            struct tool t = { .id = id, .name = web_tools[i].name, .icon = UI_ICON_WEB, .kind = TOOL_WEB,
                              .web = &web_tools[i] };
            for (int k = 0; k < COUNT(web_icons); ++k)
                if (!strcmp(web_icons[k].id, id)) t.icon = web_icons[k].icon;
            tools[count++] = t;
            return;
        }
}

int tool_count(void)
{
    if (!count) {
        for (int i = 0; i < COUNT(order); ++i) add(order[i]);
        for (int i = 0; i < COUNT(native); ++i) add(native[i].id);
        for (int i = 0; i < COUNT(web_tools); ++i) add(web_tools[i].id);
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
