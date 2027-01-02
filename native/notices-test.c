#include "test.h"
#include "device/fake.h"
#include "notices.h"
#include "phone/fake.h"
#include "platform.h"
#include "settings.h"
#include "web/app.h"
#include "web/ride.h"
#include <string.h>

// What an open web tool says about a ride
static bool says(const char *text, int64_t now, struct phone *s)
{
    char packet[160];
    snprintf(packet, sizeof packet, "l%s", text);
    return web_app_message(packet, strlen(packet), now) | os_tick(s, now);
}

// The title of a ride is never cut, in every language and both sizes.
static const char *whole;
static int cuts;
static void count_cuts(const char *text, bool cut) { cuts += cut && !strcmp(text, whole); }
static void ride_titles(void)
{
    int theme = setting(SET_theme), language = setting(SET_language);
    ui_watch = count_cuts;
    for (int i = 0; i < 8 * lang_count(); ++i) {
        static const char *const said[] = { "search -1\nA", "coming 59\nA", "here -1\nA", "riding 59\nA" };
        struct live_notice n = { .tool = "uber" };
        lang_use(lang_number(i/8));
        ui_theme(UI_MATRIX, i & 1);
        CHECK(ride_read(said[i/2 % 4], &n) == RIDE_ON);
        live_show(&n, false);
        whole = live_now("uber")->title;
        cuts = 0;
        ui_begin(false, NULL);
        notices_live(UI_BOTTOM);
        ui_end();
        if (cuts) printf("%s, %s: %s\n", lang_name(i/8), i & 1 ? "large" : "normal", whole);
        CHECK(!cuts);
    }
    live_end("uber");
    ui_watch = NULL;
    lang_use(language);
    ui_theme((enum ui_theme_id)theme, setting(SET_large_text));
}

static int64_t ride(struct phone *s, int64_t now)
{
    ride_titles();
    s->page = TOOLS;
    s->selection = tool_find("uber");
    now = wait_ms(s, now, 100);
    CHECK(!says("coming 4\nAB12 CDE", now, s) && !live_now("uber"));    // no tool is open to say so
    press(s, "o", now);
    fake_alert = 0;
    notices_news();
    CHECK(!says("what 4", now, s) && !says("", now, s) && !live_now("uber"));
    CHECK(says("search -1\nKing's Cross station", now, s) && !strcmp(live_now("uber")->text, "King's Cross station") && !*live_now("uber")->tag);
    frame(s, "web-uber-riding", now);       // the first choice on the start screen
    CHECK(!notices_news() && !fake_alert);  // it has just been booked
    press(s, "e", now);
    CHECK(s->page == HOME && web_intent(s).open && web_intent(s).stays && !web_intent(s).shown);

    // Another stage lights the phone and sounds. Other minutes only change the figure.
    CHECK(says("coming 4\nAB12 CDE · Grey Toyota Prius", now, s) && notices_news() && fake_alert == ALERT_MESSAGE);
    alert_stop();
    unsigned home = frame(s, "home-ride", now);
    CHECK(says("coming 3\nAB12 CDE · Grey Toyota Prius", now, s) && !notices_news() && !fake_alert && frame(s, "home-ride-3", now) != home);
    CHECK(!says("coming 3\nAB12 CDE · Grey Toyota Prius", now, s));
    s->closed = true;
    unsigned named = frame(s, "cover-ride", now);
    setting_set(SET_cover_names, 0);
    unsigned unnamed = frame(s, "cover-ride-unnamed", now);
    CHECK(says("coming 3\nXY34 ZZZ · Red Skoda", now, s) && unnamed != named && frame(s, "cover-ride-unnamed", now) == unnamed);
    says("coming 3\nAB12 CDE · Grey Toyota Prius", now, s);
    setting_set(SET_cover_names, 1);
    s->closed = false;
    s->locked = true;
    unsigned told = frame(s, "lock-ride", now);
    setting_set(SET_lock_notices, 0);
    CHECK(frame(s, "lock-ride-hidden", now) != told);
    setting_set(SET_lock_notices, 1);
    s->locked = false;
    // A text takes its place for a moment.
    fake_phone_text("07700 900317", "Table is booked.");
    now = wait_ms(s, now, 100);
    frame(s, "home-ride-message", now);
    alert_stop();
    CHECK(os_key(s, HS_VOLUME_UP, now));
    frame(s, "home-ride-volume", now);
    now = wait_ms(s, now, 5000);

    // It stays at the top of Notices. Clear all leaves it, and OK opens its page.
    notice_post(&(struct notice){ .key = "alarm1", .title = "Alarm missed", .text = "07:30 Take the bins out", .when = wall_clock(now) });
    press(s, "n", now);
    frame(s, "notices-ride", now);
    press(s, "uo", now);
    now = wait_ms(s, now, 100);
    CHECK(live_now("uber") && !phone_unread() && !notice_count());
    frame(s, "notices-ride-alone", now);
    press(s, "o", now);
    CHECK(s->app[0] == &web_app && s->app[1] == &notices_app && web_intent(s).shown && live_now("uber"));
    press(s, "b", now);
    CHECK(!web_intent(s).shown);
    press(s, "e", now);

    // Without a word it says since when, and the next one mends that.
    CHECK(os_due(now) <= now + 180000);
    now = wait_ms(s, now, 180000);
    CHECK(live_old("uber"));
    frame(s, "home-ride-old", now);
    CHECK(says("coming 3\nAB12 CDE · Grey Toyota Prius", now, s) && !live_old("uber") && !fake_alert);
    // Another web tool has the browser for itself. The page of the ride comes back when that is left.
    CHECK(os_open(s, tool_find("youtube"), now) && web_intent(s).open && !web_intent(s).stays && live_now("uber"));
    press(s, "e", now);
    CHECK(web_intent(s).stays && !strcmp(web_intent(s).tool->id, "uber"));

    // A long line ends with a whole letter.
    CHECK(says("coming 3\n123456789012345678901234567890123456789012345678901234567890123456789012345678é", now, s) && strlen(live_now("uber")->text) == 78);

    // Another tool has one as well. The one that told something last is on Home, and both are in the list.
    struct live_notice train = { .tool = "calendar", .arg = "1", .title = "Train to Leeds", .text = "Platform 4 · on time", .tag = "14:32" };
    notices_news();
    CHECK(live_show(&train, false) && !live_show(&train, false) && !notices_news());
    frame(s, "home-two", now);
    CHECK(says("here\nAB12 CDE · Grey Toyota Prius", now, s) && notices_news());
    alert_stop();
    s->closed = true;
    frame(s, "cover-ride-here", now);
    s->closed = false;
    press(s, "n", now);
    frame(s, "notices-two", now);
    press(s, "d>", now);
    CHECK(!live_now("calendar") && live_now("uber"));
    press(s, "e", now);
    CHECK(says("coming 3", now, s) && fake_alert);
    alert_stop();

    // Called off: that is kept as a notice. A ride that ended says nothing.
    CHECK(says("cancelled", now, s) && !live_now("uber") && notice_count() == 1 && fake_alert && !web_intent(s).open);
    alert_stop();
    CHECK(!says("cancelled", now, s) && !says("here", now, s) && !live_now("uber"));
    notice_clear("ride");
    CHECK(os_open(s, tool_find("uber"), now) && says("search", now, s) && says("", now, s) && notice_count() == 1);
    notice_clear("ride");
    // So did a driver who was there and left alone. Less than a minute is one.
    CHECK(says("coming 0\nAB12 CDE", now, s) && !strcmp(live_now("uber")->tag, "1 min"));
    CHECK(says("here\nAB12 CDE", now, s) && says("", now, s) && !live_now("uber") && notice_count() == 1);
    notice_clear("ride");
    CHECK(says("here\nAB12 CDE", now, s) && says("riding 12\nKing's Cross station", now, s) && says("", now, s) && !live_now("uber") && !notice_count());
    // Hidden, it is gone with its page.
    CHECK(says("riding 9\nKing's Cross station", now, s));
    press(s, "en", now);
    press(s, ">", now);
    CHECK(!live_now("uber") && !web_intent(s).open && !says("riding 9\nKing's Cross station", now, s) && !live_now("uber"));
    press(s, "e", now);
    // Nobody hears of it any more: after an hour it goes by itself.
    CHECK(os_open(s, tool_find("uber"), now) && says("riding 9\nKing's Cross station", now, s));
    press(s, "e", now);
    os_tick(s, now += 180000);
    CHECK(live_old("uber") && os_due(now) <= now + 3420000);
    os_tick(s, now += 3420000);
    CHECK(!live_now("uber") && !web_intent(s).open);
    alert_stop();
    notices_news();
    return now;
}

