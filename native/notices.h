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

// The shell's side. Tick takes what the phone reports, with its message sound.
struct phone;
bool notices_tick(const struct phone *s, int64_t now);
// A line for a few seconds after something arrives. False when there is none.
bool notices_banner(const struct phone *s, int y, int h, int64_t now);
void notices_hide(void);
// The owner has this conversation in front, so there's no need to announce it.
void notices_read(const char *number);
int64_t notices_due(int64_t now); // When the line goes, or APP_IDLE
int64_t notices_tone(int64_t now); // The same for the sound of a message
bool notices_news(void);          // True once after something arrived: light the screen
