#include "test.h"
#include "device/fake.h"
#include "events.h"
#include "home.h"
#include "notices.h"
#include "pack.h"
#include "platform.h"
#include "settings.h"
#include "tools/calendar.h"
#include "ui.h"
#include "when.h"
#include <string.h>

#define HOURS 3600000LL

static int date(int year, int month, int day)
{
    return when_number(&(struct tm){ .tm_year = year - 1900, .tm_mon = month - 1, .tm_mday = day });
}

static void dates(void)
{
    CHECK(date(2000, 1, 1) == FIRST_DAY && date(2099, 12, 31) == LAST_DAY);
    CHECK(date(2026, 12, 31) + 1 == date(2027, 1, 1) && date(2026, 14, 1) == date(2027, 2, 1) && date(2027, 0, 1) == date(2026, 12, 1));
    CHECK(date(2028, 3, 1) - date(2028, 2, 28) == 2 && date(2027, 3, 1) - date(2027, 2, 28) == 1);
    for (int day = FIRST_DAY, weekday = 6; day <= LAST_DAY; ++day, ++weekday) {
        struct tm t = when_date(day);
        CHECK(when_number(&t) == day && t.tm_wday == weekday % 7);
    }
    // A day in London has 23 hours in March and 25 in October.
    int march = date(2027, 3, 28), october = date(2027, 10, 31);
    CHECK(when_moment(march + 1, 0) - when_moment(march, 0) == 23*HOURS);
    CHECK(when_moment(october + 1, 0) - when_moment(october, 0) == 25*HOURS);
    for (int hour = 0; hour < 24; ++hour)
        CHECK(when_today(when_moment(march, hour*60 + 30)) == march && when_today(when_moment(october, hour*60)) == october);
}

static void grid(void)
{
    static const struct { int year, month, first, rows, last; } at[] = {
        { 2027, 2, 0, 4, 6 }, { 2027, 8, 6, 6, 1 }, { 2027, 1, 4, 5, 6 }, { 2028, 2, 1, 5, 1 }, { 2026, 12, 1, 5, 3 },
    };
    for (size_t i = 0; i < sizeof at / sizeof *at; ++i) {
        struct place a = calendar_place(date(at[i].year, at[i].month, 1)), b = calendar_place(date(at[i].year, at[i].month + 1, 1) - 1);
        CHECK(a.row == 0 && a.column == at[i].first && a.rows == at[i].rows);
        CHECK(b.row == at[i].rows - 1 && b.column == at[i].last && b.rows == at[i].rows);
    }
}

static void repeats(void)
{
    struct event e = { .day = date(2027, 1, 31), .repeat = NEVER };
    int day = e.day;
    CHECK(event_next(&e, day - 9) == day && event_next(&e, day) == day && event_next(&e, day + 1) < 0);
    e.repeat = DAILY;
    CHECK(event_next(&e, day + 1) == day + 1);
    e.repeat = WEEKLY;
    CHECK(event_next(&e, day + 1) == day + 7 && event_next(&e, day + 7) == day + 7 && event_next(&e, day + 8) == day + 14);
    e.repeat = TWO_WEEKS;
    CHECK(event_next(&e, day + 1) == day + 14 && event_next(&e, date(2027, 3, 28)) == date(2027, 3, 28));
    // February, April, June and so on are left out.
    e.repeat = MONTHLY;
    CHECK(event_next(&e, day + 1) == date(2027, 3, 31) && event_next(&e, date(2027, 4, 1)) == date(2027, 5, 31));
    CHECK(event_next(&e, date(2027, 12, 31) + 1) == date(2028, 1, 31));
    e.day = date(2027, 12, 30);
    CHECK(event_next(&e, date(2028, 1, 31)) == date(2028, 3, 30));
    e.repeat = YEARLY;
    CHECK(event_next(&e, e.day + 1) == date(2028, 12, 30));
    e.day = date(2028, 2, 29);
    CHECK(event_next(&e, e.day + 1) == date(2032, 2, 29) && event_next(&e, LAST_DAY - 100) < 0);
}

static struct event *add(const char *title, int day, int minute, int repeat, int remind, int64_t now)
{
    static struct event e;
    e = (struct event){ .day = day, .minute = (int16_t)minute, .repeat = (uint8_t)repeat, .remind = (uint8_t)remind };
    snprintf(e.title, sizeof e.title, "%s", title);
    CHECK(event_save(&e, now) && e.id);
    return &e;
}

static void clear_events(void)
{
    while (event_count()) CHECK(event_delete(event_at(0)->id, 0));
}

