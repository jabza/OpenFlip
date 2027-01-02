// The shell's side of WhatsApp together with the real service, which has no account
// and no network here. The records are made up. Nothing is sent to anybody.
//
// docs/whatsapp.md says how to run it: whatsapp-link OPENFLIP-WHATSAPP PICTURE.jpg
#define _GNU_SOURCE
#include "whatsapp/whatsapp.h"
#include <assert.h>
#include <poll.h>
#include <signal.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

const char *T(const char *english) { return english; }
bool phone_name(const char *number, char out[PHONE_NAME])
{
    if (strcmp(number, "+447700900123")) return false;
    strcpy(out, "Ada");
    return true;
}
void phone_status(struct phone_status *out) { *out = (struct phone_status){ .country = 234 }; }

static const char *service;
static pid_t child;
static int64_t ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }

static void start(void)
{
    if ((child = fork())) return;
    execl(service, service, WA_FOLDER, WA_SOCKET, (char *)NULL);
    _exit(127);
}
static void stop(int how) { kill(child, how); assert(waitpid(child, NULL, 0) == child); unlink(WA_SOCKET); }

static bool pass(void)
{
    struct pollfd p;
    int wait = wa_wait(&p, 100, ms());
    poll(&p, 1, wait > 100 ? 100 : wait);
    return wa_update(ms());
}
// Goes on until it's true, as the shell's loop would.
#define UNTIL(what) do { int64_t end_ = ms() + 8000; while (!(what)) { assert(ms() < end_ || !#what); pass(); } } while (0)

static void sql(const char *what)
{
    sqlite3 *db;
    char *why = NULL;
    assert(!sqlite3_open(WA_FOLDER "/chats.db", &db));
    if (sqlite3_exec(db, what, NULL, NULL, &why)) { fprintf(stderr, "%s\n", why); abort(); }
    sqlite3_close(db);
}

static struct wa_status status(void) { struct wa_status s; wa_status(&s); return s; }
static struct wa_message newest(int64_t chat) { static struct wa_message m; assert(wa_message(chat, 0, &m)); return m; }
static struct wa_chat chat(int64_t id) { struct wa_chat c = {0}; wa_chat(id, &c); return c; }

static const char samples[] =
    "INSERT INTO choice VALUES(100, 1);"
    "INSERT INTO person VALUES('447700900123@s.whatsapp.net', '+447700900123', 'Ada L', 'adal');"
    "INSERT INTO person VALUES('447700900124@s.whatsapp.net', '+447700900124', '', 'Bo');"
    "INSERT INTO person VALUES('447700900125@s.whatsapp.net', '+447700900125', '', '');"
    "INSERT INTO alias VALUES('998877665544@lid', '447700900124@s.whatsapp.net');"
    "INSERT INTO chat(id, jid, at, unread) VALUES(1, '447700900123@s.whatsapp.net', 1000, 2);"
    "INSERT INTO chat(id, jid, at) VALUES(2, '447700900125@s.whatsapp.net', 2000);"
    "INSERT INTO chat(id, jid, grp, name, at, muted, unread, closed) VALUES(3, '1203630001@g.us', 1, 'Sunday', 3000, -1, 5, 1);"
    "INSERT INTO chat(id, jid, at, pinned, archived) VALUES(4, '447700900124@s.whatsapp.net', 10, 1, 1);"
    "INSERT INTO message(id, chat, wid, sender, address, at, kind, state, text) VALUES"
    " (1, 1, 'A', '447700900123@s.whatsapp.net', '', 990, 0, 0, 'Hello'), (2, 1, 'B', '', '', 995, 0, 4, 'Hi'),"
    " (4, 2, 'D', '', '', 2000, 0, 2, 'Later'), (5, 3, 'E', '447700900124@s.whatsapp.net', '', 2900, 11, 0, 'added' || char(10) || '447700900123@s.whatsapp.net' || char(10) || '447700900125@s.whatsapp.net'),"
    " (6, 3, 'F', '447700900124@s.whatsapp.net', '', 3000, 0, 0, 'Ask @998877665544 or @447700900123 or @12'), (7, 4, 'G', '', '', 10, 0, 2, 'Old');"
    "INSERT INTO message(id, chat, wid, sender, address, at, kind, state, text, quote, quote_sender, quote_kind, quote_text, starred) VALUES"
    " (3, 1, 'C', '447700900123@s.whatsapp.net', '', 1000, 0, 0, 'Yes', 'B', '', 0, 'Hi', 1);"
    "INSERT INTO message(id, chat, wid, sender, address, at, kind, state, name, file, bytes) VALUES"
    " (8, 2, 'H', '447700900125@s.whatsapp.net', '', 1900, 6, 0, '../.Plan/A.pdf', 2, 5);";

