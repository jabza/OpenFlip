// Settings and the phone service against the simulated phone.
#include "test.h"
#include "cellular.h"
#include "phone/fake.h"
#include "platform.h"
#include "settings.h"
#include <string.h>

static bool shown(int flight, int cellular, int data, int roaming)
{
    return setting(SET_flight) == flight && setting(SET_cellular) == cellular &&
           setting(SET_mobile_data) == data && setting(SET_roaming) == roaming;
}

static bool tick(int64_t now)
{
    phone_update(now);
    return cellular_tick(now);
}

static void radio(void)
{
    struct phone_apn apn = { .name = "internet.demo", .roaming = true };
    struct phone_status s;
    fake_phone_start(0);
    phone_radio(false);
    phone_data(false);
    phone_apn_save(&apn);
    int before = fake_phone_commands();
    // The defaults say on. Loading them, and Settings at their defaults again, sends nothing.
    settings_load();
    CHECK(shown(0, 1, 1, 0) && tick(0) && shown(0, 0, 0, 1));
    settings_reset();
    CHECK(shown(0, 1, 1, 0) && tick(10) && shown(0, 0, 0, 1) && !tick(20));
    setting_set(SET_ring_volume, 30);
    CHECK(fake_phone_commands() == before);
    // What the owner changes does.
    setting_set(SET_cellular, 1);
    phone_status(&s);
    CHECK(s.radio && fake_phone_commands() == before + 1);
    tick(30);
    setting_set(SET_mobile_data, 1);
    setting_set(SET_roaming, 0);
    phone_status(&s);
    CHECK(phone_apn(&apn) && !apn.roaming && !strcmp(apn.name, "internet.demo") && s.data == PHONE_DATA_ON);
    tick(40);
    CHECK(shown(0, 1, 1, 0) && fake_phone_commands() == before + 3);
    // Flight mode remembers that the radio was on.
    setting_set(SET_flight, 1);
    phone_status(&s);
    CHECK(!s.radio);
    tick(50);
    CHECK(shown(1, 1, 1, 0));
    setting_set(SET_flight, 0);
    tick(60);
    phone_status(&s);
    CHECK(s.radio && shown(0, 1, 1, 0) && fake_phone_commands() == before + 5);
    // An emergency call in flight mode turned it on.
    setting_set(SET_flight, 1);
    tick(70);
    phone_radio(true);
    before = fake_phone_commands();
    tick(80);
    CHECK(shown(0, 1, 1, 0) && fake_phone_commands() == before);
}

static void network_clock(void)
{
    static const int64_t noon = 1798804800000;
    fake_phone_start(0);
    tick(0);
    clock_show(0, noon);
    int64_t was = fake_wall_offset;
    // A little off is as good as the network knows it. Never back by a little.
    static const int64_t fine[] = { 0, 2000, -2000, -9000 }, far[] = { 2001, 60000, -11000, -86400000 };
    for (int i = 0; i < 4; ++i) {
        fake_phone_time(234, noon + fine[i], 0);
        CHECK(!tick(0) && fake_wall_offset == was);
    }
    for (int i = 0; i < 4; ++i) {
        clock_show(0, noon);
        fake_phone_time(234, noon + far[i], 0);
        CHECK(tick(0) && fake_wall_offset != was);
    }
    // Something better keeps it, the owner does, or the network talks nonsense.
    clock_show(0, noon);
    fake_phone_time(234, noon + 3600000, 0);
    fake_clock = CLOCK_EXACT;
    CHECK(!tick(0));
    fake_clock = CLOCK_SET;
    setting_set(SET_time_auto, 0);
    CHECK(!tick(0));
    setting_set(SET_time_auto, 1);
    CHECK(tick(0));
    clock_show(0, noon);
    fake_phone_time(234, 1767225599000, 0);
    CHECK(!tick(0));
    fake_phone_time(234, 4102444800000, 0);
    CHECK(!tick(0));
    // Yesterday's answer is too old. One that only the display has isn't set.
    fake_phone_time(234, noon + 3600000, 0);
    CHECK(!tick(13 * 3600000LL) && fake_wall_offset == was);
    fake_phone_time(234, noon + 13 * 3600000LL, 0);
    CHECK(!tick(13 * 3600000LL));
    fake_clock = CLOCK_UNSET;
    CHECK(tick(13 * 3600000LL));
    fake_clock = CLOCK_SET;
}

void cellular_test(void)
{
    int64_t offset = fake_wall_offset;
    radio();
    network_clock();
    fake_wall_offset = offset;
    fake_phone_start(0);
    settings_reset();
    tick(0);
    puts("OPENFLIP_CELLULAR_OK");
}
