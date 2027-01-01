#include "test.h"
#include "device/fake.h"
#include "platform.h"
#include "wake.h"

void wake_test(void)
{
    wake_want(WAKE_ALARMS, 5000);
    wake_want(WAKE_CALENDAR, 3000);
    CHECK(fake_wake == 3000);
    // Its next one is later, so the alarm comes first.
    wake_want(WAKE_CALENDAR, 9000);
    CHECK(fake_wake == 5000);
    wake_want(WAKE_ALARMS, 0);
    CHECK(fake_wake == 9000);
    wake_want(WAKE_CALENDAR, 0);
    CHECK(!fake_wake);
}
