// Typing a time of day in large digits, for an alarm and for the clock itself.
#pragma once
#include "keys.h"
#include <stdbool.h>

struct time_entry {
    int hour, minute;    // The hour as it is typed: 1 to 12 with am or pm
    bool pm, half;
    int field, own, all; // own: the hour, the minute, and am or pm. The caller may have more behind them.
    bool typed;          // One digit of two
};
void time_entry_open(struct time_entry *e, int hour, int minute, int more);
int time_entry_hour(const struct time_entry *e); // 0 to 23
// Left and Right go through all fields. The rest is only for its own.
bool time_entry_key(struct time_entry *e, enum handset_key key);
int time_entry_draw(const struct time_entry *e, int y); // Returns the y below
