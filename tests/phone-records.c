// The phone's SQLite file, including writers killed at any moment and damage.
// Usage: phone-records EMPTY_DIRECTORY
#include "../native/phone/records.c"
#include <assert.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>

static const char *const file = "records.db";
static struct records w, r;

static bool have(const char *path) { return !access(path, F_OK); }

static void people(void)
{
    struct contact c = {.name = "Alex", .number = "07700900123"}, *list;
    assert(records_contact_save(&w, &c) && records_contacts(&r, &list) == 1);
    assert(list[0].id == 1 && !strcmp(list[0].name, "Alex") && !strcmp(list[0].number, c.number));
    c = list[0];
    free(list);
    strcpy(c.name, "Alexandra");
    assert(records_contact_save(&w, &c) && records_contacts(&r, &list) == 1 && !strcmp(list[0].name, "Alexandra"));
    free(list);
    assert(records_contact_delete(&w, 1) && !records_contacts(&r, &list));
    c.id = 0;
    for (int i = 0; i < 100; ++i) assert(records_contact_save(&w, &c));
    assert(records_contacts(&r, &list) == 100 && list[99].id == 101); // An id is never used twice.
    free(list);
    assert(!records_contact_save(&r, &c)); // The reader can't write.

    char value[8];
    records_get(&r, "radio", value, sizeof value);
    assert(!*value && records_set(&w, "radio", "1") && records_set(&w, "apn", "internet"));
    records_get(&r, "radio", value, sizeof value);
    assert(!strcmp(value, "1"));
    records_get(&r, "apn", value, sizeof value);
    assert(!strcmp(value, "interne"));
}

static void texts(void)
{
    struct conversation *list;
    struct sms m;
    char number[PHONE_NUMBER], draft[PHONE_TEXT];
    assert(records_text_received(&w, "+447700900123", "Hi", 1000) == RECEIVED_NOW);
    assert(records_text_received(&w, "+447700900123", "Hi", 1000) == RECEIVED_BEFORE);
    assert(records_text_received(&w, "+447700900123", "Hi", 2000) == RECEIVED_NOW);
    int64_t id = records_text_send(&w, "07700 900123", "Hello back", 3000);
    assert(id && records_text_count(&r, "07700900123") == 3);
    assert(records_text(&r, "07700900123", 0, &m) && m.id == id && m.state == SMS_SENDING && m.when == 3000);
    assert(records_text(&r, "07700900123", 2, &m) && m.when == 1000 && !records_text(&r, "07700900123", 3, &m));
    assert(records_conversations(&r, &list) == 1 && !strcmp(list[0].number, "+447700900123"));
    assert(list[0].unread == 2 && list[0].mine && !list[0].failed && !strcmp(list[0].text, "Hello back"));
    free(list);
    char *text = records_text_outgoing(&w, id, number);
    assert(text && !strcmp(text, "Hello back") && !strcmp(number, "+447700900123"));
    free(text);
    assert(!records_text_outgoing(&w, 1, number)); // Received, so it can't be sent again.

    assert(!records_text_retry(&w, id) && records_texts_unsent(&w) && records_text_retry(&w, id));
    assert(records_text_result(&w, id, SMS_SENT, 200) && !records_text_retry(&w, id));
    assert(!records_text_report(&w, "07700900123", 201, SMS_DELIVERED));
    assert(!records_text_report(&w, "07700900999", 200, SMS_DELIVERED));
    assert(records_text_report(&w, "447700900123", 200, SMS_DELIVERED) == id);
    assert(!records_text_report(&w, "447700900123", 200, SMS_FAILED)); // Once is enough.
    assert(records_text(&r, "07700900123", 0, &m) && m.state == SMS_DELIVERED);
    assert(records_conversation_read(&w, "07700900123") && records_conversations(&r, &list) == 1 && !list[0].unread);
    free(list);

    // A draft shows up by itself, holds no text back and goes when emptied.
    assert(records_draft_save(&w, "0800", "Later", 9000) && records_conversations(&r, &list) == 2);
    assert(list[0].draft && list[0].mine && list[0].when == 9000 && !strcmp(list[0].text, "Later"));
    free(list);
    records_draft(&r, "0800", draft);
    assert(!strcmp(draft, "Later") && records_draft_save(&w, "0800", "", 0));
    // Sending takes the draft along.
    assert(records_draft_save(&w, "0802", "Now", 9000));
    int64_t out = records_text_send(&w, "0802", "Now", 9001);
    records_draft(&r, "0802", draft);
    assert(out && !*draft && records_text_count(&r, "0802") == 1 && records_conversation_delete(&w, "0802"));
    assert(records_draft_save(&w, "0801", "", 0) && records_conversations(&r, &list) == 1);
    free(list);

    // Nobody's name, senders without a number, and a text cut between two letters.
    char longer[PHONE_TEXT + 2] = {0};
    for (int i = 0; i < PHONE_TEXT; i += 2) memcpy(longer + i, "\u00e9", 2);
    assert(records_text_received(&w, "", "No number", 1) == RECEIVED_NOW);
    assert(records_text_received(&w, "", "Again", 2) == RECEIVED_NOW && records_text_count(&r, "") == 2);
    assert(records_text_received(&w, "PayPal", longer, 5000) == RECEIVED_NOW);
    assert(records_text(&r, "PayPal", 0, &m) && strlen(m.text) == PHONE_TEXT - 2);
    assert(records_conversations(&r, &list) == 3 && strlen(list[0].text) == 78 && !list[0].mine);
    free(list);
    assert(records_text_delete(&w, id) && records_text_count(&r, "07700900123") == 2);
    assert(records_conversation_delete(&w, "PayPal") && records_conversation_delete(&w, "") &&
           records_conversation_delete(&w, "07700900123") && !records_conversations(&r, &list));
    assert(number_from(&r, ask(&r, "SELECT (SELECT count(*) FROM threads)+(SELECT count(*) FROM texts)", ""), -1) == 0);
}

