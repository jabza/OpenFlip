// Mail and the synced calendars over the made-up mailbox of mail/fake.c: reading,
// files, writing, accounts, and what other tools and the clock bring about.
#include "test.h"
#include "device/fake.h"
#include "events.h"
#include "home.h"
#include "mail-news.h"
#include "mail/fake.h"
#include "media.h"
#include "media/fake.h"
#include "notices.h"
#include "platform.h"
#include "settings.h"
#include "tools/mail-tool.h"
#include "ui.h"
#include "when.h"
#include <inttypes.h>
#include <string.h>

// Time passes, and an open app goes on by itself when it waited for something.
static int64_t later(struct phone *s, int64_t now, int ms)
{
    for (int i = 0; i < ms; i += 100) {
        os_draw(s, now);
        os_next(s, now);
        now = wait_ms(s, now, 100);
    }
    return now;
}
// One after the other with a pause, since a second OK right after the first is ignored.
static int64_t go(struct phone *s, const char *keys, int64_t now)
{
    for (char one[2] = ""; (*one = *keys++);) {
        press(s, one, now);
        now = later(s, now, 500);
    }
    return now;
}
static int64_t newest(enum mail_folder folder)
{
    struct mail_head h;
    return mail_heads(0, folder, 0, &h, 1) ? h.id : 0;
}
static bool in(const struct phone *s, const char *tool) { return s->page == APP && s->app[0] == tool_at(tool_find(tool))->app; }
static int64_t open_mail(struct phone *s, int64_t now)
{
    os_leave_apps(s);
    s->page = HOME;
    CHECK(os_open(s, tool_find("mail"), now));
    return later(s, now, 1500);
}

static int64_t accounts(struct phone *s, int64_t now)
{
    struct mail_account all[MAIL_ACCOUNTS];
    fake_mail_empty();
    now = open_mail(s, now);
    frame(s, "mail-first", now);
    CHECK(mail_accounts(all) == 0);
    now = go(s, "o", now);
    frame(s, "mail-kinds", now);
    now = go(s, "o", now);
    frame(s, "mail-address", now);
    // Google's own ending is added, and the password has to have 16 letters.
    now = go(s, "2o", now);
    frame(s, "mail-app-password", now);
    now = go(s, "o", now);
    frame(s, "mail-scan", now);
    now = go(s, "o22o", now);
    frame(s, "mail-password-short", now);
    CHECK(mail_signing().state == MAIL_SIGN_IDLE);
    now = go(s, "22222222222222o", now);
    now = later(s, now, 2000);
    CHECK(mail_accounts(all) == 1 && !strcmp(all[0].address, "a@gmail.com") && all[0].calendar);
    frame(s, "mail-signed-in", now);

    // Outlook shows a code, and Back gives up.
    now = go(s, "do", now);
    now = go(s, "do", now);
    now = later(s, now, 1600);
    frame(s, "mail-code", now);
    CHECK(mail_signing().state == MAIL_SIGN_CODE);
    now = go(s, "b", now);
    CHECK(mail_signing().state == MAIL_SIGN_IDLE);
    // Nobody knows the servers of another provider, so it asks.
    now = go(s, "do2*", now);
    frame(s, "mail-symbols", now);
    now = go(s, "b", now);
    os_leave_apps(s);

    // No connection
    fake_mail_trouble(MAIL_OFFLINE);
    now = open_mail(s, now);
    frame(s, "mail-offline", now);
    fake_mail_trouble(MAIL_FINE);

    // Its switches, and removing it
    now = go(s, "<uoo", now);
    frame(s, "mail-account", now);
    now = go(s, "ddo", now);
    CHECK(mail_accounts(all) == 1 && all[0].mail && !all[0].calendar);
    now = go(s, "uo", now);
    CHECK(mail_accounts(all) == 1 && !all[0].mail);
    now = go(s, "uuo", now);
    frame(s, "mail-remove", now);
    now = go(s, "b", now);
    CHECK(mail_accounts(all) == 1);
    now = go(s, "oo", now);
    CHECK(!mail_accounts(all));
    os_leave_apps(s);
    return now;
}