static void reminders(void)
{
    struct phone s = { .page = HOME };
    int monday = date(2027, 3, 22), posted = notice_count();
    notices_hide(); // Left from an earlier test
    fake_wall_offset = when_moment(monday, 8*60);
    int64_t now = wait_ms(&s, 0, 100), start = now;
    alert_stop();

    // One that is already over stays silent. The others wake the phone in turn.
    add("Late", monday, 7*60 + 30, NEVER, AT_THE_TIME, now);
    uint32_t dentist = add("Dentist", monday, 9*60 + 30, NEVER, ONE_HOUR, now)->id;
    add("Bins", monday - 7, 20*60, WEEKLY, AT_THE_TIME, now);
    add("Mum's birthday", monday + 1, ALL_DAY, YEARLY, ONE_DAY, now);
    CHECK(fake_wake == when_moment(monday, 8*60 + 30) && os_due(now) == fake_wake - fake_wall_offset);
    now = wait_ms(&s, now, 29*60000);
    CHECK(notice_count() == posted && !fake_alert);
    now = wait_ms(&s, now, 2*60000);
    CHECK(notice_count() == posted + 1 && fake_alert == ALERT_MESSAGE && notices_news());
    alert_stop();
    CHECK(fake_wake == when_moment(monday, MORNING));
    now = wait_ms(&s, now, 30*60000);
    CHECK(notice_count() == posted + 2 && fake_wake == when_moment(monday, 20*60));
    alert_stop();

    // OK on the notice opens the day with the event selected.
    press(&s, "n", now);
    frame(&s, "notices-reminders", now);
    press(&s, "do", now);
    CHECK(s.app[0] == &calendar_app && notice_count() == posted + 1);
    frame(&s, "calendar-reminded", now);
    press(&s, "o", now);
    frame(&s, "calendar-event", now);
    press(&s, ">", now);
    frame(&s, "calendar-delete", now);
    CHECK(event_find(dentist));
    press(&s, "oe", now);
    CHECK(!event_find(dentist) && event_count() == 3);

    // Off for two weeks: one reminder for the last evening, and nothing twice.
    fake_wall_offset = when_moment(monday + 15, 6*60) - now;
    events_load();
    now = wait_ms(&s, now, 100);
    CHECK(notice_count() == posted + 2 && fake_wake == when_moment(monday + 21, 20*60));
    alert_stop();
    events_load();
    now = wait_ms(&s, now, 100);
    CHECK(!fake_alert && notice_count() == posted + 2);
    // Off for longer than a day after it: too late to say.
    fake_wall_offset = when_moment(monday + 23, 6*60) - now;
    events_load();
    now = wait_ms(&s, now, 100);
    CHECK(!fake_alert && fake_wake == when_moment(monday + 28, 20*60));
    // The same wall time in another city, and a clock that was wrong.
    int zone = setting(SET_time_zone);
    int64_t london = fake_wake;
    while (!strcmp(home_zone_city(setting(SET_time_zone)), home_zone_city(zone))) setting_set(SET_time_zone, setting(SET_time_zone) + 1);
    now = wait_ms(&s, now, 100);
    CHECK(fake_wake == when_moment(monday + 28, 20*60));
    setting_set(SET_time_zone, zone);
    now = wait_ms(&s, now, 100);
    CHECK(fake_wake == london);
    fake_wall_offset = when_moment(monday, 12*60) - now;
    now = wait_ms(&s, now, 100);
    CHECK(fake_wake == when_moment(monday, 20*60));
    clear_events();
    CHECK(!fake_wake && os_due(now + 10000) == APP_IDLE && now > start);

    // A day before is at the same time of day, an hour before is an hour.
    int sunday = date(2027, 3, 28);
    add("Train", sunday, 9*60, NEVER, ONE_DAY, now);
    CHECK(fake_wake == when_moment(sunday - 1, 9*60) && when_moment(sunday, 9*60) - fake_wake == 23*HOURS);
    clear_events();
    add("Flight", sunday, 2*60 + 15, NEVER, ONE_HOUR, now);
    CHECK(when_today(fake_wake) == sunday && when_moment(sunday, 2*60 + 15) - fake_wake == HOURS);
    clear_events();
    alert_stop();
    notices_hide();
}

static uint8_t file[PACK_FILE];

