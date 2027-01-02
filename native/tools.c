// What Tools offers, by name in the language that is set. Notices isn't one of
// them: the envelope key opens it.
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
    APP_TOOL("mail", MAIL, mail_app),
    APP_TOOL("contacts", CONTACTS, contacts_app),
    APP_TOOL("clock", CLOCK, clock_app),
    APP_TOOL("calendar", CALENDAR, calendar_app),
    APP_TOOL("calculator", CALCULATOR, calculator_app),
    APP_TOOL("files", FILES, files_app),
    APP_TOOL("hue", BRIGHTNESS, hue_app),
    APP_TOOL("spotify", SPOTIFY, spotify_app),
    APP_TOOL("settings", SETTINGS, settings_app),
    { .id = "browser", .name = N_("Browser"), .icon = UI_ICON_BROWSER, .kind = TOOL_BROWSER },
    { .id = "camera", .name = N_("Camera"), .icon = UI_ICON_CAMERA, .kind = TOOL_CAMERA },
    { .id = "qr", .name = N_("QR Scanner"), .icon = UI_ICON_QR, .kind = TOOL_QR },
};
static struct tool tools[COUNT(native) + COUNT(web_tools)];
static int count;
_Static_assert(COUNT(native) + COUNT(web_tools) <= TOOLS_MAX, "room for all tools");

int tool_count(void)
{
    if (count) return count;
    for (int i = 0; i < COUNT(native); ++i) {
        tools[count] = native[i];
        if (native[i].app) tools[count].name = native[i].app->name;
        ++count;
    }
    for (int i = 0; i < COUNT(web_tools); ++i)
        tools[count++] = (struct tool){ .id = web_tools[i].id, .name = web_tools[i].name, .icon = web_tools[i].icon,
                                        .kind = TOOL_WEB, .web = &web_tools[i] };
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

int tools_by_name(int *out)
{
    for (int i = 0; i < tool_count(); ++i) {
        int at = i;
        while (at && phone_name_order(T(tools[out[at-1]].name), T(tools[i].name)) > 0) { out[at] = out[at-1]; --at; }
        out[at] = i;
    }
    return count;
}

int tools_listed(int *out)
{
    int n = 0, all = tools_by_name(out);
    for (int i = 0; i < all; ++i) if (tool_listed(out[i])) out[n++] = out[i];
    return n;
}
