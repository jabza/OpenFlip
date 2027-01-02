#include "test.h"
#include "device/fake.h"
#include "notices.h"
#include "phone/fake.h"
#include "platform.h"
#include "tools/timer.h"

enum { SECOND = 1000, MINUTE = 60*SECOND };
static struct phone s;
static int64_t now;

static void pass(int ms)
{
    now += ms;
    os_tick(&s, now);
}

// All at the same moment, so that the lengths are exact.
static void type(const char *keys)
{
    for (; *keys; ++keys) press(&s, (char[2]){ *keys }, now);
}

static void open_clock(void)
{
    os_leave_apps(&s);
    CHECK(os_open(&s, tool_find("clock"), now));
}

static void open_timer(void)
{
    open_clock();
    type("do");
    CHECK(s.app[0] == &timer_app);
}

static void restart(int off)
{
    s = (struct phone){ .page = HOME };
    os_init();
    fake_wall_offset += off; // The other clock starts again with the phone.
    pass(0);
}

static int64_t left(void) { return fake_wake ? fake_wake - wall_clock(now) : 0; }

void timer_test(void)
{
    int64_t offset = fake_wall_offset;
    now = 1000;
    fake_wall_offset = 1798844400000;
    fake_phone_start(now);
    restart(0);

    // Typed from the right, as on a microwave.
    open_timer();
    unsigned first = frame(&s, "timer", now);
    type("13025");
    frame(&s, "timer-typed", now);
    CHECK(!os_key(&s, HS_DIGIT_5, now)); // That's all the places there are.
    type("bbo");
    CHECK(left() == 90 * SECOND);
    type("o>90o");
    CHECK(left() == 90 * SECOND);

    // It goes on behind the lid and another tool. Only its page and its row need each second.
    unsigned row;
    type("b");
    CHECK(s.app[0] == &clock_app && os_next(&s, now) == now + SECOND);
    row = frame(&s, "clock-timer", now);
    CHECK(frame(&s, "clock-timer", now + SECOND) != row);
    type("b");
    CHECK(s.page != APP && os_next(&s, now) > now + SECOND && timer_next(now) == now + 90 * SECOND);
    open_timer();
    now += 400;
    CHECK(os_next(&s, now) == now + 600);
    frame(&s, "timer-running", now);
    type(">");
    CHECK(left() == 150 * SECOND - 400);
    // The left softkey takes a minute off, but never the last one.
    type("<");
    CHECK(left() == 90 * SECOND - 400);
    type("<");
    CHECK(left() == 30 * SECOND - 400);
    // Then it is Back, but not for a quick second press.
    frame(&s, "timer-last-minute", now);
    CHECK(!os_key(&s, HS_LEFT_SOFT, now) && os_key(&s, HS_LEFT_SOFT, now + SECOND) && s.app[0] == &clock_app);
    open_timer();
    type(">>o");
    pass(10 * MINUTE);
    CHECK(!fake_wake && os_next(&s, now) == APP_IDLE);
    frame(&s, "timer-paused", now);
    type("b");
    CHECK(frame(&s, "clock-paused", now) != row && os_next(&s, now) > now + SECOND);
    type("oo");
    CHECK(left() == 150 * SECOND - 400);
    os_key(&s, HS_CLOSED, now);
    fake_alert = ALERT_NONE;
    pass((int)left() - 1);
    CHECK(!s.popup);
    pass(1);
    CHECK(s.popup && fake_alert == ALERT_TIMER);
    frame(&s, "cover-timer", now);
    CHECK(os_key(&s, HS_VOLUME_UP, now) && !s.popup && !fake_alert && !fake_wake);
    os_key(&s, HS_OPENED, now);

    // The last used one comes first, and Up finds the others.
    CHECK(frame(&s, "timer-again", now) != first);
    type("o");
    CHECK(left() == 90 * SECOND);
    type("o>uo");
    CHECK(left() == 5 * MINUTE);

    // Over a restart, also one that takes longer than what is left.
    restart(MINUTE);
    CHECK(left() == 4 * MINUTE);
    restart(6 * MINUTE);
    CHECK(s.popup && fake_alert == ALERT_TIMER);
    type("9");
    CHECK(!s.popup);
    open_timer();
    type("1o");
    int notices = notice_count();
    restart(10 * MINUTE);
    CHECK(!s.popup && !fake_wake && notice_count() == notices + 1);
    type("no"); // Notices opens where it came from.
    CHECK(s.app[0] == &timer_app && s.app[1] == &clock_app);
    notice_clear("timer");

    // In standby only the wall clock goes on. Set back, it changes nothing.
    open_timer();
    type("200o");
    fake_wall_offset += 90 * SECOND;
    pass(0);
    CHECK(timer_next(now) == now + 30 * SECOND);
    fake_wall_offset -= 60 * MINUTE;
    pass(10 * SECOND);
    CHECK(timer_next(now) == now + 20 * SECOND && left() == 20 * SECOND);

    // Nobody hears it for five minutes: a notice.
    pass(20 * SECOND);
    CHECK(s.popup && timer_next(now) == now + 5 * MINUTE);
    pass(5 * MINUTE);
    CHECK(!s.popup && !fake_alert && notice_count() == notices + 1);
    notice_clear("timer");

    // An alarm comes before it. Then the timer has its turn.
    fake_wall_offset = 1798844400000 - now - MINUTE; // 22:59
    open_clock();
    type("o>2300o");
    open_timer();
    type("100o");
    pass(MINUTE);
    pass(0);
    CHECK(s.popup && fake_alert == ALERT_ALARM);
    type("<");
    CHECK(!s.popup && !fake_alert && timer_next(now) == now);
    pass(0);
    CHECK(s.popup && fake_alert == ALERT_TIMER);
    type("o");
    pass(0);
    CHECK(!s.popup && !fake_alert && !fake_wake);

    // Without a clock it still counts.
    fake_wall_offset = 1 - now;
    open_timer();
    type("100o");
    CHECK(!fake_wake && timer_next(now) == now + MINUTE);
    pass(10 * SECOND);
    fake_wall_offset = 1798844400000 - now;
    pass(0);
    CHECK(left() == 50 * SECOND);
    type("o>");
    CHECK(!fake_wake);

    CHECK(store_save("timer", "nonsense", 8));
    restart(0);
    open_timer();
    CHECK(frame(&s, "timer", now) == first);
    os_leave_apps(&s);
    fake_wall_offset = offset;
}
