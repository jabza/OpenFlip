// The screen lock. A PIN of four to eight digits, kept as a salted hash.
// It keeps people out of the screens. It does not encrypt what is stored.
#pragma once
#include "keys.h"
#include <stdbool.h>
#include <stdint.h>

enum { PIN_MIN = 4, PIN_MAX = 8 };
bool lock_enabled(void);
bool lock_set(const char *pin);      // False unless it's all digits of that length
void lock_clear(void);
// Five wrong tries cost a wait, then each further one doubles it. The count
// is saved before the answer, so taking the battery out doesn't reset it.
enum lock_answer { LOCK_WRONG, LOCK_RIGHT, LOCK_WAIT };
enum lock_answer lock_try(const char *pin, int64_t now);
int lock_wait(int64_t now);          // Seconds until the next try is allowed

void lock_show(void);                // Forget digits from an earlier visit
enum lock_event { LOCK_IGNORED, LOCK_DRAW, LOCK_OPEN, LOCK_EMERGENCY } lock_key(enum handset_key key, int64_t now);
void lock_draw(int64_t now);
int64_t lock_next(int64_t now);
