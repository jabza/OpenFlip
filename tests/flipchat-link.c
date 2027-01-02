// The shell's side of FlipChat together with the real service, which has no account
// and no network here. The records are made up. Nothing is sent to anybody.
//
// docs/flipchat.md says how to run it: flipchat-link OPENFLIP-FLIPCHAT PICTURE.jpg
#define _GNU_SOURCE
#include "flipchat/flipchat.h"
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
    execl(service, service, FC_FOLDER, FC_SOCKET, (char *)NULL);
    _exit(127);
}
static void stop(int how) { kill(child, how); assert(waitpid(child, NULL, 0) == child); unlink(FC_SOCKET); }

static bool pass(void)
{
    struct pollfd p;
    int wait = fc_wait(&p, 100, ms());
    poll(&p, 1, wait > 100 ? 100 : wait);
    return fc_update(ms());
}
// Goes on until it's true, as the shell's loop would.
#define UNTIL(what) do { int64_t end_ = ms() + 8000; while (!(what)) { assert(ms() < end_ || !#what); pass(); } } while (0)

static void sql(const char *what)
{
    sqlite3 *db;
    char *why = NULL;
    assert(!sqlite3_open(FC_FOLDER "/chats.db", &db));
    if (sqlite3_exec(db, what, NULL, NULL, &why)) { fprintf(stderr, "%s\n", why); abort(); }
    sqlite3_close(db);
}

static struct fc_status status(void) { struct fc_status s; fc_status(&s); return s; }
static struct fc_message newest(int64_t chat) { static struct fc_message m; assert(fc_message(chat, 0, &m)); return m; }
static struct fc_chat chat(int64_t id) { struct fc_chat c = {0}; fc_chat(id, &c); return c; }

static const char samples[] =
    "INSERT INTO choice VALUES(100, 1);"
    "INSERT INTO person VALUES('447700900123@s.flipchat.net', '+447700900123', 'Ada L', 'adal');"
    "INSERT INTO person VALUES('447700900124@s.flipchat.net', '+447700900124', '', 'Bo');"
    "INSERT INTO person VALUES('447700900125@s.flipchat.net', '+447700900125', '', '');"
    "INSERT INTO alias VALUES('998877665544@lid', '447700900124@s.flipchat.net');"
    "INSERT INTO chat(id, jid, at, unread) VALUES(1, '447700900123@s.flipchat.net', 1000, 2);"
    "INSERT INTO chat(id, jid, at) VALUES(2, '447700900125@s.flipchat.net', 2000);"
    "INSERT INTO chat(id, jid, grp, name, at, muted, unread, closed) VALUES(3, '1203630001@g.us', 1, 'Sunday', 3000, -1, 5, 1);"
    "INSERT INTO chat(id, jid, at, pinned, archived) VALUES(4, '447700900124@s.flipchat.net', 10, 1, 1);"
    "INSERT INTO message(id, chat, wid, sender, address, at, kind, state, text) VALUES"
    " (1, 1, 'A', '447700900123@s.flipchat.net', '', 990, 0, 0, 'Hello'), (2, 1, 'B', '', '', 995, 0, 4, 'Hi'),"
    " (4, 2, 'D', '', '', 2000, 0, 2, 'Later'), (5, 3, 'E', '447700900124@s.flipchat.net', '', 2900, 11, 0, 'added' || char(10) || '447700900123@s.flipchat.net' || char(10) || '447700900125@s.flipchat.net'),"
    " (6, 3, 'F', '447700900124@s.flipchat.net', '', 3000, 0, 0, 'Ask @998877665544 or @447700900123 or @12'), (7, 4, 'G', '', '', 10, 0, 2, 'Old');"
    "INSERT INTO message(id, chat, wid, sender, address, at, kind, state, text, quote, quote_sender, quote_kind, quote_text, starred) VALUES"
    " (3, 1, 'C', '447700900123@s.flipchat.net', '', 1000, 0, 0, 'Yes', 'B', '', 0, 'Hi', 1);"
    "INSERT INTO message(id, chat, wid, sender, address, at, kind, state, name, file, bytes) VALUES"
    " (8, 2, 'H', '447700900125@s.flipchat.net', '', 1900, 6, 0, '../.Plan/A.pdf', 2, 5);";