static int64_t reading(struct phone *s, int64_t now)
{
    struct mail m;
    struct mail_file f;
    fake_mail_start();
    now = open_mail(s, now);
    frame(s, "mail-inbox", now);
    int unread = mail_unread(0), count = mail_count(0, MAIL_INBOX);
    int64_t photos = newest(MAIL_INBOX);
    CHECK(unread == 3 && count == 8);
    now = go(s, "o", now);
    frame(s, "mail-page", now);
    CHECK(mail_unread(0) == 2 && mail_get(photos, &m) && m.files == 3);

    // Large text needs one more line above the files. The same one stays chosen.
    now = go(s, "d", now);
    for (int large = 1; large >= 0; --large) {
        setting_set(SET_large_text, large);
        now = later(s, now, 200);
        CHECK(mail_page_chosen() == 1);
    }
    now = go(s, "u", now);
    // A file is fetched, and opens by itself once it's here. Back returns to the mail.
    now = go(s, "o", now);
    CHECK(mail_file(photos, 0, &f) && f.is == MAIL_COMING);
    frame(s, "mail-file-coming", now);
    now = later(s, now, 1500);
    CHECK(in(s, "files") && media_view()->form == MEDIA_AS_PICTURE);
    now = go(s, "b", now);
    CHECK(in(s, "mail"));
    now = go(s, "ddo", now);
    now = later(s, now, 1500);
    CHECK(in(s, "files"));
    now = go(s, "b", now);
    // It doesn't open any more once the owner has gone on to something else.
    now = go(s, "uo", now);
    now = go(s, "<", now);
    now = later(s, now, 2000);
    frame(s, "mail-archived", now);
    CHECK(in(s, "mail") && mail_count(0, MAIL_INBOX) == count - 1 && newest(MAIL_ARCHIVE) == photos);

    // An invitation, and the answer to it
    now = go(s, "o", now);
    frame(s, "mail-invitation", now);
    now = go(s, "o", now);
    frame(s, "mail-answer", now);
    now = go(s, "o", now);
    CHECK(mail_get(newest(MAIL_INBOX), &m) && m.invite.reply == MAIL_YES);
    now = go(s, ">", now);
    frame(s, "mail-options", now);
    // Delete is the last one. What is in Trash can go for good.
    now = go(s, "uo", now);
    CHECK(mail_count(0, MAIL_INBOX) == count - 2 && mail_count(0, MAIL_TRASH) == 1);
    now = go(s, "<", now);
    frame(s, "mail-folders", now);
    for (int i = 0; i < 6; ++i) now = go(s, "d", now);
    now = go(s, "oo>uo", now);
    frame(s, "mail-delete", now);
    now = go(s, "o", now);
    CHECK(!mail_count(0, MAIL_TRASH));
    frame(s, "mail-trash-empty", now);

    // Links say where they go.
    now = go(s, "bo>", now);
    now = go(s, "ddo", now);
    frame(s, "mail-links", now);
    // One of them is somebody's address. It starts a mail to them, with nothing that the sender put in.
    struct mail_draft d;
    now = go(s, "ddo", now);
    frame(s, "mail-link-address", now);
    now = go(s, "2obb", now);
    CHECK(mail_draft(newest(MAIL_DRAFTS), &d) && !strcmp(d.to, "help@rail.example") && !strstr(d.subject, "Booking") && *d.subject && !d.about);
    mail_draft_delete(d.id);
    now = later(s, now, 200);
    CHECK(in(s, "mail"));
    now = go(s, "bb", now);
    CHECK(s->page != APP);
    return now;
}

