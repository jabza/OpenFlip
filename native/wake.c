#include "wake.h"
#include "platform.h"

void wake_want(enum wake_who who, int64_t wall_ms)
{
    static int64_t wanted[WAKE_USERS], set;
    wanted[who] = wall_ms;
    int64_t first = 0;
    for (int i = 0; i < WAKE_USERS; ++i)
        if (wanted[i] && (!first || wanted[i] < first)) first = wanted[i];
    if (first != set) wake_at(set = first);
}
