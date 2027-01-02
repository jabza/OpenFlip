#include "test.h"
#include "device/fake.h"
#include "home.h"
#include "phone/fake.h"
#include "platform.h"
#include "settings.h"
#include <string.h>
#include <strings.h>

enum { MINUTE = 60000 };
static struct phone s;
static int64_t now;

static void set_clock(int64_t wall) { fake_wall_offset = wall - now; }

static int home_city_of(const char *name)
{
    home_cities_sort();
    for (int i = 0; i < home_cities(); ++i) if (!strcmp(home_zone_city(home_city(i)), name)) return home_city(i);
    CHECK(!"a city");
    return 0;
}

static void open_clock(void)
{
    os_leave_apps(&s);
    CHECK(os_open(&s, tool_find("clock"), now));
}

static void add(const char *city)
{
    press(&s, ">", now);
    int i = 0;
    for (; strcmp(home_zone_city(home_city(i)), city); ++i) {
        CHECK(i + 1 < home_cities());
        press(&s, "d", now);
    }
    press(&s, "o", now);
}

static const char *wanted;
static bool seen;
// Matrix writes titles in capitals.
static void look(const char *text, bool cut) { (void)cut; seen |= !strcasecmp(text, wanted); }
static bool shows(const char *text)
{
    wanted = text;
    seen = false;
    ui_watch = look;
    os_draw(&s, now);
    ui_watch = NULL;
    return seen;
}

static void cities(void)
{
    // Saturday 2 January 2027, 18:12 in London
    set_clock(1798913520000);
    store_save("cities", "", 0);
    open_clock();
    unsigned none = frame(&s, "clock", now);
    CHECK(shows("18:12") && os_next(&s, now) == now + MINUTE);
    add("New York");
    CHECK(shows("New York") && shows("13:12"));
    add("Mumbai"); // Half an hour off
    CHECK(shows("23:42"));
    add("Tokyo");  // Tomorrow already
    CHECK(shows("Sun 03:12"));
    frame(&s, "clock-cities", now);
    press(&s, "o", now);
    CHECK(shows("Tokyo") && shows("03:12") && shows("Sun 03 Jan") && shows("9 h ahead"));
    frame(&s, "clock-city", now);
    press(&s, "buo", now);
    CHECK(shows("Mumbai") && shows("5 h 30 min ahead"));
    press(&s, "buo", now);
    CHECK(shows("New York") && shows("5 h behind"));

    // For two weeks in March New York already has summer time and London doesn't.
    set_clock(1805544000000); // 20 March, 12:00
    CHECK(shows("08:00") && shows("4 h behind"));
    press(&s, "b", now);

    // The city of this phone moves the differences, and not the others' times.
    setting_set(SET_time_zone, home_city_of("Berlin"));
    CHECK(shows("08:00") && shows("13:00"));
    press(&s, "o", now);
    CHECK(shows("5 h behind"));
    setting_set(SET_time_zone, 0);
    setting_set(SET_clock_12h, 1);
    set_clock(1798913520000);
    CHECK(shows("1:12") && shows("pm"));
    frame(&s, "clock-city-12h", now);
    press(&s, "b", now);
    CHECK(shows("1:12pm") && shows("Sun 3:12am"));
    frame(&s, "clock-cities-12h", now);
    setting_set(SET_clock_12h, 0);

    // One that is there already is only chosen. They stay over a restart.
    add("New York");
    open_clock();
    press(&s, "u", now);
    CHECK(shows("New York") && shows("Mumbai") && shows("Tokyo"));
    press(&s, "dddo>", now); // Deletes New York. The next one takes its place.
    CHECK(!shows("New York") && shows("Mumbai"));
    press(&s, "o>o>", now);
    CHECK(!shows("Mumbai") && !shows("Tokyo") && s.app[0] == &clock_app);
    open_clock();
    CHECK(frame(&s, "clock", now) == none);

    // Twelve at most
    static const char *const many[] = { "Accra", "Athens", "Berlin", "Cairo", "Dubai", "Helsinki", "Lagos", "Lima", "Madrid", "Oslo", "Paris", "Rome" };
    for (int i = 0; i < 12; ++i) add(many[i]);
    press(&s, ">", now);
    CHECK(shows("Delete one first. There is room for 12."));
    frame(&s, "clock-full", now);
    press(&s, "uuuuuuuuuuuuo", now);
    CHECK(s.app[0] == &timer_app);
    store_save("cities", "", 0);

    // Without a clock there is no time anywhere.
    set_clock(1);
    open_clock();
    add("Tokyo");
    CHECK(shows("Clock not set") && os_next(&s, now) == APP_IDLE);
    frame(&s, "clock-not-set", now);
    press(&s, "o", now);
    CHECK(shows("Tokyo") && shows("--:--"));
    press(&s, ">", now);
}

static int64_t this_moment(void) { return now; }

// The left softkey leads to the page that sets the clock.
static void setting_it(void)
{
    set_clock(1798913520000);
    CHECK(setting(SET_time_auto));
    open_clock();
    press(&s, "<", now);
    CHECK(s.app[0] == &settings_app && shows("Set clock"));
    frame(&s, "clock-settings", now);
    press(&s, "o", now);
    frame(&s, "clock-set", now);
    // The digits go through the time and on to the date.
    press(&s, "0905" "14" "02" "28", now);
    frame(&s, "clock-typed", now);
    press(&s, "o", now);
    CHECK(shows("Clock set. Automatic is off now.") && !setting(SET_time_auto));
    CHECK(fake_by_hand > 0); // So no network sets it back.
    now += 5000; // The note is gone
    press(&s, "b", now);
    CHECK(s.app[0] == &clock_app && shows("09:05") && shows("Mon 14 Feb"));

    // Half a number, no such day, and the day that a month lacks
    press(&s, "<orr" "0", now);
    frame(&s, "clock-half", now);
    press(&s, "r0", now);
    frame(&s, "clock-half-month", now);
    press(&s, "ob", now);
    CHECK(shows("09:05") && shows("Sat 01 Jan"));
    press(&s, "<orr" "31" "02" "o" "b", now);
    CHECK(shows("Tue 29 Feb")); // 2028
    press(&s, "<olduo" "b", now); // 2027 and back
    CHECK(shows("Mon 28 Feb"));
    CHECK(!setting(SET_time_auto));

    // With am and pm
    setting_set(SET_clock_12h, 1);
    press(&s, "<o" "0730u", now);
    frame(&s, "clock-set-12h", now);
    press(&s, "ob", now);
    CHECK(shows("7:30"));
    setting_set(SET_clock_12h, 0);
    CHECK(shows("19:30"));
    setting_set(SET_time_auto, 1);
    CHECK(!fake_by_hand);
}

void clock_test(void)
{
    int64_t offset = fake_wall_offset;
    now = 1000;
    fake_phone_start(now);
    s = (struct phone){ .page = HOME };
    os_init();
    cities();
    int64_t (*was)(void) = fake_now;
    fake_now = this_moment;
    setting_it();
    fake_now = was;
    os_leave_apps(&s);
    fake_wall_offset = offset;
}
