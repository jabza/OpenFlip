// Stands in for the shell: runs native/mail/link.c against the real service, for
// tests/mail/mail.py. Each step waits until it's done, and prints what came of it.
#define _POSIX_C_SOURCE 200809L
#include "home.h"
#include "mail/store.h"
#include "platform.h"
#include "settings.h"
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

const char *home_zone_rule(int id) { (void)id; return "CET-1CEST,M3.5.0,M10.5.0/3"; }
const char *home_zone_name(int id) { (void)id; return "Europe/Berlin"; }
int setting(enum setting s) { (void)s; return 0; }
int64_t wall_clock(int64_t now) { (void)now; return (int64_t)time(NULL) * 1000; }

static int64_t monotonic(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static void pass(int ms)
{
    struct pollfd p;
    int64_t now = monotonic();
    mail_update(now);
    poll(&p, 1, mail_wait(&p, ms, now));
    mail_update(monotonic());
}
#define WAIT(done) do { int64_t end_ = monotonic() + 20000; while (!(done)) { if (monotonic() > end_) { printf("too long: %s\n", #done); exit(1); } pass(100); } } while (0)

static int64_t find(const char *subject, int folder)
{
    static struct mail_head h[100];
    int n = mail_heads(0, (enum mail_folder)folder, 0, h, 100);
    for (int i = 0; i < n; ++i) if (!strcmp(h[i].subject, subject)) return h[i].id;
    return 0;
}
static int64_t found(const char *subject)
{
    int64_t id;
    WAIT((id = find(subject, 0)));
    return id;
}
// It can't be read either while the service writes.
static bool gone(int64_t draft)
{
    static struct mail_draft d;
    for (int i = 0; i < 4; ++i, pass(200)) if (mail_draft(draft, &d)) return false;
    return true;
}

int main(int argc, char **argv)
{
    static struct mail m;
    static struct mail_file f;
    static char text[MAIL_READ];
    (void)argc;
    mail_open();
    pass(0);
    for (char **a = argv + 1; *a; ++a) {
        const char *what = *a;
        int64_t began = monotonic();
        printf("%s: ", what);
        if (!strcmp(what, "sign")) {
            mail_sign_in((enum mail_kind)atoi(a[1]), a[2], a[3], NULL);
            WAIT(mail_signing().state != MAIL_SIGN_BUSY);
            printf("%d", mail_signing().state);
            mail_sign_stop();
            a += 3;
        } else if (!strcmp(what, "settle")) {     // Until the first check is over
            WAIT(mail_busy());
            WAIT(!mail_busy());
            printf("%d %d", mail_trouble(0), mail_unread(0));
        } else if (!strcmp(what, "check")) {
            mail_check(0, (enum mail_folder)atoi(a[1]));
            WAIT(!mail_busy());
            printf("%d %d", mail_trouble(0), mail_unread(0));
            ++a;
        } else if (!strcmp(what, "list")) {
            static struct mail_head h[20];
            int n = mail_heads(0, (enum mail_folder)atoi(a[1]), 0, h, 20);
            for (int i = 0; i < n; ++i) printf("%s%s%s", i ? ", " : "", h[i].subject, h[i].unread ? "*" : "");
            ++a;
        } else if (!strcmp(what, "open")) {
            int64_t id = found(a[1]);
            WAIT(mail_get(id, &m) && m.text_is != MAIL_COMING);
            mail_text(id, text, sizeof text);
            printf("%d %s", m.text_is, text);
            ++a;
        } else if (!strcmp(what, "file")) {
            int64_t id = found(a[1]);
            mail_file_fetch(id, 0);
            WAIT(mail_file(id, 0, &f) && f.is != MAIL_COMING);
            printf("%d %s", f.is, f.path);
            ++a;
        } else if (!strcmp(what, "read")) {
            int64_t id = found(a[1]);
            int before = mail_unread(0);
            mail_read(id, true);
            WAIT(mail_unread(0) == before - 1);
            ++a;
        } else if (!strcmp(what, "move")) {
            int64_t id = found(a[1]);
            mail_move(id, (enum mail_folder)atoi(a[2]));
            WAIT(!find(a[1], 0));
            a += 2;
        } else if (!strcmp(what, "send")) {
            struct mail_account all[MAIL_ACCOUNTS];
            mail_accounts(all);
            static struct mail_draft d;
            d = (struct mail_draft){ .id = mail_draft_new(), .account = all->id };
            snprintf(d.to, sizeof d.to, "%s", a[1]);
            snprintf(d.subject, sizeof d.subject, "%s", a[2]);
            snprintf(d.file, sizeof d.file, "%s", a[3]);
            snprintf(d.text, sizeof d.text, "Hello");
            d.picked = true;
            mail_draft_save(&d);
            WAIT(mail_count(0, MAIL_DRAFTS) == 1);
            mail_send(&d);
            WAIT(mail_count(0, MAIL_DRAFTS) == 0);
            a += 3;
        } else if (!strcmp(what, "save")) {       // FILE, chosen just now
            struct mail_account all[MAIL_ACCOUNTS];
            mail_accounts(all);
            static struct mail_draft d;
            d = (struct mail_draft){ .id = mail_draft_new(), .account = all->id, .to = "ben@example.org", .subject = "Saved", .text = "Hello", .picked = true };
            snprintf(d.file, sizeof d.file, "%s", a[1]);
            mail_draft_save(&d);
            // The service asks the bus who sent the file. It can't once this program is gone.
            char copy[200];
            snprintf(copy, sizeof copy, MAIL_FOLDER "/drafts/%lld", (long long)d.id);
            WAIT(!access(copy, R_OK));
            printf("%lld", (long long)d.id);
            ++a;
        } else if (!strcmp(what, "again")) {      // ID: as when it's opened from Drafts and sent
            static struct mail_draft d;
            int64_t id = atoll(a[1]);
            WAIT(mail_draft(id, &d));
            mail_send(&d);
            WAIT(gone(id) || (mail_draft(id, &d) && d.state == MAIL_FAILED));
            printf("%s", gone(id) ? "sent" : "failed");
            ++a;
        } else if (!strcmp(what, "news")) {
            struct mail_event_news n;
            WAIT(mail_news(&n));
            printf("%d %d %s: %s", n.kind, n.count, n.name, n.subject);
        } else if (!strcmp(what, "event")) {
            struct calendar c = {0};
            mail_calendars(&c, 1);
            struct agenda e = { .calendar = c.id, .start = atoll(a[2]) * 1000, .end = atoll(a[2]) * 1000 + 3600000, .remind = -1 }, got[4];
            snprintf(e.title, sizeof e.title, "%s", a[1]);
            mail_event_save(&e);
            WAIT(mail_agenda(atoi(a[3]), atoi(a[3]), got, 4) == 1);
            printf("%s %d", got->title, got->day);
            a += 3;
        } else if (!strcmp(what, "remove")) {
            struct mail_account all[MAIL_ACCOUNTS];
            int n = mail_accounts(all);
            mail_account_remove(all->id);
            WAIT(mail_accounts(all) == n - 1);
        } else if (!strcmp(what, "wait")) {
            for (int64_t end = began + atoi(*++a); monotonic() < end;) pass(50);
            printf("done\n");
            continue;
        }
        fprintf(stderr, "%s %d ms\n", what, (int)(monotonic() - began));
        putchar('\n');
    }
    return 0;
}
