// The journey that is followed: from a ticket by itself, through platform, delay, change and arrival, and the key.
#include "test.h"
#include "find/fake.h"
#include "find/find.h"
#include "hardware.h"
#include "media/fake.h"
#include "notices.h"
#include "platform.h"
#include "text.h"
#include "tools/track.h"
#include "tools/trains.h"
#include "when.h"
#include <string.h>

extern int64_t fake_wake;
static int64_t now;
static int day;

static void clock_to(int minute) { clock_show(now, when_moment(day, minute)); }
static void go(struct phone *s, int ms) { now = wait_ms(s, now, ms); }
// What a screen asked for while it was drawn comes a moment later.
static void see(struct phone *s, int times)
{
    for (; times--; go(s, 100)) os_draw(s, now), os_next(s, now);
}

// What the notice says: "title|text|tag"
static const char *live(void)
{
    static char all[200];
    const struct live_notice *n = live_now("trains");
    if (!n) return "";
    snprintf(all, sizeof all, "%s|%s|%s", n->title, n->text, n->tag);
    return all;
}

static bool says(const char *text)
{
    if (!strcmp(live(), text)) return true;
    fprintf(stderr, "says %s, and not %s\n", live(), text);
    return false;
}

static bool asked(const char *text)
{
    if (!strcmp(fake_trains_asked, text)) return true;
    fprintf(stderr, "asked %s, and not %s\n", fake_trains_asked, text);
    return false;
}

// Asks at once, as after the phone slept.
static void feed(struct phone *s, const char *answer)
{
    static int turn;
    fake_trains(answer);
    clock_to(14*60 + 5 + (turn ^= 1));
    go(s, 1000);
}

static void stations(void)
{
    char code[STATION_CODE];
    CHECK(station_code("York", code) && !strcmp(code, "YRK") && station_code("London King's Cross", code) && !strcmp(code, "KGX"));
    CHECK(station_code("university birmingham", code) && !strcmp(code, "UNI"));
    CHECK(!station_code("London", code) && !station_code("", code) && !station_code("London (any station)", code) && !station_code("Yor", code));
}

