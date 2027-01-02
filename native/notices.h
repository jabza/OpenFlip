// What is waiting for the owner. Missed calls and unread texts come from the
// phone's records, so reading one anywhere takes it off the list. Anything else
// is posted here and kept until it's cleared, also over a restart.
#pragma once
#include "ui.h"
#include <stdbool.h>
#include <stdint.h>

struct notice {
    char key[24];             // One notice per key. A newer one replaces it.
    char title[64], text[80];
    char tool[16], arg[32];   // What OK opens, see app_show(). May be empty.
    int64_t when;             // Wall clock in ms
};
// Keeps it and shows it for a moment, also on a closed phone. The sound is up
// to the caller, with alert_play().
void notice_post(const struct notice *n);
void notice_clear(const char *key);
int notice_count(void);       // Posted ones only. Without calls and texts.

// What goes on right now, such as a ride. Each tool may have one. Until it is over it stays at the top of Notices,
// and Home, the lock and the cover show the one that told something last.
struct live_notice {
    char tool[16], arg[32];   // What OK opens, as above
    char title[64], text[80]; // With Names outside off the closed phone leaves out the text
    char tag[16];             // At the right of the title, such as 4 min or 14:32
};
// Call it with each word about it, also if nothing changed. Three minutes after the last one it says since when it
// doesn't know, and after an hour it goes. Tell lights the phone and sounds. True if something changed.
bool live_show(const struct live_notice *n, bool tell);
void live_end(const char *tool);
const struct live_notice *live_now(const char *tool); // NULL if it has none
bool live_old(const char *tool); // No word for three minutes

// The shell's side. Tick takes what the phone reports, with its message sound.
struct phone;
bool notices_tick(int64_t now);
// A line for a few seconds after something arrives. False when there is none.
bool notices_banner(const struct phone *s, int y, int h, int64_t now);
void notices_hide(void);
// What goes on, in one or two lines that end at bottom. Returns their height, or 0.
enum { LIVE_H = 46 };
int notices_live(int bottom);
// The same for the cover: what goes on, or else the newest notice. Both say how many there are.
enum { NEWEST_H = 30 };
int notices_newest(int bottom);
int notices_signs(enum ui_icon out[5]); // One for each kind that waits, for the status bar. Returns how many.
// The owner has this conversation in front, so there's no need to announce it.
void notices_read(const char *number);
int64_t notices_due(int64_t now); // When the line goes, or APP_IDLE
void notices_sound(void);       // That of a message, except during a call. Music is quiet for it
int64_t notices_tone(int64_t now); // The same for the sound of a message
bool notices_news(void);          // True once after something arrived: light the screen