static int64_t writing(struct phone *s, int64_t now)
{
    struct mail_draft d;
    now = open_mail(s, now);
    // An answer to the newest one: only the text is missing.
    now = go(s, "oo", now);
    CHECK(s->app[1] && mail_count(0, MAIL_DRAFTS) == 0);
    now = go(s, "66", now);
    frame(s, "mail-reply", now);
    now = go(s, "o", now);
    frame(s, "mail-form", now);
    // Left without sending, it's in Drafts and goes on from there.
    now = go(s, "b", now);
    CHECK(mail_count(0, MAIL_DRAFTS) == 1 && !fake_mail_sent());
    now = go(s, "b<dddo", now);
    frame(s, "mail-drafts", now);
    now = go(s, "o", now);
    // With a picture
    now = go(s, "uo", now);
    CHECK(s->app[2] == tool_at(tool_find("mail"))->app);
    now = go(s, "o", now);
    frame(s, "mail-form-file", now);
    now = go(s, "do", now);
    now = later(s, now, 2000);
    const struct mail_draft *sent = fake_mail_sent();
    CHECK(sent && strstr(sent->to, "@") && !strncmp(sent->subject, "Re:", 3) && *sent->text && strstr(sent->file, ".jpg"));
    CHECK(!mail_count(0, MAIL_DRAFTS));

    // A new one. Known people are found by the first letters, and an address by itself needs a dot.
    now = go(s, ">", now);
    frame(s, "mail-to", now);
    now = go(s, "2", now);
    now = later(s, now, 1200);
    frame(s, "mail-to-found", now);
    now = go(s, "o", now);
    frame(s, "mail-subject", now);
    now = go(s, "b", now);
    frame(s, "mail-form-new", now);
    // Nothing in it yet
    now = go(s, "uo", now);
    frame(s, "mail-form-empty", now);
    now = go(s, ">", now);
    frame(s, "mail-drop", now);
    now = go(s, "o", now);
    CHECK(!mail_count(0, MAIL_DRAFTS) && in(s, "mail"));
    os_leave_apps(s);

    // Files sends one with it.
    s->page = HOME;
    CHECK(os_open(s, tool_find("calculator"), now));
    app_show("mail", "attach:/phone/Pictures/Hills.jpg");
    now = later(s, now, 300);
    now = go(s, "2o", now);
    now = go(s, "b", now);
    frame(s, "mail-sending-file", now);
    now = go(s, "b", now);
    CHECK(mail_draft(newest(MAIL_DRAFTS), &d) && !strcmp(d.file, "/phone/Pictures/Hills.jpg") && *d.to);
    mail_draft_delete(d.id);
    now = later(s, now, 200);
    os_leave_apps(s);
    s->page = HOME;
    return now;
}

static int64_t news(struct phone *s, int64_t now)
{
    int checks = fake_mail_checks();
    // Every half hour, but not without a network.
    mail_asked(now);
    now = wait_ms(s, now, 29*60000);
    CHECK(fake_mail_checks() == checks);
    now = wait_ms(s, now, 2*60000);
    CHECK(fake_mail_checks() == checks + 1 && os_due(now) <= now + 30*60000);
    setting_set(SET_mail_every, 0);
    now = wait_ms(s, now, 200*60000);
    CHECK(fake_mail_checks() == checks + 1);
    setting_set(SET_mail_every, 30);

    // One line for all of them, and OK on it opens the mail.
    mail_seen();
    int posted = notice_count(); // Reminders of the synced calendars by now
    fake_mail_arrive("Anna Berg", "Tickets for Friday", "Two seats, row F.");
    now = wait_ms(s, now, 200);
    frame(s, "mail-notice", now);
    CHECK(notice_count() == posted + 1 && mail_fresh() == 1);
    press(s, ">", now);
    frame(s, "notices-mail", now);
    press(s, "o", now);
    now = later(s, now, 800);
    frame(s, "mail-from-notice", now);
    CHECK(in(s, "mail") && notice_count() == posted);
    now = go(s, "b", now);
    fake_mail_arrive("Ben Okafor", "One", "1");
    fake_mail_arrive("Priya Shah", "Two", "2");
    os_leave_apps(s);
    s->page = HOME;
    now = wait_ms(s, now, 200);
    frame(s, "mail-notices", now);
    CHECK(notice_count() == posted + 1 && mail_fresh() == 2);
    now = open_mail(s, now);
    CHECK(!mail_fresh() && notice_count() == posted);
    os_leave_apps(s);
    s->page = HOME;
    return now;
}

