// The owner's places: Home, Work and the last ones they went to, kept once for
// every tool. And the page of one place, with what can be done there.
#pragma once
#include <stdbool.h>

struct spot { double latitude, longitude; char name[80], address[120]; };
enum { SPOT_HOME, SPOT_WORK, SPOT_LAST, SPOTS = SPOT_LAST + 6 };

const struct spot *spot_at(int i);           // NULL if nothing is kept there
void spot_keep(int i, const struct spot *s); // as Home or Work
void spot_used(const struct spot *s);        // comes first among the last ones
void spot_drop(int i);
void spots_forget(void);                     // the last ones. Home and Work stay

// Metres from where the phone is, or -1 if it doesn't know.
double spot_metres(double latitude, double longitude);
// "350 m" or "1.2 km". Empty if the phone doesn't know.
void spot_distance(char *out, int size, double latitude, double longitude);
double spot_apart(const struct spot *a, const struct spot *b);  // in metres, straight
void spot_length(char *out, int size, double metres);           // as spot_distance writes it
// Roughly where the owner is, to look for a name there first: where the phone was last, one of their places, or
// the city of the clock. False if nothing tells.
bool spot_region(double *latitude, double *longitude);

// The page of a place. Go gets the row that was chosen, and opens something.
void spot_open(const struct spot *s, const char *const *rows, int count, void (*go)(const struct spot *s, int row));
