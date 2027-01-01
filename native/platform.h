// The few things native Tools need from the system. On the phone platform.c has
// the files and the clock, and platform-alert.c what makes a noise or a light.
// platform-fake.c keeps everything in memory for the PC and the browser.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// Wall clock in ms since 1970 for a monotonic time, or 0 if it isn't set.
// Use localtime_r and mktime for anything shown or chosen in local time.
int64_t wall_clock(int64_t now);

bool clock_set(int64_t wall_ms);
// Exact means that the kernel follows a time server. Leave it alone then.
enum clock_state { CLOCK_UNSET, CLOCK_SET, CLOCK_EXACT } clock_state(void);
// A time for the screens alone, until the clock is set. A PC gives it to a test
// image over USB. 0 takes it back.
void clock_show(int64_t now, int64_t wall_ms);
// The POSIX rule is enough for localtime_r. The name is for what needs one.
void zone_set(const char *rule, const char *name);

// Small private files, such as the list of alarms. A save replaces the whole
// file or, after a power cut, leaves the old one. Load returns the size, or -1.
// A name has up to 23 letters and no slash.
int store_load(const char *name, void *data, int size);
bool store_save(const char *name, const void *data, int size);

// Sound and vibration, in order of priority. One plays at a time. Ring, alarm
// and timer repeat until they are stopped. A message plays once. Settings say how
// loud, and whether at all. Each play reads them again.
enum alert { ALERT_NONE, ALERT_MESSAGE, ALERT_TIMER, ALERT_ALARM, ALERT_RING };
void alert_play(enum alert alert);
void alert_stop(void);

// The camera's light.
void torch_set(bool on);

// Where the phone is, from whatever knows it best. Never waits. Each call keeps
// the receiver on for another ten seconds, so nobody has to switch it off. False
// if the phone has never known. Age says how many ms ago it was there.
struct position { double latitude, longitude; float metres; int64_t age; };
bool place_get(struct position *out);

// Wake the phone from standby at this wall time. One pending time, 0 clears.
void wake_at(int64_t wall_ms);

// From the kernel's generator. For salts and keys.
void random_bytes(void *out, int size);

// Only in platform-fake.c, for the simulator and the tests.
extern enum alert fake_alert;
extern int fake_plays;
extern bool fake_torch, fake_placed;
extern struct position fake_place;
extern int64_t fake_wall_offset, fake_wake;
extern enum clock_state fake_clock;
extern void (*fake_saved)(const char *name, const void *data, int size);
