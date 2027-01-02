// Follows a journey by train while it goes on: platform, delays and the stops on the way, from National Rail's live
// departure board. That needs a key, which everyone gets for free and which the owner puts onto the phone once.
//
// The one that's followed shows in the notice of what goes on right now (notices.h) and in Trains. A ticket for
// certain trains is followed by itself from an hour before.
#pragma once
#include "app.h"
#include <stdbool.h>
#include <stdint.h>

enum { LEGS = 6 };
struct leg { char from[4], to[4]; int16_t leave, arrive; };     // Minutes after midnight, and on and on after the next one
struct trip { int32_t day, legs; struct leg leg[LEGS]; };       // The day as in when.h. No legs: there is no trip

// Shows one, and follows it if it's soon. Call from key(), as app_go().
void track_open(const struct trip *t);
// The next trains from here to there, to choose one that is followed then
void track_choose(const char *from, const char *to);
const struct trip *track_trip(void);      // The one that's followed, or NULL
bool track_busy(void);                    // Waits for an answer, so the phone must not fall asleep
void track_forget(void);                  // The journey and the key
void track_tick(int64_t now);
int64_t track_next(int64_t now);
extern const struct app journey_app;
#define TRACK_ARG "journey"               // Opens it with app_show("trains", TRACK_ARG)

// From the tickets: the journey that goes on at this time, or else the next one. False if there's none.
bool tickets_next(struct trip *out, int64_t wall);
int64_t track_end(const struct trip *t);  // When it arrives by the timetable, in wall clock ms
int64_t track_start(const struct trip *t);
void track_learnt(void);                  // The tickets changed
