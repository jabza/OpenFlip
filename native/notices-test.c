#include "test.h"
#include "device/fake.h"
#include "notices.h"
#include "phone/fake.h"
#include "platform.h"
#include <string.h>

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
    s.closed = true;
    frame(&s, "cover-message", now);
    s.closed = false;
    CHECK(os_due(now) > now && os_due(now) <= now + 5000);
    now = wait_ms(&s, now, 5000);
    frame(&s, "notices-after", now);

    struct notice alarm = { .key = "alarm1", .title = "Alarm missed", .text = "07:30 Take the bins out", .when = wall_clock(now) - 60000 };
    notice_post(&alarm);
    notice_post(&alarm);
    CHECK(notice_count() == 1);
    press(&s, ">", now); // Home's right softkey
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
}
