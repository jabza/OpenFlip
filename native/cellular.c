#include "cellular.h"
#include "phone/phone.h"
#include "platform.h"
#include "settings.h"

// The network tells whole seconds, and some of them late. So a clock that's a
// little ahead is never turned back.
bool cellular_tick(int64_t now)
{
    enum { BEHIND = 2000, AHEAD = 10000, FRESH = 12*3600*1000 };
    static const int64_t year_2026 = 1767225600000, year_2100 = 4102444800000;
    struct phone_time t;
    if (!setting(SET_time_auto) || !phone_time(&t) || t.age > FRESH || t.wall < year_2026 || t.wall >= year_2100) return false;
    enum clock_state state = clock_state();
    int64_t off = t.wall - wall_clock(now);
    if (state == CLOCK_EXACT || (state == CLOCK_SET && off <= BEHIND && off >= -AHEAD)) return false;
    return clock_set(t.wall);
}