void track_test(void)
{
    struct phone s = { .page = HOME };
    now = 0;
    day = when_number(&(struct tm){ .tm_year = 127, .tm_mon = 0, .tm_mday = 8 });
    stations();
    track_forget();
    ui_status.wifi = 3;
    clock_to(12*60);

    // The day before, without a key: the page shows what the ticket says, and nobody is asked.
    *fake_trains_asked = 0;
    CHECK(os_open(&s, tool_find("trains"), now));
    press(&s, "do", now);
    see(&s, 20);
    press(&s, "o", now);
    see(&s, 3);
    press(&s, ">", now);
    frame(&s, "journey-no-key", now);
    CHECK(s.app[0] == &journey_app && !track_trip() && !live_now("trains"));
    press(&s, "o", now);
    frame(&s, "journey-key", now);
    // A file without one says so. The made-up packing list has none.
    press(&s, "o", now);
    see(&s, 3);
    frame(&s, "journey-key-file", now);
    press(&s, "ddd", now);
    press(&s, "o", now);
    see(&s, 5);
    frame(&s, "journey-key-none", now);
    press(&s, "do", now);
    press(&s, "2345o", now);
    frame(&s, "journey-key-short", now);
    press(&s, "6789234567892o", now);
    frame(&s, "journey-later", now);
    go(&s, 2000);
    CHECK(!*fake_trains_asked && !track_trip());
    press(&s, "e", now);

    // An hour before it leaves, it begins by itself. Before that the phone may sleep until then.
    ++day;
    clock_to(9*60 + 14);
    go(&s, 1000);
    CHECK(!track_trip() && fake_wake == when_moment(day, 9*60 + 15));
    fake_alert = ALERT_NONE;
    clock_to(9*60 + 15);
    go(&s, 1000);
    CHECK(track_trip() && asked("d MAN YRK 10:15 59 120 adgjmptwadgjmptwa") && !track_busy());
    CHECK(says("Train delayed|To York \u00b7 6 min late|10:21") && fake_alert == ALERT_MESSAGE);
    frame(&s, "home-train", now);
    fake_alert = ALERT_NONE;
    // It asks every two and a half minutes, and more often when it matters. The same again is no news.
    *fake_trains_asked = 0;
    go(&s, 140000);
    CHECK(!*fake_trains_asked);
    go(&s, 12000);
    CHECK(*fake_trains_asked && fake_alert == ALERT_NONE && !live_old("trains"));

    // The platform is news.
    clock_to(10*60 + 2);
    go(&s, 1000);
    CHECK(says("Platform 14|To York \u00b7 6 min late|10:21") && fake_alert == ALERT_MESSAGE);
    s.closed = true;
    frame(&s, "cover-train", now);
    s.closed = false;
    press(&s, "no", now);
    CHECK(s.app[0] == &journey_app);
    frame(&s, "journey", now);
    press(&s, "b", now);
    frame(&s, "trains-journey", now);
    press(&s, "e", now);

    // On the way the station where it arrives is asked. Near there the phone says so.
    fake_alert = ALERT_NONE;
    clock_to(10*60 + 50);
    go(&s, 1000);
    CHECK(asked("a MAN YRK 10:15 46 120 adgjmptwadgjmptwa") && says("Arrival|York \u00b7 6 min late|11:43") && fake_alert == ALERT_NONE);
    press(&s, "no", now);
    frame(&s, "journey-on-the-way", now);
    press(&s, "e", now);
    clock_to(11*60 + 39);
    go(&s, 1000);
    CHECK(fake_alert == ALERT_MESSAGE);
    clock_to(11*60 + 46);
    go(&s, 1000);
    CHECK(!track_trip() && !live_now("trains"));
    go(&s, 1000);
    CHECK(!track_trip());

    // Chosen from the next trains, as for a ticket that's good for any. Two with a change in Leeds.
    clock_to(14*60);
    fake_trains(NULL);
    struct trip two = { .day = day, .legs = 2, .leg = { { "MAN", "LDS", 14*60 + 30, 15*60 + 25 }, { "LDS", "YRK", 15*60 + 35, 16*60 } } };
    s = (struct phone){ .page = HOME };
    CHECK(os_open(&s, tool_find("trains"), now));
    track_open(&two);
    fake_trains("T\t14:30\t14:30\t15:25\t15:25\t2\t\tNorthern\tHull\t\nS\tMAN\tManchester Piccadilly\t14:30\t14:30\t\nS\tLDS\tLeeds\t15:25\t15:25\t\n");
    fake_alert = ALERT_NONE;
    go(&s, 1000);
    CHECK(s.app[0] == &journey_app && says("Platform 2|To Leeds|14:30") && fake_alert == ALERT_NONE);
    frame(&s, "journey-change", now);
    fake_trains(NULL);
    press(&s, "o", now);
    go(&s, 1000);
    CHECK(asked("d MAN LDS - 0 120 adgjmptwadgjmptwa"));
    frame(&s, "journey-trains", now);
    press(&s, "do", now);
    go(&s, 1000);
    CHECK(track_trip()->legs == 2 && track_trip()->leg[0].leave == 14*60 + 38 && track_trip()->leg[1].leave == 15*60 + 35);
    press(&s, "e", now);

    // Cancelled. Then it runs after all and is delayed, nobody knows for how long.
    fake_alert = ALERT_NONE;
    feed(&s, "T\t14:38\tx\t15:19\tx\t\tx\tNorthern\tLeeds\tThis train has been cancelled because of a fault\n");
    CHECK(says("Train cancelled|To Leeds|") && fake_alert == ALERT_MESSAGE);
    press(&s, "no", now);
    frame(&s, "journey-cancelled", now);
    press(&s, "e", now);
    feed(&s, "T\t14:38\t?\t15:19\t?\t\t\tNorthern\tLeeds\t\n");
    CHECK(says("Train delayed|To Leeds|"));

    // One with many stops scrolls along with the train.
    static char many[4000];
    int n = snprintf(many, sizeof many, "T\t14:38\t14:38\t15:19\t15:19\t4\t\tNorthern\tLeeds\t\n");
    for (int i = 0; i < 20; ++i) n += snprintf(many + n, sizeof many - (size_t)n, "S\tXXX\tStation %d\t14:%02d\t14:%02d\t%s\n", i + 1, 38 + i, 38 + i, i < 9 ? "1" : "");
    feed(&s, many);
    fake_trains(many);
    clock_to(14*60 + 50);
    go(&s, 1000);
    press(&s, "no", now);
    frame(&s, "journey-many", now);
    press(&s, "uuu", now);
    frame(&s, "journey-many-up", now);
    press(&s, "e", now);

    // It doesn't matter what the feed sends.
    static const char *const odd[] = { "", "T", "T\n", "S\n", "T\t14:38\n", "T\t14:38\t99:99\t::::\tx\t\n", "S\tx\ty\t14:38\t?\t1\n", "\n\n\n", "T\t14:38\t14:39\t15:19\t\t\t\t\t\t\nS\n" };
    for (int i = 0; i < (int)(sizeof odd / sizeof *odd); ++i) feed(&s, odd[i]);
    frame(&s, "home-train-odd", now);
    // A feed in trouble is asked again.
    fake_trains(NULL);
    fake_find(false);
    clock_to(14*60 + 20);
    go(&s, 1000);
    *fake_trains_asked = 0;
    go(&s, 200000);
    CHECK(*fake_trains_asked && track_trip());
    fake_find(true);
    // A key that is refused isn't asked about again until the page opens. The phone says so once, and the clock has to do.
    fake_alert = ALERT_NONE;
    feed(&s, "R\n");
    CHECK(says("Next train|To Leeds \u00b7 Key refused|14:38") && fake_alert == ALERT_MESSAGE);
    *fake_trains_asked = 0;
    fake_alert = ALERT_NONE;
    go(&s, 200000);
    CHECK(!*fake_trains_asked && track_trip() && !live_old("trains") && fake_alert == ALERT_NONE);
    CHECK(os_open(&s, tool_find("trains"), now));
    press(&s, "o", now);
    go(&s, 1000);
    CHECK(*fake_trains_asked && fake_alert == ALERT_NONE);
    frame(&s, "journey-refused", now);
    press(&s, ">", now);                    // Stop
    CHECK(!track_trip() && !live_now("trains"));
    press(&s, "e", now);
    fake_trains(NULL);
    track_forget();
    clock_show(0, 0);
}