static void records(void)
{
    struct fc_message m;
    struct fc_chat c;
    sql(samples);
    mkdir(FC_FOLDER "/files", 0700);
    FILE *f = fopen(FC_FOLDER "/files/8", "w");
    assert(f && fputs("%PDF-", f) >= 0 && !fclose(f));
    start();
    fc_front(true, true, true);
    UNTIL(status().link == FC_LINKED && fc_chat_count(false, NULL) == 3);
    assert(fc_unread() == 1 && fc_chat_count(true, NULL) == 1);
    assert(fc_chats(false, NULL, 0, &c) && c.id == 3 && c.group && c.muted && c.closed && c.unread == 5 && !strcmp(c.who, "~Bo"));
    assert(!strcmp(c.last, "Ask @~Bo or @Ada or @12"));
    assert(fc_chats(false, NULL, 1, &c) && c.id == 2 && !strcmp(c.name, "+44 7700 900125") && c.state == FC_SENT && !*c.who);
    assert(fc_chats(false, NULL, 2, &c) && c.id == 1 && !strcmp(c.name, "Ada") && c.unread == 2 && c.when == 1000000);
    assert(fc_chats(true, NULL, 0, &c) && c.id == 4 && !strcmp(c.name, "~Bo"));
    assert(fc_message(3, 1, &m) && m.type == FC_NEWS && !strcmp(m.text, "~Bo added Ada, +44 7700 900125"));
    assert(fc_message_count(1) == 3 && fc_message_back(1, 1) == 2);
    m = newest(1);
    assert(!strcmp(m.text, "Yes") && !strcmp(m.from, "Ada") && !strcmp(m.quote, "Hi") && !strcmp(m.quote_from, "You") && m.starred);
    int64_t where;
    assert(fc_starred_count() == 1 && fc_starred(0, &where, &m) && where == 1 && m.id == 3);

    // A sender's name for a file stays inside the folder, and the file stays when it's deleted.
    char path[FC_PATH], said[6] = "";
    assert(!fc_file(1, path) && fc_file(8, path));
    assert(!strncmp(path, FC_LINKS "/", sizeof FC_LINKS) && !strchr(path + sizeof FC_LINKS, '/') && strstr(path, "A.pdf"));
    unlink(FC_FOLDER "/files/8");
    f = fopen(path, "r");
    assert(f && fgets(said, sizeof said, f) && !strcmp(said, "%PDF-") && !fclose(f));
}

static void writing(void)
{
    char draft[FC_TEXT];
    fc_front(true, true, true);
    fc_open(1);
    UNTIL(!chat(1).unread);
    fc_draft_save(1, "Perhaps");
    UNTIL(chat(1).draft);
    fc_draft(1, draft);
    assert(!strcmp(draft, "Perhaps"));
    fc_draft_save(1, "");
    fc_send(1, "Two\nlines", 3);
    UNTIL(newest(1).state == FC_SENDING);
    assert(!strcmp(newest(1).text, "Two\nlines") && !strcmp(newest(1).quote, "Yes") && !*newest(1).from && newest(1).id > 8);
    UNTIL(!chat(1).draft && chat(1).state == FC_SENDING);
    fc_star(3, false);
    fc_mark(3, FC_MUTE, false);
    fc_mark(2, FC_PIN, true);
    UNTIL(!fc_starred_count() && !chat(3).muted && chat(2).pinned);
    assert(fc_unread() == 1);
    fc_send_place(1, 51.5, -0.125);
    UNTIL(newest(1).type == FC_PLACE);
    double latitude, longitude;
    assert(fc_place(newest(1).id, &latitude, &longitude) && latitude == 51.5 && longitude == -0.125);
    fc_send_person(1, "Cy", "+447700900126");
    UNTIL(newest(1).type == FC_PERSON);
    char name[FC_NAME], number[FC_NUMBER];
    assert(fc_person(newest(1).id, name, number) && !strcmp(name, "Cy") && !strcmp(number, "+447700900126"));
    // Without FlipChat nobody knows whether a number is on it.
    fc_find("07700 900127");
    int64_t found;
    UNTIL(fc_found(&found) == FC_NO_ANSWER);
    fc_choose(FC_GROUPS, 0);
    pass();
    assert(!fc_choice(FC_GROUPS) && fc_choice(FC_STAY) == 1);
}

