#include "test.h"
#include "device/fake.h"
#include "home.h"
#include "lock.h"
#include "notices.h"
#include "phone/fake.h"
#include "platform.h"
#include "settings.h"
#include <string.h>

enum { MINUTE = 60000, HOUR = 60*MINUTE, DAY = 24*HOUR };
static struct phone s;
static int64_t now;

// Wall clock in 2027, in UTC. London keeps that in winter.
static int64_t utc(int month, int day, int hour, int minute)
{
    static const int before[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    return 1798761600000 + (before[month-1] + day - 1) * (int64_t)DAY + hour*HOUR + minute*MINUTE;
}
static void set_clock(int64_t wall) { fake_wall_offset = wall - now; }

// Goes from one thing that is due to the next, as the phone does.
static void pass(int64_t ms)
{
    int64_t end = now + ms, due;
    int steps = 0;
    for (os_tick(&s, now); (due = os_due(now)) <= end; os_tick(&s, now)) {
        CHECK(++steps < 100);
        now = due;
    }
    now = end;
    phone_update(now);
    os_tick(&s, now);
}

static void restart(void)
{
    s = (struct phone){ .page = HOME };
    os_init();
}

static void open_alarms(void)
{
    now += 5000; // A note from before is gone.
    os_leave_apps(&s);
    CHECK(os_open(&s, tool_find("clock"), now));
    press(&s, "d", now); // Past the timer
}

static void add(const char *digits)
{
    open_alarms();
    press(&s, ">", now);
    press(&s, digits, now);
    press(&s, "o", now);
}

static void delete_all(void)
{
    open_alarms();
    while (os_key(&s, HS_LEFT_SOFT, now) && s.page == APP) press(&s, "uoo", now); // On the timer's row it goes back
    os_leave_apps(&s);
    CHECK(!fake_wake && !ui_status.alarm);
}

static void days(void)
{
    // On Friday night: tomorrow morning, then only on weekdays.
    set_clock(utc(1, 1, 23, 0));
    add("0630");
    CHECK(fake_wake == utc(1, 2, 6, 30) && ui_status.alarm);
    press(&s, "<do>bb", now);
    CHECK(fake_wake == utc(1, 4, 6, 30));
    press(&s, "o", now);
    CHECK(!fake_wake && !ui_status.alarm);
    press(&s, "o", now);
    // Only on Mondays. Once it has passed, that is in a week.
    press(&s, "rdo>>>obb", now);
    CHECK(fake_wake == utc(1, 4, 6, 30));
    set_clock(utc(1, 4, 6, 30) - 1000);
    press(&s, "oo", now);
    CHECK(fake_wake == utc(1, 4, 6, 30));
    set_clock(utc(1, 4, 6, 30));
    press(&s, "oo", now);
    CHECK(fake_wake == utc(1, 11, 6, 30));
    delete_all();

    // Midnight, and the ends of a month and a year.
    set_clock(utc(1, 31, 23, 58));
    add("0000");
    CHECK(fake_wake == utc(2, 1, 0, 0));
    pass(2*MINUTE);
    CHECK(s.popup);
    press(&s, "<o", now);
    CHECK(fake_wake == utc(2, 2, 0, 0));
    set_clock(utc(12, 31, 23, 30));
    press(&s, "oo", now);
    CHECK(fake_wake == utc(12, 32, 0, 0));
    delete_all();

    // 28 March: 01:00 is followed by 02:00. That night is an hour shorter.
    set_clock(utc(3, 27, 22, 0));
    add("0730");
    CHECK(fake_wake == utc(3, 28, 6, 30));
    delete_all();
    add("0130"); // There is no 01:30. It rings half an hour after the change.
    press(&s, "rdo>>>bb", now); // Every day
    CHECK(fake_wake == utc(3, 28, 1, 30));
    set_clock(utc(3, 28, 1, 30));
    pass(0);
    press(&s, "<", now);
    CHECK(fake_wake == utc(3, 29, 0, 30));
    delete_all();

    // 31 October: 02:00 is followed by 01:00. That night is an hour longer.
    set_clock(utc(10, 30, 21, 0));
    add("0730");
    CHECK(fake_wake == utc(10, 31, 7, 30));
    delete_all();
    add("0130"); // Comes twice and rings once.
    press(&s, "rdo>>>bb", now);
    CHECK(fake_wake == utc(10, 31, 0, 30));
    set_clock(utc(10, 31, 0, 30));
    pass(0);
    press(&s, "<", now);
    CHECK(fake_wake == utc(11, 1, 1, 30));
    delete_all();

    // The same time of day after a flight.
    set_clock(utc(1, 1, 23, 0));
    add("0630");
    int city = 0;
    while (strcmp(home_zone_city(city), "New York")) CHECK(++city < 512);
    setting_set(SET_time_zone, city);
    pass(0);
    CHECK(fake_wake == utc(1, 2, 11, 30));
    setting_set(SET_time_zone, 0);
    pass(0);
    CHECK(fake_wake == utc(1, 2, 6, 30));
    delete_all();
}

// What the owner types at 23:00, and when it rings.
static void rings_at(const char *digits, int64_t wall)
{
    set_clock(utc(1, 1, 23, 0));
    add(digits);
    CHECK(fake_wake == wall);
    delete_all();
}

static void typing(void)
{
    rings_at("0730", utc(1, 2, 7, 30));
    rings_at("730", utc(1, 2, 7, 30));  // Nothing can follow a 7
    rings_at("257", utc(1, 2, 2, 57));  // There is no 25
    rings_at("2330", utc(1, 1, 23, 30));
    rings_at("", utc(1, 2, 7, 0));
    rings_at("uruu", utc(1, 2, 8, 2));
    setting_set(SET_clock_12h, 1);
    rings_at("0730", utc(1, 2, 7, 30));
    rings_at("730", utc(1, 2, 7, 30));
    rings_at("730u", utc(1, 2, 19, 30)); // It goes on to am or pm
    rings_at("130", utc(1, 2, 1, 30));   // There is no 13
    rings_at("1230", utc(1, 2, 0, 30));  // Half an hour after midnight
    rings_at("1230d", utc(1, 2, 12, 30));
    rings_at("0015", utc(1, 2, 0, 15));
    rings_at("12lduuu", utc(1, 2, 2, 0)); // Up from 11 goes past noon or midnight
    setting_set(SET_clock_12h, 0);

    // Twelve at most, kept in the order of the day.
    for (int i = 0; i < 12; ++i) {
        char digits[5];
        snprintf(digits, sizeof digits, "%02d00", 22 - i);
        add(digits);
    }
    CHECK(fake_wake == utc(1, 2, 11, 0));
    open_alarms();
    press(&s, ">", now);
    frame(&s, "alarms-full", now);
    press(&s, "o", now);
    CHECK(fake_wake == utc(1, 2, 12, 0));
    delete_all();
}

static void answers(void)
{
    // It rings behind the lid and the lock. A volume key snoozes it for nine minutes.
    set_clock(utc(1, 1, 22, 59));
    add("2300");
    press(&s, "rddo" "9", now);
    press(&s, "obe", now + 2000);
    lock_set("2468");
    os_key(&s, HS_CLOSED, now);
    CHECK(!os_key(&s, HS_VOLUME_UP, now));
    fake_alert = ALERT_NONE;
    pass(MINUTE);
    CHECK(s.popup && fake_alert == ALERT_ALARM && os_urgent(&s));
    frame(&s, "cover-alarm", now);
    int64_t at = wall_clock(now) + 9*MINUTE;
    CHECK(os_key(&s, HS_VOLUME_DOWN, now) && !s.popup && !fake_alert && fake_wake == at && ui_status.alarm);
    CHECK(os_key(&s, HS_OPENED, now) && s.locked);
    pass(9*MINUTE);
    CHECK(s.popup && fake_alert == ALERT_ALARM);
    frame(&s, "alarm", now);
    // End may be a hand in the dark. Only the left softkey stops it.
    CHECK(!os_key(&s, HS_DIGIT_5, now) && !os_key(&s, HS_BACK, now) && s.popup);
    CHECK(os_key(&s, HS_END, now) && !s.popup && fake_wake);
    pass(9*MINUTE);
    press(&s, "<", now);
    CHECK(!s.popup && !fake_alert && !fake_wake && !ui_status.alarm && s.locked);
    lock_clear();
    s.locked = false;
    delete_all();

    // Nobody is there: it rings four times and leaves a notice.
    set_clock(utc(1, 1, 22, 59));
    add("2300");
    int plays = fake_plays, notices = notice_count();
    pass(66*MINUTE);
    CHECK(fake_plays == plays + 4 && s.popup && notice_count() == notices);
    pass(3*MINUTE);
    CHECK(!s.popup && !fake_alert && !ui_status.alarm && notice_count() == notices + 1);
    notice_clear("alarm2300");
    delete_all();

    // It waits for the end of a call, however long that takes.
    set_clock(utc(1, 1, 22, 59));
    add("2300");
    pass(0);
    ring(&s, "07700 900142", now);
    now = wait_ms(&s, now, 600); // Until then a key was meant for the page before
    press(&s, "o", now);
    now = wait_ms(&s, now, 20*MINUTE);
    CHECK(s.call == CONNECTED && !s.popup && !fake_alert);
    os_key(&s, HS_END, now);
    end_calls(&s, now);
    CHECK(s.popup && fake_alert == ALERT_ALARM);
    // A later call takes the sound and gives it back.
    pass(10000);
    ring(&s, "07700 900142", now);
    CHECK(fake_alert == ALERT_RING);
    now = wait_ms(&s, now, 600);
    os_key(&s, HS_LEFT_SOFT, now);
    end_calls(&s, now);
    CHECK(s.popup && fake_alert == ALERT_ALARM);
    now += 10000;
    press(&s, "<", now);
    delete_all();

    // Two at the same minute ring one after the other.
    set_clock(utc(1, 1, 22, 59));
    add("2300");
    add("2300");
    pass(MINUTE);
    press(&s, "<", now);
    CHECK(!s.popup && ui_status.alarm);
    pass(0);
    CHECK(s.popup);
    press(&s, "<", now);
    CHECK(!ui_status.alarm);
    delete_all();
}

static void interruptions(void)
{
    // Off for five minutes: it rings at once. For an hour: a notice.
    int notices = notice_count();
    set_clock(utc(1, 1, 22, 59));
    add("2300");
    restart();
    set_clock(utc(1, 1, 23, 5));
    pass(0);
    CHECK(s.popup && fake_alert == ALERT_ALARM);
    press(&s, "o", now); // Off again during the snooze
    restart();
    set_clock(utc(1, 2, 0, 15));
    pass(0);
    CHECK(!s.popup && !ui_status.alarm && notice_count() == notices + 1);
    notice_clear("alarm2300");

    // Off for a month with one for every day: one notice, and on for tonight.
    open_alarms();
    press(&s, "rdo>>>", now);
    restart();
    set_clock(utc(2, 3, 12, 0));
    pass(0);
    CHECK(!s.popup && notice_count() == notices + 1 && fake_wake == utc(2, 3, 23, 0));
    press(&s, ">o", now); // Notices opens where it came from.
    CHECK(s.app[0] == &clock_app);
    notice_clear("alarm2300");

    // A correction by a few seconds doesn't ring it twice. A day back does.
    set_clock(utc(2, 3, 23, 0));
    pass(0);
    press(&s, "<", now);
    set_clock(utc(2, 3, 23, 0) - 5000);
    pass(MINUTE);
    CHECK(!s.popup && fake_wake == utc(2, 4, 23, 0));
    set_clock(utc(2, 2, 12, 0));
    pass(0);
    CHECK(fake_wake == utc(2, 2, 23, 0));
    delete_all();

    // Without a clock nothing rings. Once there is one, nothing was missed.
    set_clock(1);
    open_alarms();
    frame(&s, "alarms-none", now);
    add("2300");
    open_alarms();
    frame(&s, "alarms-no-clock", now);
    pass(MINUTE);
    CHECK(!fake_wake && ui_status.alarm);
    set_clock(utc(1, 2, 0, 0));
    pass(0);
    CHECK(fake_wake == utc(1, 2, 23, 0) && notice_count() == notices);

    // A damaged file is as good as none.
    CHECK(store_save("alarms", "nonsense", 8));
    restart();
    pass(0);
    CHECK(!fake_wake && !ui_status.alarm);
}

void alarms_test(void)
{
    int64_t offset = fake_wall_offset;
    now = 1000;
    fake_phone_start(now);
    restart();
    days();
    typing();
    answers();
    interruptions();
    fake_wall_offset = offset;
    puts("OPENFLIP_ALARMS_OK");
}
