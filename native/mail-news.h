// What the shell does about mail in the background.
#pragma once
#include <stdint.h>

void mail_tick(int64_t now);
int64_t mail_due(int64_t now);
void mail_asked(int64_t now);  // A check began elsewhere
int mail_fresh(void);          // How many came since Mail was last open
void mail_seen(void);