static void photo(const char *picture)
{
    int w = 0, h = 0;
    assert(!fc_pick("/nowhere") && fc_picked() == FC_NO_PHOTO);
    assert(fc_pick(service)); // Not a picture
    UNTIL(fc_picked() != FC_PICKING);
    assert(fc_picked() == FC_NO_PHOTO && fc_pick(picture));
    UNTIL(fc_picked() != FC_PICKING);
    assert(fc_picked() == FC_PICKED);
    struct fc_view view = { .message = FC_PICK, .width = 240, .height = 200, .zoom = 1, .x = 50, .y = 50 };
    fc_show(&view);
    const uint16_t *pixels = NULL;
    UNTIL((pixels = fc_shown(&w, &h)));
    assert(w <= 240 && h <= 200 && (w == 240 || h == 200));
    unsigned sum = 0;
    for (int i = 0; i < w*h; ++i) sum += pixels[i];
    assert(sum);
    fc_send_photo(1, "Look");
    fc_show(&(struct fc_view){0});
    UNTIL(newest(1).type == FC_PHOTO && newest(1).width);
    struct fc_message m = newest(1);
    static uint16_t small[FC_SMALL_W * FC_SMALL_H];
    assert(!strcmp(m.text, "Look") && m.file == FC_HERE && m.width <= FC_SMALL_W && m.height <= FC_SMALL_H);
    UNTIL(fc_small(m.id, small, FC_SMALL_W * FC_SMALL_H));
    char path[FC_PATH];
    assert(fc_file(m.id, path) && strstr(path, ".jpg") && !access(path, R_OK));
}

// The service dies, and what the owner does meanwhile isn't lost.
static void killed(void)
{
    int64_t look_at;
    stop(SIGKILL);
    UNTIL(status().link == FC_LINKED && status().online == FC_OFFLINE);
    assert(!fc_awake(&look_at) && !look_at);
    fc_send(2, "While it was away", 0);
    fc_star(1, true);
    start();
    UNTIL(fc_starred_count() == 1 && !strcmp(newest(2).text, "While it was away"));
    assert(newest(2).state == FC_SENDING && newest(1).type == FC_PHOTO);
    // It looks for a network, then lets the phone sleep and says when to try again.
    UNTIL(fc_awake(&look_at));
    fc_front(false, false, true);
}

int main(int argc, char **argv)
{
    if (argc != 3) return 2;
    service = argv[1];
    alarm(60);
    assert(!mkdir(FC_FOLDER, 0700));
    fc_start();
    assert(status().link == FC_UNLINKED && !fc_chat_count(false, NULL));
    fc_front(true, true, true); // Nobody is linked, so only looking at the tool calls the service.
    UNTIL(status().link == FC_ABSENT);
    start();
    UNTIL(status().link == FC_UNLINKED);
    fc_front(false, false, true);
    for (int i = 0; i < 10; ++i) pass();
    // It has nothing to do then and ends by itself.
    assert(waitpid(child, NULL, 0) == child);
    unlink(FC_SOCKET);
    records();
    writing();
    photo(argv[2]);
    killed();
    // Off this phone, and nothing stays.
    fc_unlink();
    fc_front(true, true, true);
    UNTIL(status().link == FC_UNLINKED && !fc_chat_count(false, NULL) && !fc_chat_count(true, NULL));
    assert(access(FC_FOLDER "/files/10", F_OK));
    fc_close();
    stop(SIGTERM);
    puts("FlipChat link: OK");
}