static void calls(void)
{
    struct call_record list[3];
    struct records_call open;
    int64_t id = records_call_begin(&w, "0800", RECORD_MISSED, 50);
    assert(id && !records_call_count(&r) && records_call_path(&w, id, "/call/1"));
    assert(records_call_answered(&w, id, RECORD_IN, 77) && !records_call_find(&w, "/call/2", &open));
    assert(records_call_find(&w, "/call/1", &open) && open.id == id && open.since == 77 && open.kind == RECORD_IN);
    assert(records_call_find(&w, "", &open) && open.id == id && !strcmp(open.number, "0800"));
    assert(!records_calls_close(&w, (int64_t[5]){0, id}) && records_call_delete(&w, 0) && records_call_end(&w, id, RECORD_IN, 61) && !records_call_find(&w, "", &open));
    assert(records_calls(&r, 0, list, 3) == 1 && list[0].seconds == 61 && list[0].seen && list[0].when == 50);
    for (int i = 0; i < RECORDS_CALLS + 5; ++i) {
        id = records_call_begin(&w, "", RECORD_MISSED, i);
        assert(records_call_end(&w, id, RECORD_MISSED, 0));
    }
    assert(records_call_count(&r) == RECORDS_CALLS && records_missed(&r) == RECORDS_CALLS);
    assert(records_calls(&r, RECORDS_CALLS - 1, list, 3) == 1 && list[0].when == 5 && !*list[0].number);
    // One missed call takes the earlier ones from the same number with it.
    assert((id = records_call_begin(&w, "0800", RECORD_MISSED, 1)) && records_call_end(&w, id, RECORD_MISSED, 0));
    assert(records_calls_seen(&w, id) && records_missed(&r) == RECORDS_CALLS - 1);
    assert(records_calls_seen(&w, 0) && !records_missed(&r) && records_calls(&r, RECORDS_CALLS - 1, list, 3) == 1);
    assert(records_call_delete(&w, list[0].id) && records_call_count(&r) == RECORDS_CALLS - 1);
    assert(records_call_delete(&w, 0) && !records_call_count(&r));
}