static void saved_file(void)
{
    char title[61];
    memset(title, 'm', 60);
    title[60] = 0;
    while (event_count() < EVENTS) add(title, date(2027, 1, 1) + event_count(), 600, NEVER, NO_REMINDER, 0);
    int size = store_load("calendar", file, sizeof file);
    CHECK(size > 0 && size < 64*1024);
    events_load();
    CHECK(event_count() == EVENTS && !strcmp(event_at(EVENTS-1)->title, title) && event_at(EVENTS-1)->id == event_at(0)->id + EVENTS - 1);
    // A damaged byte costs one event, wherever it is.
    for (int at = 20; at < size; at += size/7) {
        file[at] ^= 0x20;
        store_save("calendar", file, size);
        events_load();
        CHECK(event_count() == EVENTS - 1);
        file[at] ^= 0x20;
    }
    // A hole, a cut file, noise, and nothing at all.
    memset(file + 1000, 0, 500);
    store_save("calendar", file, size - 5);
    events_load();
    CHECK(event_count() > EVENTS - 10 && event_count() < EVENTS - 6);
    for (int i = 0; i < size; ++i) file[i] = (uint8_t)(i * 31 + i/251 * 165);
    store_save("calendar", file, size);
    events_load();
    CHECK(event_count() == 0);
    // Good checksums around nonsense, a kind from later and a longer body.
    struct event e = { .id = 7, .day = date(2027, 5, 1), .minute = ALL_DAY, .title = "Kept" }, odd = e;
    uint8_t longer[sizeof e + 8] = {0};
    memcpy(longer, &e, 12 + 5);
    odd.minute = 1440;
    size = pack_put(file, 0, 'E', &odd, 12 + 5);
    odd = e, odd.repeat = REPEATS;
    size = pack_put(file, size, 'E', &odd, 12 + 5);
    size = pack_put(file, size, 'E', &e, 12 + 4); // No end to the title
    size = pack_put(file, size, 'Z', &e, 12 + 5);
    size = pack_put(file, size, 'E', longer, sizeof longer);
    store_save("calendar", file, size);
    events_load();
    CHECK(event_count() == 1 && !strcmp(event_at(0)->title, "Kept"));
    clear_events();
    store_save("calendar", "", 0);
    events_load();
    CHECK(event_count() == 0);
}

static void screens(void)
{
    struct phone s = { .page = HOME };
    fake_wall_offset = when_moment(date(2027, 1, 31), 10*60);
    int64_t now = 1000;
    os_open(&s, tool_find("calendar"), now);
    frame(&s, "calendar", now);
    CHECK(os_next(&s, now) == APP_IDLE);
    // February has no 31st. Down goes from week to week into March.
    press(&s, "#o>", now);
    CHECK(os_typing(&s));
    press(&s, "4", now += 2000);
    press(&s, "999", now += 2000);
    press(&s, "6o", now += 2000);
    frame(&s, "calendar-new", now);
    // "18" and OK is a whole hour. 31/02 is refused, and 9 means 09.
    press(&s, "18ou3102", now += 2000);
    frame(&s, "calendar-no-date", now + 1000);
    press(&s, "b", now += 5000);
    CHECK(event_count() == 1);
    const struct event *e = event_at(0);
    CHECK(!strcmp(e->title, "Gym") && e->day == date(2027, 2, 28) && e->minute == 18*60 && !e->repeat && !e->remind);
    frame(&s, "calendar-day", now);
    press(&s, "od903dddouodoou", now += 5000);
    CHECK(s.app[0] == &calendar_app);
    press(&s, "b", now += 20000);
    e = event_at(0);
    CHECK(e->day == date(2027, 3, 9));
    frame(&s, "calendar-moved", now);
    // A date that is over this year is next year's. End keeps what was changed.
    press(&s, "od0101", now += 5000);
    press(&s, "e", now += 5000);
    CHECK(event_at(0)->day == date(2028, 1, 1) && s.page == HOME);
    clear_events();

    // A new one from the month is on the chosen day.
    os_open(&s, tool_find("calendar"), now += 1000);
    press(&s, "d>", now);
    CHECK(os_typing(&s));
    press(&s, "4", now += 2000);
    press(&s, "o", now += 2000);
    press(&s, "b", now += 2000);
    CHECK(event_count() == 1 && event_at(0)->day == when_today(wall_clock(now)) + 7);
    press(&s, "e", now);
    clear_events();

    // Weeks and months run into each other, and stop at the ends.
    os_open(&s, tool_find("calendar"), now += 1000);
    press(&s, "#######", now); // 31 August, which has six weeks
    frame(&s, "calendar-six-weeks", now);
    press(&s, "<", now += 5000);
    frame(&s, "calendar-today", now);
    // Twice doesn't leave. Later it is Back.
    CHECK(!os_key(&s, HS_LEFT_SOFT, now) && s.page == APP && os_key(&s, HS_LEFT_SOFT, now += 1000) && s.page != APP);
    os_open(&s, tool_find("calendar"), now += 1000);
    press(&s, "r", now += 5000);
    frame(&s, "calendar-february", now);
    for (int i = 0; i < 1300; ++i) os_key(&s, i < 900 ? HS_HASH : HS_DOWN, now);
    frame(&s, "calendar-end", now);
    for (int i = 0; i < 1300; ++i) os_key(&s, HS_STAR, now);
    os_key(&s, HS_LEFT, now);
    frame(&s, "calendar-begin", now);
    press(&s, "e", now);
}

void calendar_test(void)
{
    int64_t offset = fake_wall_offset;
    clear_events();
    dates();
    grid();
    repeats();
    reminders();
    saved_file();
    screens();
    fake_wall_offset = offset;
    puts("OPENFLIP_CALENDAR_OK");
}
