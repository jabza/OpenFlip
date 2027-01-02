// The guessed city, and its reading of the rules against the C library's.
#define _POSIX_C_SOURCE 200809L
#include "test.h"
#include "home.h"
#include "phone/fake.h"
#include "platform.h"
#include "settings.h"
#include "zone-hint.h"
#include <string.h>
#include <time.h>

static const int64_t january = 1799884800000, july = 1815523200000; // 2027

static const char *guess(int country, int offset, int64_t when)
{
    int id = zone_hint(country, offset, when);
    return id < 0 ? "" : home_zone_city(id);
}

static void rules(void)
{
    // Every city over two years, in steps that come by all hours of the day.
    for (int id = 0; id <= 92; ++id) {
        zone_set(home_zone_rule(id), "");
        for (time_t t = 1798761600; t < 1798761600 + 2*366*86400; t += 5*3600 + 900) {
            time_t moved = t + 60 * zone_offset(home_zone_rule(id), (int64_t)t * 1000);
            struct tm here, there;
            localtime_r(&t, &here);
            gmtime_r(&moved, &there);
            CHECK(here.tm_yday == there.tm_yday && here.tm_hour == there.tm_hour && here.tm_min == there.tm_min);
        }
    }
    // The very minute
    CHECK(zone_offset(home_zone_rule(0), 1806195599999) == 0 && zone_offset(home_zone_rule(0), 1806195600000) == 60);
}

static void guesses(void)
{
    static const struct { int country, offset; bool summer; const char *city; } all[] = {
        { 234, 0, false, "London" }, { 234, 60, true, "London" }, { 234, 60, false, "" }, { 234, 0, true, "" },
        { 262, 60, false, "Berlin" }, { 262, 120, true, "Berlin" }, { 262, 0, false, "" },
        { 272, 60, true, "Dublin" }, { 214, 0, false, "Canary Islands" }, { 214, 120, true, "Madrid" },
        // Denver and Phoenix share the winter, Los Angeles and Phoenix the summer.
        { 310, -300, false, "New York" }, { 310, -300, true, "Chicago" }, { 311, -420, false, "" },
        { 316, -420, true, "" }, { 310, -360, true, "Denver" }, { 310, -600, true, "Honolulu" },
        { 302, -300, false, "" }, { 302, -240, true, "Toronto" }, { 302, -150, true, "St. John's" },
        // Sydney, Melbourne and Hobart never differ. Brisbane has no summer time. July is winter here.
        { 505, 660, false, "Sydney" }, { 505, 600, false, "Brisbane" }, { 505, 600, true, "" },
        { 505, 480, true, "Perth" }, { 530, 780, false, "Auckland" }, { 404, 330, false, "Mumbai" },
        { 250, 180, false, "Moscow" }, { 250, 420, false, "" }, { 724, -180, true, "Sao Paulo" },
        { 425, 180, true, "Jerusalem" }, { 0, 0, false, "" }, { -1, 0, false, "" }, { 901, 0, false, "" }
    };
    for (size_t i = 0; i < sizeof all / sizeof *all; ++i)
        CHECK(!strcmp(guess(all[i].country, all[i].offset, all[i].summer ? july : january), all[i].city));
}

void zone_hint_test(void)
{
    rules();
    guesses();
    // From the phone itself. An answer from January stays true in July.
    fake_phone_start(0);
    CHECK(phone_zone_hint() == -1);
    fake_phone_time(262, january, 60);
    CHECK(!strcmp(home_zone_city(phone_zone_hint()), "Berlin"));
    phone_update(july - january);
    CHECK(!strcmp(home_zone_city(phone_zone_hint()), "Berlin"));
    // Settings begins there, and the owner decides.
    struct phone s = { .page = HOME };
    os_open(&s, tool_find("settings"), 1000);
    press(&s, "uuodo", 1000);
    frame(&s, "settings-city", 4000);
    settings_reset(); // Back to the owner's time zone
    fake_phone_start(0);
    puts("OPENFLIP_ZONE_HINT_OK");
}
