// The owner's choices. Read one with setting(), change one with
// setting_set(). A change is saved at once and applied by whoever listens.
// Kept as text, name=value, so an update can add or drop a setting.
#pragma once
#include <stdbool.h>

// name, default, lowest, highest. Never rename one. Order doesn't matter.
#define SETTINGS(X) \
    X(guided, 0, 0, 1)              /* the first start is over */ \
    X(language, 0, 0, 99)           /* a number from lang.h */ \
    X(theme, 0, 0, 2) \
    X(large_text, 0, 0, 1) \
    X(rain, 1, 0, 1)                /* behind the clock in Matrix */ \
    X(brightness, 10, 1, 14) \
    X(keypad_light, 1, 0, 1) \
    X(screen_off, 30, 10, 300)      /* seconds */ \
    X(cover_seconds, 6, 3, 30) \
    X(cover_names, 1, 0, 1)         /* show who called on the cover */ \
    X(clock_12h, 0, 0, 1) \
    X(time_auto, 1, 0, 1) \
    X(time_zone, 0, 0, 511) \
    X(profile, 0, 0, 2)             /* 0 sound, 1 vibrate, 2 silent */ \
    X(ring_volume, 70, 0, 100) \
    X(alarm_volume, 80, 10, 100) \
    X(media_volume, 60, 0, 100) \
    X(ring_tone, 0, 0, 15) \
    X(message_tone, 0, 0, 15) \
    X(alarm_tone, 0, 0, 15) \
    X(vibrate, 1, 0, 1)             /* together with sound */ \
    X(key_tones, 0, 0, 1) \
    X(predict, 0, 0, 1)             /* one press for each letter */ \
    X(web_layouts, 1, 0, 1)         /* fit websites to this screen */ \
    X(lock_after, 0, 0, 3)          /* closed for 0, 1, 5 or 15 minutes */ \
    X(lock_notices, 1, 0, 1)        /* counts of what is waiting */ \
    X(mail_every, 30, 0, 180)       /* minutes between two checks. 0 only when Mail opens */ \
    X(mail_news, 1, 0, 2)           /* 0 nothing, 1 a notice, 2 with a sound */ \
    X(event_calendar, 0, -1, 99999) /* where new events go: -1 this phone, 0 the first one there is */

// Short texts. name, longest length in bytes.
#define TEXTS(X) \
    X(hotspot_name, 32) \
    X(hotspot_password, 63)

enum setting {
#define X(name, ...) SET_##name,
    SETTINGS(X)
#undef X
    SETTING_COUNT
};

enum setting_text {
#define X(name, ...) TEXT_##name,
    TEXTS(X)
#undef X
    TEXT_COUNT
};
enum { TEXT_SIZE = 64 };
const char *setting_text(enum setting_text id);              // "" at first
void setting_text_set(enum setting_text id, const char *text); // No line breaks

int setting(enum setting id);
int setting_find(const char *name);              // -1 if there is none
void setting_set(enum setting id, int value);   // clamps, saves, then tells the listener
void settings_load(void);
void settings_reset(void);
// One listener: the shell. Called after load for every setting, then per change.
void settings_listen(void (*changed)(enum setting id, int value));
