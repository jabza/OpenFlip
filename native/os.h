// The phone's own screens and the way between them: Home, Tools, the lock, the
// cover and whichever app is open. No Linux calls, so that the phone, the PC
// build and the simulator all run this. shell.c owns devices and the browser.
#pragma once
#include "app.h"
#include "power.h"
#include "phone/client.h"
#include "ui.h"
#include "update/client.h"

enum { WIDTH = UI_W, MAIN_H = UI_H, COVER_H = UI_COVER_H };
enum page { HOME, TOOLS, CAMERA, TOOL, SPLASH, PROBE, DIAL, CONFIRM_OFF, APP };
enum call { IDLE, RINGING, CONNECTED };
// What the camera and QR screens have to show. The shell owns the sensor.
enum viewer { VIEW_ABSENT, VIEW_OPENING, VIEW_LIVE, VIEW_REVIEW, VIEW_ERROR };

struct phone {
    enum page page;
    enum call call;
    enum viewer camera;
    int selection;              // Index for tool_at()
    bool closed, locked;
    bool trial, quick;
    int64_t end_guard;
    const struct app *app[4];   // Foreground first. Back returns to the next.
    enum page app_origin;
    char number[23];
    const char *notice;         // Replaces the status icons during tests
    struct power_snapshot power;
    struct phone_snapshot cell;
};

struct web_tool;
struct tool {
    const char *id, *name;
    enum ui_icon icon;
    const struct app *app;      // NULL for the kinds below
    enum { TOOL_APP, TOOL_WEB, TOOL_BROWSER, TOOL_CAMERA, TOOL_QR } kind;
    const struct web_tool *web;
};
// Tools in launcher order. Returns NULL past the end.
const struct tool *tool_at(int index);
int tool_count(void);
int tool_find(const char *id);  // -1 if this build doesn't have it
// Opens it as if it were chosen in Tools. Back returns to where it came from.
bool os_open(struct phone *s, int index, int64_t now);

// What the open web tool needs from the browser host. Derived each time and
// never queued, so a call, the lid, the lock or Back always wins over a page
// that is loading. Not shown but still open means that it may wait a while.
struct web_intent { bool open, shown; const struct web_tool *tool; };
struct web_intent web_intent(const struct phone *s);

void os_init(void);                        // Settings and what follows from them
const struct phone *os_phone(void);        // For Settings > About
void os_torch(bool on);                    // Also ui_status.torch
int64_t os_now(void);                      // The time of the last key or draw
// What the owner confirmed in Settings or the power question. The shell acts.
enum os_power { OS_STAY_ON, OS_POWER_OFF, OS_RESTART, OS_ERASE };
extern enum os_power os_power;
// What the update service last said. The shell fills it in and sets the way
// to ask for something. Without one, Settings says that it isn't available.
extern struct update_snapshot os_update;
extern void (*os_update_send)(enum update_request request);

// True if the screen changed. Lid events arrive as keys.
bool os_key(struct phone *s, enum handset_key key, int64_t now);
void os_ring(struct phone *s);
void os_wake(struct phone *s);    // Locks if there is a PIN. Call once after the start screen.
void os_hang_up(struct phone *s);
void os_leave_apps(struct phone *s);
bool os_typing(const struct phone *s); // Report a held digit as HS_HOLD_n

// Draws into ui_frame(). The Matrix moves only on Home and on the cover.
void os_draw(const struct phone *s, int64_t now);
bool os_rains(const struct phone *s);
void os_rain_start(int64_t now);
void os_rain(const struct phone *s, int64_t now); // Only the moving part
enum { OS_RAIN_MS = 66 };
// When to draw again if nothing happens, or APP_IDLE.
int64_t os_next(const struct phone *s, int64_t now);

// The typed start screen. Returns the ms from its start to its next change.
int os_splash(int age);
enum { OS_SPLASH_MS = 1800 };
extern void (*os_draw_scanner)(void);  // Set by a build with a camera
