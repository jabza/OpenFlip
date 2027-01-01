#include "wake.h"
#include "platform.h"

void wake_want(enum wake_who who, int64_t wall_ms)
{
    static int64_t want[WAKE_USERS];
    if (want[who] == wall_ms) return;
    want[who] = wall_ms;
    int64_t first = 0;
    for (int i = 0; i < WAKE_USERS; ++i)
        if (want[i] && (!first || want[i] < first)) first = want[i];
    wake_at(first);
}
