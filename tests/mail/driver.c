// Runs the network half of Mail step by step, for tests/mail/mail.py:
//   driver sync 0 text 3 file 3 0 send 7
// It prints what each step came to, as a number of enum mail_trouble.
#include "mail/sync.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void progress(void *ctx, int64_t mail, int file, int percent)
{
    (void)ctx, (void)mail, (void)file;
    fprintf(stderr, "%d%% ", percent);
}

static void tell(const struct agenda *e)
{
    printf("%lld|%d-%d|%lld|%lld|%d%d%d|%d|%s|%s\n", (long long)e->id, e->day, e->last, (long long)e->start / 1000, (long long)e->end / 1000,
           e->all_day, e->repeats, e->writable, e->remind, e->title, e->place);
}

static void pause_store(void *ctx) { store_pause(ctx); }

int main(int argc, char **argv)
{
    static struct store store;
    static struct sync sync = { .store = &store, .folder = -1, .progress = progress };
    (void)argc;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    if (!store_open(&store, MAIL_FOLDER "/mail.db", true)) return puts("no store"), 1;
    wire_waits = pause_store;
    wire_waits_ctx = &store;
    for (char **a = argv + 1; *a; ++a) {
        const char *what = *a;
        int64_t id = a[1] ? atoll(a[1]) : 0;
        int did = -1;
        if (!strcmp(what, "secret")) { did = !sync_secret_save(id, a[2]); a += 2; }
        else if (!strcmp(what, "account")) { did = !sync_account(&sync, id); ++a; }
        else if (!strcmp(what, "try")) did = (int)sync_try(&sync);
        else if (!strcmp(what, "sync")) { did = (int)sync_folder(&sync, (enum mail_folder)id); ++a; printf("arrived %d ", sync.arrived); }
        else if (!strcmp(what, "older")) { did = (int)sync_older(&sync, (enum mail_folder)id); ++a; }
        else if (!strcmp(what, "ops")) did = (int)sync_ops(&sync);
        else if (!strcmp(what, "text")) { did = (int)sync_text(&sync, id); ++a; }
        else if (!strcmp(what, "file")) { did = (int)sync_file(&sync, id, atoi(a[2])); a += 2; }
        else if (!strcmp(what, "send")) { did = (int)sync_send(&sync, id); ++a; }
        // save ID CALENDAR START END ALL-DAY REPEAT REMIND TITLE, with days for a whole day
        else if (!strcmp(what, "save")) {
            struct agenda e = { .id = id, .calendar = atoll(a[2]), .start = atoll(a[3]) * 1000, .end = atoll(a[4]) * 1000, .all_day = atoi(a[5]), .repeat = atoi(a[6]), .remind = atoi(a[7]) };
            if (e.all_day) e.day = atoi(a[3]), e.last = atoi(a[4]);
            snprintf(e.title, sizeof e.title, "%s", a[8]);
            did = !sync_event_save(&store, &e, &(struct ics_zone){ "CET-1CEST,M3.5.0,M10.5.0/3", "Europe/Berlin" });
            a += 8;
        }
        else if (!strcmp(what, "remove")) { did = !sync_event_delete(&store, id); ++a; }
        else if (!strcmp(what, "answer")) { did = !sync_answer(&store, id, (enum mail_reply)atoi(a[2]), a[3]); a += 3; }
        else if (!strcmp(what, "calendars")) did = (int)sync_calendars(&sync);
        else if (!strcmp(what, "agenda")) {
            static struct agenda list[100];
            did = store_agenda(&store, (int)id, atoi(a[2]), list, 100);
            for (int i = 0; i < did; ++i) tell(&list[i]);
            a += 2;
        }
        else if (!strcmp(what, "reminder")) {
            struct agenda list[2];
            int64_t at = store_next_reminder(&store, id * 1000);
            did = store_reminders(&store, id * 1000, at, list, 2);
            if (did) printf("%lld ", (long long)at / 1000), tell(list);
            ++a;
        }
        printf("%s %d\n", what, did);
    }
    sync_close(&sync);
    store_close(&store);
    // Not getrusage(): that begins with what Python had before it became this.
    char line[200];
    FILE *status = fopen("/proc/self/status", "re");
    while (status && fgets(line, sizeof line, status)) if (!strncmp(line, "VmHWM:", 6)) fprintf(stderr, "peak %d KB\n", atoi(line + 6));
    if (status) fclose(status);
    return 0;
}