// Each text was reported as kept before the writer died, so it must be there.
static void killed(void)
{
    int64_t kept = 0, newest = 0;
    srand(1);
    for (int round = 0; round < 60; ++round) {
        int out[2];
        assert(!pipe(out));
        pid_t child = fork();
        if (!child) {
            assert(records_open(&w, file, true));
            for (;;) {
                int64_t id = records_text_send(&w, "0900", "A text of some length to fill a page sooner", 1);
                if (!id || write(out[1], &id, sizeof id) != sizeof id) _exit(1);
            }
        }
        close(out[1]);
        nanosleep(&(struct timespec){.tv_nsec = 3000000 + rand() % 20000000}, NULL);
        assert(!kill(child, SIGKILL) && waitpid(child, NULL, 0) == child);
        for (int64_t id; read(out[0], &id, sizeof id) == sizeof id; ++kept) newest = id;
        close(out[0]);
        assert(records_open(&w, file, true) && !have("records.db.damaged1"));
        int count = records_text_count(&w, "0900");
        assert(count >= kept && count <= kept + round + 1); // One may be kept but not reported.
        assert(number_from(&w, ask(&w, "SELECT count(*) FROM texts WHERE id=?", "i", newest), 0) == 1 || !newest);
        records_close(&w);
    }
    assert(kept > 60);
    printf("%d texts survived 60 kills\n", (int)kept);
}

static void spoil(off_t at, int bytes)
{
    int fd = open(file, O_RDWR);
    assert(fd >= 0);
    for (int i = 0; i < bytes; ++i) assert(pwrite(fd, "\x5a", 1, at + i) == 1);
    close(fd);
}

static void damaged(void)
{
    // At the start, where it's no longer a database. A stale journal goes along.
    spoil(0, 100);
    close(open("records.db-journal", O_CREAT | O_WRONLY, 0600));
    assert(records_open(&w, file, true) && have("records.db.damaged1") &&
           have("records.db.damaged1-journal") && !records_text_count(&w, "0900"));
    for (int i = 0; i < 2000; ++i) assert(records_text_send(&w, "0900", "Something to fill a few pages with", i));
    records_close(&w);
    // In the middle, found by the check at the start.
    spoil(4096 * 6, 3000);
    assert(records_open(&w, file, true) && have("records.db.damaged2"));
    // While it's in use. That change is lost and the next one is kept.
    for (int i = 0; i < 2000; ++i) assert(records_text_send(&w, "0900", "Something to fill a few pages with", i));
    assert(!records_text_send(&r, "0900", "", 0));
    spoil(4096, 4096 * 30);
    sqlite3_exec(w.db, "PRAGMA shrink_memory", NULL, NULL, NULL);
    for (int i = 0; i < 50 && !w.damaged; ++i) records_text_send(&w, "0900", "Lost", i);
    assert(w.damaged && !records_text_send(&w, "0900", "Lost", 1) && !have("records.db.damaged3"));
    assert(records_mend(&w) && !records_mend(&w) && have("records.db.damaged3"));
    assert(records_text_send(&w, "0900", "Kept", 1) && records_text_count(&w, "0900") == 1);
    records_close(&w);

    // A newer version's file is used as it is, after an update was rolled back.
    assert(records_open(&w, file, true) && !sqlite3_exec(w.db, "PRAGMA user_version=9", 0, 0, 0));
    records_close(&w);
    assert(records_open(&w, file, true) && records_text_count(&w, "0900") == 1);
    assert(number_from(&w, ask(&w, "PRAGMA user_version", ""), 0) == 9);
    records_close(&w);
}

int main(int argc, char **argv)
{
    assert(argc == 2 && !chdir(argv[1]));
    umask(027);
    assert(!records_open(&r, file, false) && records_contacts(&r, &(struct contact *){0}) == -1);
    assert(records_open(&w, file, true) && records_open(&r, file, false));
    struct stat info;
    assert(!stat(file, &info) && (info.st_mode & 0777) == 0640);
    people();
    texts();
    calls();
    records_close(&r);
    records_close(&w);
    killed();
    damaged();
    assert(!records_open(&w, "/nowhere/records.db", true) && !records_text_send(&w, "1", "a", 1));
    puts("OPENFLIP_PHONE_RECORDS_OK");
    return 0;
}