static void records(void)
{
    struct wa_message m;
    struct wa_chat c;
    sql(samples);
    mkdir(WA_FOLDER "/files", 0700);
    FILE *f = fopen(WA_FOLDER "/files/8", "w");
    assert(f && fputs("%PDF-", f) >= 0 && !fclose(f));
    start();
    wa_front(true, true, true);
    UNTIL(status().link == WA_LINKED && wa_chat_count(false, NULL) == 3);
    assert(wa_unread() == 1 && wa_chat_count(true, NULL) == 1);
    assert(wa_chats(false, NULL, 0, &c) && c.id == 3 && c.group && c.muted && c.closed && c.unread == 5 && !strcmp(c.who, "~Bo"));
    assert(!strcmp(c.last, "Ask @~Bo or @Ada or @12"));
    assert(wa_chats(false, NULL, 1, &c) && c.id == 2 && !strcmp(c.name, "+44 7700 900125") && c.state == WA_SENT && !*c.who);
    assert(wa_chats(false, NULL, 2, &c) && c.id == 1 && !strcmp(c.name, "Ada") && c.unread == 2 && c.when == 1000000);
    assert(wa_chats(true, NULL, 0, &c) && c.id == 4 && !strcmp(c.name, "~Bo"));
    assert(wa_message(3, 1, &m) && m.type == WA_NEWS && !strcmp(m.text, "~Bo added Ada, +44 7700 900125"));
    assert(wa_message_count(1) == 3 && wa_message_back(1, 1) == 2);
    m = newest(1);
    assert(!strcmp(m.text, "Yes") && !strcmp(m.from, "Ada") && !strcmp(m.quote, "Hi") && !strcmp(m.quote_from, "You") && m.starred);
    int64_t where;
    assert(wa_starred_count() == 1 && wa_starred(0, &where, &m) && where == 1 && m.id == 3);

    // A sender's name for a file stays inside the folder, and the file stays when it's deleted.
    char path[WA_PATH], said[6] = "";
    assert(!wa_file(1, path) && wa_file(8, path));
    assert(!strncmp(path, WA_LINKS "/", sizeof WA_LINKS) && !strchr(path + sizeof WA_LINKS, '/') && strstr(path, "A.pdf"));
    unlink(WA_FOLDER "/files/8");
    f = fopen(path, "r");
    assert(f && fgets(said, sizeof said, f) && !strcmp(said, "%PDF-") && !fclose(f));
}

static void writing(void)
{
    char draft[WA_TEXT];
    wa_front(true, true, true);
    wa_open(1);
    UNTIL(!chat(1).unread);
    wa_draft_save(1, "Perhaps");
    UNTIL(chat(1).draft);
    wa_draft(1, draft);
    assert(!strcmp(draft, "Perhaps"));
    wa_draft_save(1, "");
    wa_send(1, "Two\nlines", 3);
    UNTIL(newest(1).state == WA_SENDING);
    assert(!strcmp(newest(1).text, "Two\nlines") && !strcmp(newest(1).quote, "Yes") && !*newest(1).from && newest(1).id > 8);
    UNTIL(!chat(1).draft && chat(1).state == WA_SENDING);
    wa_star(3, false);
    wa_mark(3, WA_MUTE, false);
    wa_mark(2, WA_PIN, true);
    UNTIL(!wa_starred_count() && !chat(3).muted && chat(2).pinned);
    assert(wa_unread() == 1);
    wa_send_place(1, 51.5, -0.125);
    UNTIL(newest(1).type == WA_PLACE);
    double latitude, longitude;
    assert(wa_place(newest(1).id, &latitude, &longitude) && latitude == 51.5 && longitude == -0.125);
    wa_send_person(1, "Cy", "+447700900126");
    UNTIL(newest(1).type == WA_PERSON);
    char name[WA_NAME], number[WA_NUMBER];
    assert(wa_person(newest(1).id, name, number) && !strcmp(name, "Cy") && !strcmp(number, "+447700900126"));
    // Without WhatsApp nobody knows whether a number is on it.
    wa_find("07700 900127");
    int64_t found;
    UNTIL(wa_found(&found) == WA_NO_ANSWER);
    wa_choose(WA_GROUPS, 0);
    pass();
    assert(!wa_choice(WA_GROUPS) && wa_choice(WA_STAY) == 1);
}

