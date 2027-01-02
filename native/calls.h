// The call screen. It covers everything else for as long as there is a call,
// also with the phone closed or locked. And the one way to start a call.
#pragma once
#include "keys.h"
#include <stdbool.h>
#include <stdint.h>

enum call { IDLE, RINGING, CONNECTED };
enum call calls_state(void);
// HS_CLOSED tells it about the lid. A volume key also works with the lid closed.
bool calls_key(enum handset_key key, int64_t now);
void calls_draw(bool closed, int64_t now);
int64_t calls_next(int64_t now); // For the running time, or APP_IDLE
bool calls_tick(int64_t now);    // Starts and stops the ringing. True to draw again.

// Why an ordinary call can't be made now, or NULL. Emergency calls still can.
struct call_trouble { const char *what, *advice; };
const struct call_trouble *calls_trouble(void);
// Only for a key that the owner pressed to call this number. If it can't be
// called the owner sees why, over whichever page is open, and it returns false.
bool calls_dial(const char *number, int64_t now);
// The same for a chat of Messages: by phone, or over Signal or Telegram.
void calls_chat(int64_t chat, bool video, int64_t now);
void calls_note(int64_t now);         // That reason, for a few seconds
bool calls_note_clear(void);          // True if there was one
int64_t calls_note_due(int64_t now);  // When it goes, or APP_IDLE
// A number for the screen, spaced as people write it. Good for the next few calls.
const char *calls_number(const char *number);
