// Mail while nobody looks at it: when to ask for new ones, and what to say
// about those that came.
#include "events.h"
#include "lang.h"
#include "mail/mail.h"
#include "mail-news.h"
#include "notices.h"
#include "os.h"
#include "platform.h"
#include "settings.h"
#include "text.h"
#include "wake.h"
#include "when.h"
#include <inttypes.h>
#include <stdio.h>

static int64_t asked;   // When the last check began
static int fresh;       // Came since Mail was last open

// Reminders of the calendars that are synced. Each comes once. One that passed while
// the phone was off comes at the next start if it's less than a day old.
enum { A_DAY = 24*60*60000 };
static int64_t told, next_due;  // Wall clock. Every reminder up to told has been posted.

static void remind(const struct agenda *e)
{
    struct notice n = { .when = e->start - e->remind * 60000LL };
    char date[32], time[12];
    struct tm t = when_date(e->day);
    when_date_text(date, sizeof date, WHEN_DAY, &t);
    when_time(time, sizeof time, e->start);
    COPY(n.tool, "calendar");
    snprintf(n.key, sizeof n.key, "calendar-m%" PRId64, e->id);
    snprintf(n.text, sizeof n.text, e->all_day ? "%s" : "%s, %s", date, time);
    snprintf(n.arg, sizeof n.arg, "%d m%" PRId64, e->day, e->id);
    COPY(n.title, *e->title ? e->title : T("No title"));
    notice_post(&n);
}

static void reminders_tick(int64_t now)
{
    static unsigned version = -1u;
    static int zone = -1;
    int64_t wall = wall_clock(now);
    if (wall <= 0) return;
    if (!told && store_load("reminded", &told, sizeof told) != (int)sizeof told) told = wall;
    if (told > wall) told = wall; // The clock can have been wrong.
    if (version == mail_version() && zone == setting(SET_time_zone) && (!next_due || wall < next_due)) return;
    version = mail_version();
    zone = setting(SET_time_zone);
    struct agenda due[4];
    int64_t from = told > wall - A_DAY ? told : wall - A_DAY;
    int count = mail_reminders(from, wall, due, 4);
    for (int i = 0; i < count; ++i) remind(&due[i]);
    if (count) {
        alert_play(ALERT_MESSAGE);
        told = wall;
        store_save("reminded", &told, sizeof told);
    }
    next_due = mail_next_reminder(wall);
    wake_want(WAKE_SYNCED, next_due);
}

static bool online(void) { return ui_status.wifi > 0 || ui_status.network; }

static int64_t due(void)
{
    int minutes = setting(SET_mail_every);
    struct mail_account all[MAIL_ACCOUNTS];
    if (!minutes || !mail_accounts(all)) return APP_IDLE;
    return asked + minutes * 60000LL;
}

void mail_asked(int64_t now) { asked = now; }
int mail_fresh(void) { return fresh; }
void mail_seen(void)
{
    fresh = 0;
    notice_clear("mail");
}

void mail_tick(int64_t now)
{
    reminders_tick(now);
    struct mail_event_news e;
    while (mail_news(&e)) {
        struct notice n = { .when = wall_clock(now) };
        COPY(n.tool, "mail");
        if (e.kind == MAIL_NOT_SENT) {
            COPY(n.key, "mail-unsent");
            COPY(n.title, T("Mail not sent"));
            COPY(n.text, *e.name ? e.name : e.subject);
            snprintf(n.arg, sizeof n.arg, "draft:%" PRId64, e.id);
        } else {
            if (!setting(SET_mail_news)) continue;
            fresh += e.count;
            COPY(n.key, "mail");
            if (fresh > 1) snprintf(n.title, sizeof n.title, T("%d new mails"), fresh);
            else COPY(n.title, e.name);
            COPY(n.text, fresh > 1 ? e.name : e.subject);
            if (fresh == 1) snprintf(n.arg, sizeof n.arg, "%" PRId64, e.id);
            if (setting(SET_mail_news) == 2 && !os_phone()->call) alert_play(ALERT_MESSAGE);
        }
        notice_post(&n);
    }
    // Without a network it waits for one. The next pass after that asks.
    if (now >= due() && online()) {
        asked = now;
        mail_check(0, MAIL_INBOX);
    }
}

int64_t mail_due(int64_t now)
{
    int64_t next = due(), wall = wall_clock(now), reminder = !next_due || wall <= 0 ? APP_IDLE : next_due > wall ? now + next_due - wall : now;
    next = next > now ? next : online() ? now : APP_IDLE;
    return reminder < next ? reminder : next;
}