void notices_test(void)
{
    struct phone s = { .page = HOME };
    fake_phone_start(0);
    int64_t now = wait_ms(&s, 0, 200);
    CHECK(ui_status.missed == 1 && ui_status.unread == 1);

    // A text lights the phone, sounds once and says who it is for five seconds.
    unsigned before = frame(&s, "notices-before", now);
    fake_phone_text("07700 900317", "Table is booked for 18:30.");
    now = wait_ms(&s, now, 100);
    CHECK(notices_news() && !notices_news() && fake_alert == ALERT_MESSAGE);
    alert_stop();
    CHECK(frame(&s, "notice-banner", now) != before);
    // The closed phone shows the newest one, and how many there are. It keeps the name to itself if the owner wants that.
    s.closed = true;
    unsigned named = frame(&s, "cover-message", now);
    setting_set(SET_cover_names, 0);
    CHECK(frame(&s, "cover-message-hidden", now) != named);
    setting_set(SET_cover_names, 1);
    s.closed = false;
    CHECK(os_due(now) > now && os_due(now) <= now + 5000);
    now = wait_ms(&s, now, 5000);
    frame(&s, "notices-after", now);

    struct notice alarm = { .key = "alarm1", .title = "Alarm missed", .text = "07:30 Take the bins out", .when = wall_clock(now) - 60000 };
    notice_post(&alarm);
    notice_post(&alarm);
    CHECK(notice_count() == 1);
    s.closed = true;
    CHECK(frame(&s, "cover-newest", now) != named);
    s.closed = false;
    frame(&s, "home-alarm", now);
    press(&s, "n", now); // The envelope
    CHECK(s.page == APP && s.app[0] == &notices_app);
    frame(&s, "notices", now);

    // The newest is first. Clearing it reads the text, and the next moves up.
    press(&s, ">", now);
    now = wait_ms(&s, now, 100);
    CHECK(phone_unread() == 1 && ui_status.unread == 1);
    press(&s, ">", now);
    CHECK(!notice_count());
    // Up from the first row reaches Clear all.
    press(&s, "u", now);
    frame(&s, "notices-clear", now);
    press(&s, "o", now);
    now = wait_ms(&s, now, 100);
    CHECK(!phone_unread() && !phone_missed() && !ui_status.missed);
    frame(&s, "notices-empty", now);
    press(&s, "b", now);
    CHECK(s.page == HOME);

    // Low battery tells once, and goes when the charger is in.
    fake_device.battery = 14;
    fake_device.battery_low = 1;
    now = wait_ms(&s, now, 300);
    CHECK(notice_count() == 1);
    fake_device.battery_low = 0;
    now = wait_ms(&s, now, 100);
    CHECK(!notice_count());
    ride(&s, now);
}