static int agenda_of(int day, const char *title, struct agenda *out)
{
    static struct agenda all[20];
    int found = 0, n = mail_agenda(day, day, all, 20);
    for (int i = 0; i < n; ++i) if (!strcmp(all[i].title, title)) *out = all[i], ++found;
    return found;
}

static int64_t calendars(struct phone *s, int64_t now)
{
    struct agenda e;
    fake_mail_start();
    now = wait_ms(s, now, 200);
    int today = when_today(wall_clock(now)), own = event_count();
    setting_set(SET_event_calendar, 0);
    CHECK(os_open(s, tool_find("calendar"), now));
    frame(s, "calendar-synced", now);
    now = go(s, "o", now);
    frame(s, "calendar-synced-day", now);
    now = go(s, "do", now);
    frame(s, "calendar-synced-event", now);
    // Another hour, and the length stays.
    CHECK(agenda_of(today, "Climbing with Ben", &e) == 1 && e.end - e.start == 90*60000);
    now = go(s, "odd", now);
    press(s, "1945", now);
    frame(s, "calendar-synced-form", now);
    now = go(s, "b", now);
    CHECK(agenda_of(today, "Climbing with Ben", &e) == 1 && e.start == when_moment(today, 19*60 + 45) && e.end - e.start == 90*60000);
    // Of a repeating one only this time goes.
    now = go(s, "uo>", now);
    frame(s, "calendar-synced-delete", now);
    now = go(s, "o", now);
    CHECK(!agenda_of(today, "Stand-up", &e) && agenda_of(today + 1, "Stand-up", &e) == 1);

    // A new one goes to the first calendar there, with a reminder that comes in time.
    now = go(s, ">", now);
    now = go(s, "2", now);
    now = later(s, now, 1200);
    now = go(s, "o", now);
    press(s, "2200", now);
    now = go(s, "dd", now);
    now = go(s, "oddo", now);
    now = go(s, "do", now);
    frame(s, "calendar-which", now);
    now = go(s, "o", now);
    frame(s, "calendar-new-synced", now);
    now = go(s, "b", now);
    CHECK(event_count() == own && agenda_of(today, "A", &e) == 1 && e.start == when_moment(today, 22*60) && e.end - e.start == 60*60000 && e.remind == 10);
    frame(s, "calendar-new-there", now);
    press(s, "e", now);
    fake_wall_offset = when_moment(today, 21*60 + 49) - now;
    now = wait_ms(s, now, 1000);
    int posted = notice_count(); // Of the event at a quarter to eight, which is over
    alert_stop();
    CHECK(fake_wake == when_moment(today, 21*60 + 50));
    now = wait_ms(s, now, 2*60000);
    CHECK(notice_count() == posted + 1 && fake_alert == ALERT_MESSAGE);
    alert_stop();
    press(s, ">", now);
    frame(s, "notices-synced", now);
    press(s, "o", now);
    frame(s, "calendar-synced-reminded", now);
    now = go(s, "o", now);
    frame(s, "calendar-synced-new-event", now);
    now = go(s, ">o", now);
    CHECK(!agenda_of(today, "A", &e));

    // Or on the phone alone, and the next one then as well.
    now = go(s, ">", now);
    now = go(s, "2", now);
    now = later(s, now, 1200);
    now = go(s, "odddouob", now);
    CHECK(event_count() == own + 1 && setting(SET_event_calendar) == -1);
    frame(s, "calendar-own-there", now);
    now = go(s, "o>o", now);
    CHECK(event_count() == own);
    os_leave_apps(s);
    s->page = HOME;
    setting_set(SET_event_calendar, 0);
    return now;
}

void mail_test(void)
{
    struct phone s = { .page = HOME };
    int64_t now = 50000000, offset = fake_wall_offset;
    notices_hide();
    fake_wall_offset = when_moment(when_number(&(struct tm){ .tm_year = 127, .tm_mon = 1, .tm_mday = 3 }), 8*60) - now;
    now = accounts(&s, now);
    now = reading(&s, now);
    now = writing(&s, now);
    now = news(&s, now);
    calendars(&s, now);
    // The tests after this one have no mail.
    fake_mail_empty();
    mail_seen();
    fake_wall_offset = offset;
}