static void photo(const char *picture)
{
    int w = 0, h = 0;
    assert(!wa_pick("/nowhere") && wa_picked() == WA_NO_PHOTO);
    assert(wa_pick(service)); // Not a picture
    UNTIL(wa_picked() != WA_PICKING);
    assert(wa_picked() == WA_NO_PHOTO && wa_pick(picture));
    UNTIL(wa_picked() != WA_PICKING);
    assert(wa_picked() == WA_PICKED);
    struct wa_view view = { .message = WA_PICK, .width = 240, .height = 200, .zoom = 1, .x = 50, .y = 50 };
    wa_show(&view);
    const uint16_t *pixels = NULL;
    UNTIL((pixels = wa_shown(&w, &h)));
    assert(w <= 240 && h <= 200 && (w == 240 || h == 200));
    unsigned sum = 0;
    for (int i = 0; i < w*h; ++i) sum += pixels[i];
    assert(sum);
    wa_send_photo(1, "Look");
    wa_show(&(struct wa_view){0});
    UNTIL(newest(1).type == WA_PHOTO && newest(1).width);
    struct wa_message m = newest(1);
    static uint16_t small[WA_SMALL_W * WA_SMALL_H];
    assert(!strcmp(m.text, "Look") && m.file == WA_HERE && m.width <= WA_SMALL_W && m.height <= WA_SMALL_H);
    UNTIL(wa_small(m.id, small, WA_SMALL_W * WA_SMALL_H));
    char path[WA_PATH];
    assert(wa_file(m.id, path) && strstr(path, ".jpg") && !access(path, R_OK));
}

// The service dies, and what the owner does meanwhile isn't lost.
static void killed(void)
{
    int64_t look_at;
    stop(SIGKILL);
    UNTIL(status().link == WA_LINKED && status().online == WA_OFFLINE);
    assert(!wa_awake(&look_at) && !look_at);
    wa_send(2, "While it was away", 0);
    wa_star(1, true);
    start();
    UNTIL(wa_starred_count() == 1 && !strcmp(newest(2).text, "While it was away"));
    assert(newest(2).state == WA_SENDING && newest(1).type == WA_PHOTO);
    // It looks for a network, then lets the phone sleep and says when to try again.
    UNTIL(wa_awake(&look_at));
    wa_front(false, false, true);
}

int main(int argc, char **argv)
{
    if (argc != 3) return 2;
    service = argv[1];
    alarm(60);
    assert(!mkdir(WA_FOLDER, 0700));
    wa_start();
    assert(status().link == WA_UNLINKED && !wa_chat_count(false, NULL));
    wa_front(true, true, true); // Nobody is linked, so only looking at the tool calls the service.
    UNTIL(status().link == WA_ABSENT);
    start();
    UNTIL(status().link == WA_UNLINKED);
    wa_front(false, false, true);
    for (int i = 0; i < 10; ++i) pass();
    // It has nothing to do then and ends by itself.
    assert(waitpid(child, NULL, 0) == child);
    unlink(WA_SOCKET);
    records();
    writing();
    photo(argv[2]);
    killed();
    // Off this phone, and nothing stays.
    wa_unlink();
    wa_front(true, true, true);
    UNTIL(status().link == WA_UNLINKED && !wa_chat_count(false, NULL) && !wa_chat_count(true, NULL));
    assert(access(WA_FOLDER "/files/10", F_OK));
    wa_close();
    stop(SIGTERM);
    puts("WhatsApp link: OK");
}
