// Home, the cover, the lock screen's clock and the tool that each key opens.
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum home_key { HOME_UP, HOME_LEFT, HOME_RIGHT, HOME_KEYS };
int home_key_tool(enum home_key key);               // tool_at() index, or -1
void home_key_set(enum home_key key, const char *id);

// Time as the owner wants it, or "--:--" before the clock is set.
void clock_text(char *out, int size, int64_t now);
void date_text(char *out, int size, int64_t now); // "Fri 01 Jan"

void home_zone(int id);              // A city by its saved number
const char *home_zone_city(int id);
// All cities by name, as the owner's language sorts them. Sort them again for
// each list, since that may have changed.
void home_cities_sort(void);
int home_cities(void);
int home_city(int i);                // The number of one
bool home_zone_place(int id, double *latitude, double *longitude); // Where that city is. False for UTC
const char *home_zone_rule(int id);  // "GMT0BST,M3.5.0/1,M10.5.0"
const char *home_zone_name(int id);          // \"Europe/Berlin\"

int home_clock(int y, int64_t now);  // Large time with the date. Returns the y below.
enum { ALERTS_H = 30 };
bool home_alerts(int bottom);        // One line: missed calls and new messages
