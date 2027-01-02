// What Phone shows until a number is typed: the calls of the past.
#pragma once
#include "app.h"

void recents_open(void);
void recents_show(const char *number); // The latest call with this number
bool recents_list(void);               // Not in one of the calls
enum app_action recents_key(enum handset_key key, int64_t now);
void recents_draw(int64_t now);
