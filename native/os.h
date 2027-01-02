// The phone's own screens and the way between them: Home, Tools, the lock, the
// cover and whichever app is open. No Linux calls, so that the phone, the PC
// build and the simulator all run this. shell.c owns devices and the browser.
#pragma once
#include "app.h"
#include "power.h"
#include "calls.h"
#include "hardware.h"
#include "phone/phone.h"
#include "ui.h"
#include "update/client.h"

enum { WIDTH = UI_W, MAIN_H = UI_H, COVER_H = UI_COVER_H };
enum page { HOME, TOOLS, CAMERA, QR_TEXT, SPLASH, PROBE, APP }; // QR_TEXT shows what a code in the camera says
// What the camera has to show. The shell owns the sensor.
enum viewer { VIEW_ABSENT, VIEW_OPENING, VIEW_LIVE, VIEW_REVIEW, VIEW_ERROR };

struct phone {
    enum page page;
    enum call call;
    enum viewer camera;
    int selection;              // Index for tool_at(), or -1 for the first in the list
    bool closed, locked;
    bool emergency;             // The dialler in front of the lock
    bool trial, quick;
    bool leaving;               // Asks whether to restart or power off, above all but a call and an alarm
    const struct app *app[4];   // Foreground first. Back returns to the next.
    enum page app_origin, tool_origin; // tool_origin is for the camera
    const char *notice;         // Replaces the status icons during tests
    struct power_snapshot power;
    const struct app *popup;    // A ringing alarm, above all but a call
};

struct web_tool;
struct tool {
    const char *id, *name;
    enum ui_icon icon;
    const struct app *app;      // NULL for the kinds below
    enum { TOOL_APP, TOOL_WEB, TOOL_BROWSER, TOOL_CAMERA } kind;
    const struct web_tool *web;
};
// In no order that means something. Returns NULL past the end.
const struct tool *tool_at(int index);
int tool_count(void);
int tool_find(const char *id);  // -1 if this build doesn't have it
// Settings, Tools says which ones are in the list. The others still open when
// something else asks for them.
int tools_listed(int *out);     // Their places for tool_at(), by name. out has room for TOOLS_MAX.
int tools_by_name(int *out);    // All of them
bool tool_listed(int index);
bool tool_stays(int index);     // Phone, Messages and Settings can't be left out.
void tool_list(int index, bool on);
enum { TOOLS_MAX = 32 };
// Opens it as if it were chosen in Tools. Back returns to where it came from.
bool os_open(struct phone *s, int index, int64_t now);

// The camera read this QR code. A line over the picture says what it is until it's
// out of view, and the right softkey opens it. True if the screen changed.
bool os_camera_code(struct phone *s, const void *data, size_t size, int64_t now);

// What the open web tool needs from the browser host. Derived each time and
// never queued, so a call, the lid, the lock or Back always wins over a page
// that is loading. Not shown but still open means that it may wait a while, and
// stays that it goes on for as long as it takes, such as the page of a ride.
struct web_intent { bool open, shown, stays; const struct web_tool *tool; };
struct web_intent web_intent(const struct phone *s);

void os_init(void);                        // Settings and what follows from them
const struct phone *os_phone(void);        // For Settings > About
// What plays in the background: a line on Home and the cover, and whether the phone
// must not fall asleep meanwhile
struct running { enum ui_icon icon; char text[200]; bool awake; };
bool os_awake(void);                       // Something goes on, and the phone must not fall asleep
bool os_noted(void);                       // a banner or the volume lies over the screen
int os_note_top(void);                     // Where that begins, or else where the page ends
void os_torch(bool on);                    // Also ui_status.torch
extern bool os_again;                      // The key that os_key() gets was not pressed once more: it's held
extern unsigned os_press;                  // Which press it is. One that only lit the screen counts too, and never gets here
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
// Call on each loop, after phone_update(). Does what is due without a key, such
// as an alarm. True if the screen changed. os_due() is when to call it again.
bool os_tick(struct phone *s, int64_t now);
int64_t os_due(int64_t now);
// Shows an app that nobody opened, also while the phone is closed or locked. It
// stays until its key() says APP_BACK. Draw for the cover if os_phone()->closed.
void os_popup(const struct app *app);
void os_popup_done(const struct app *app); // From a tick, when nobody answered
bool os_urgent(const struct phone *s); // A call or a popup keeps the screen lit
void os_ring(struct phone *s);    // For tests of what a call interrupts
void os_wake(struct phone *s);    // Locks if there is a PIN. Call once after the start screen.
void os_hang_up(struct phone *s);
void os_leave_apps(struct phone *s);
bool os_typing(const struct phone *s); // Report a held digit as HS_HOLD_n
bool os_bright(const struct phone *s, int64_t now); // An app wants full light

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
