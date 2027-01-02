// The shell's side of Messages together with the real service, which has no account and
// no network here. The records are made up. Nothing is sent to anybody.
//
// docs/messages.md says how to run it: talk-link OPENFLIP-TALK PICTURE.jpg
#define _GNU_SOURCE
#include "talk/net.h"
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
    execl(service, service, TALK_FOLDER, TALK_SOCKET, (char *)NULL);
    _exit(127);
}
static void stop(int how) { kill(child, how); assert(waitpid(child, NULL, 0) == child); unlink(TALK_SOCKET); }

static bool pass(void)
{
    struct pollfd p;
    int wait = talk_wait(&p, 100, ms());
    poll(&p, 1, wait > 100 ? 100 : wait);
    return net_update(ms());
}
// Goes on until it's true, as the shell's loop would.
#define UNTIL(what) do { int64_t end_ = ms() + 8000; while (!(what)) { assert(ms() < end_ || !#what); pass(); } } while (0)

static void sql(const char *what)
{
    sqlite3 *db;
    char *why = NULL;
    assert(!sqlite3_open(TALK_FOLDER "/chats.db", &db));
    if (sqlite3_exec(db, what, NULL, NULL, &why)) { fprintf(stderr, "%s\n", why); abort(); }
    sqlite3_close(db);
}

static struct talk_status status(void) { struct talk_status s; talk_status(&s); return s; }
static struct talk_account account(enum talk_net net) { struct talk_account a; talk_account(net, &a); return a; }
static struct talk_message newest(int64_t chat) { static struct talk_message m; assert(net_message(chat, 0, &m)); return m; }
static struct talk_chat chat(int64_t id) { struct talk_chat c = {0}; net_chat(id, &c); return c; }
static int listed(void) { int n; net_chats(&n); return n; }
static struct talk_chat in_list(int64_t id)
{
    int n;
    const struct talk_chat *c = net_chats(&n);
    for (int i = 0; i < n; ++i) if (c[i].id == id) return c[i];
    return (struct talk_chat){0};
}

// 1 Ada and 2 a number by Signal, 3 a group and 4 Bo by Telegram, 5 a chat that was
// deleted, 6 a channel, 7 the chat with oneself, 8 one that was only found yet.
static const char samples[] =
    "INSERT INTO choice VALUES(100, 1), (101, 1);"
    "INSERT INTO person(id, key, number, name) VALUES(11, 's:ada', '+447700900123', 'Ada L'), (12, 't:12', '', 'Bo'), (13, 's:13', '+447700900125', ''),"
    " (14, 't:1', '', 'Saved messages'), (15, 't:15', '', ''), (16, 's:16', '+447700900126', 'Cy');"
    "INSERT INTO alias VALUES('s:+447700900123', 's:ada');"
    "INSERT INTO chat(id, key, net, at, unread, callable, safety) VALUES(1, 's:ada', 0, 1000, 2, 1, '123456');"
    "INSERT INTO chat(id, key, net, at) VALUES(2, 's:13', 0, 2000);"
    "INSERT INTO chat(id, key, net, grp, name, at, muted, unread, closed, older, admin, may_add, people, about, vanish) VALUES(3, 't:-3', 1, 1, 'Sunday', 3000, -1, 5, 1, 1, 1, 1, 40, 'Football', 3600);"
    "INSERT INTO chat(id, key, net, at, pinned, archived) VALUES(4, 't:12', 1, 10, 1, 1);"
    "INSERT INTO chat(id, key, net, at, gone) VALUES(5, 't:15', 1, 10, 1);"
    "INSERT INTO chat(id, key, net, grp, name, at, unread) VALUES(6, 't:-6', 1, 1, 'Trains', 50, -1);"
    "INSERT INTO chat(id, key, net, at) VALUES(7, 't:1', 1, 40), (8, 's:16', 0, 0);"
    "INSERT INTO member VALUES(3, '', 1), (3, 't:12', 0), (3, 't:15', 1);"
    "INSERT INTO message(id, chat, wid, sender, rank, at, kind, state, text) VALUES"
    " (1, 1, 'A', 's:ada', 1, 990, 0, 0, 'Hello'), (2, 1, 'B', '', 2, 995, 0, 4, 'Hi'), (4, 2, 'D', '', 1, 2000, 0, 2, 'Later'),"
    " (5, 3, '5', 't:12', 5, 2900, 12, 0, 'added' || char(10) || 't:15' || char(10) || 'me'), (6, 3, '6', 't:12', 6, 3000, 0, 0, 'Who comes?'), (7, 4, '7', '', 1, 10, 0, 2, 'Old'),"
    " (9, 5, '9', 't:15', 1, 10, 0, 0, 'Gone'), (10, 6, '10', 't:-6', 1, 50, 0, 0, 'Late today'), (11, 7, '11', '', 1, 40, 0, 2, 'Milk'),"
    " (12, 3, '4', 't:12', 4, 2950, 12, 0, 'vanish' || char(10) || '3600'), (13, 3, '3', '', 3, 2800, 12, 0, 'named' || char(10) || 'Sunday'), (14, 3, '2', 't:12', 2, 2700, 12, 0, 'joined' || char(10) || 't:12'),"
    " (15, 3, '1', 't:12', 1, 2600, 12, 0, 'quite-new' || char(10) || '1');"
    "INSERT INTO message(id, chat, wid, sender, rank, at, kind, state, text, quote, quote_sender, quote_kind, quote_text, starred) VALUES"
    " (3, 1, 'C', 's:ada', 3, 1000, 0, 0, 'Yes', 'B', '', 0, 'Hi', 1);"
    "INSERT INTO message(id, chat, wid, sender, rank, at, kind, state, name, file, bytes) VALUES (8, 2, 'H', 's:13', 0, 1900, 6, 0, '../.Plan/A.pdf', 2, 5);"
    "INSERT INTO reaction VALUES(6, '+1', '👍', 3, 1), (6, '', '😀', 1, 2);"
    "INSERT INTO message(id, chat, wid, sender, rank, at, kind, state, text, many) VALUES(16, 4, '16', 't:12', 0, 9, 9, 0, 'Lunch?', 1);"
    "INSERT INTO answer VALUES(16, 0, 'Soup', 4, 0), (16, 1, 'Salad', 1, 1);"
    // Three of them are from long ago, and the network has those between.
    "UPDATE chat SET window = 2 WHERE id = 3;";

static void news(int back, const char *should)
{
    struct talk_message m;
    assert(net_message(3, back, &m));
    if (m.type == TALK_NEWS && !strcmp(m.text, should)) return;
    fprintf(stderr, "\"%s\", not \"%s\"\n", m.text, should);
    abort();
}

static void records(void)
{
    struct talk_message m;
    struct talk_chat c;
    sql(samples);
    mkdir(TALK_FOLDER "/files", 0700);
    FILE *f = fopen(TALK_FOLDER "/files/8", "w");
    assert(f && fputs("%PDF-", f) >= 0 && !fclose(f));
    start();
    talk_front(true, true, true);
    UNTIL(status().accounts == 2 && listed() == 6);
    assert(net_unread() == 2 && status().there && status().loading < 0);
    c = in_list(3);
    assert(c.net == TALK_TELEGRAM && c.group && c.muted && c.closed && c.unread == 5 && !strcmp(c.who, "Bo") && !strcmp(c.last, "Who comes?"));
    c = in_list(2);
    assert(c.net == TALK_SIGNAL && !strcmp(c.name, "+44 7700 900125") && c.state == TALK_SENT && !*c.who && !c.callable);
    c = in_list(1);
    assert(!strcmp(c.name, "Ada") && c.unread == 2 && c.when == 1000000 && c.callable);
    c = in_list(4);
    assert(c.archived && c.pinned && !strcmp(c.name, "Bo"));
    c = in_list(6);
    assert(c.unread == 1 && !strcmp(c.who, "Trains"));
    assert(!strcmp(in_list(7).name, "Saved messages") && !in_list(5).id);
    assert(net_chat(8, &c) && !strcmp(c.name, "Cy") && !*c.last && !net_chat(99, &c));

    news(1, "Bo added Somebody, you");
    news(2, "New messages disappear after an hour");
    news(3, "You changed the name to Sunday");
    news(4, "Bo joined");
    assert(!net_message(3, 5, &m));
    sql("UPDATE chat SET window = 0 WHERE id = 3");
    news(5, "Something that this phone can't show");
    assert(net_message_count(1) == 3 && net_message_back(1, 1) == 2 && net_message_back(1, 4) == -1);
    m = newest(1);
    assert(!strcmp(m.text, "Yes") && !strcmp(m.from, "Ada") && !strcmp(m.quote, "Hi") && !strcmp(m.quote_from, "You") && m.starred);
    m = newest(3);
    assert(m.reacted == 4 && !strcmp(m.reactions, "👍😀"));
    int64_t where;
    assert(net_starred_count() == 1 && net_starred(0, &where, &m) && where == 1 && m.id == 3);
    struct talk_poll p;
    assert(talk_poll(16, &p) && p.many && p.count == 2 && p.option[0].votes == 4 && p.option[1].mine && !strcmp(p.option[1].text, "Salad"));

    struct talk_info info;
    struct talk_member who;
    assert(talk_info(3, &info) && info.members == 40 && info.admin && info.may_add && !info.may_name && info.vanish == 3600 && !strcmp(info.about, "Football"));
    assert(talk_members(3, 0, &who) && who.admin && who.id == 15 && !strcmp(who.name, "Somebody") && talk_members(3, 1, &who) && !strcmp(who.name, "Bo"));
    assert(talk_members(3, 2, &who) && who.me && who.admin && !talk_members(3, 3, &who));
    assert(talk_info(1, &info) && !strcmp(info.safety, "123456"));

    // A sender's name for a file stays inside the folder, and the file stays when it's deleted.
    char path[TALK_PATH], said[6] = "";
    assert(!talk_file(1, path) && talk_file(8, path));
    assert(!strncmp(path, TALK_LINKS "/", sizeof TALK_LINKS) && !strchr(path + sizeof TALK_LINKS, '/') && strstr(path, "A.pdf"));
    unlink(TALK_FOLDER "/files/8");
    f = fopen(path, "r");
    assert(f && fgets(said, sizeof said, f) && !strcmp(said, "%PDF-") && !fclose(f));
}

static void writing(void)
{
    char draft[TALK_TEXT];
    net_open(1);
    UNTIL(!chat(1).unread);
    net_draft_save(1, "Perhaps");
    net_draft(1, draft);
    assert(!strcmp(draft, "Perhaps"));
    UNTIL(chat(1).draft);
    assert(!strcmp(in_list(1).last, "Perhaps"));
    net_draft_save(8, "Hi Cy"); // Not in the list until something was written
    UNTIL(in_list(8).draft);
    net_draft_save(8, "");
    UNTIL(!in_list(8).id);
    net_draft_save(1, "");
    net_send(1, "Two\nlines", 3);
    UNTIL(newest(1).state == TALK_SENDING);
    assert(!strcmp(newest(1).text, "Two\nlines") && !strcmp(newest(1).quote, "Yes") && !*newest(1).from && newest(1).id > 16);
    UNTIL(!chat(1).draft && chat(1).state == TALK_SENDING);
    net_star(3, false);
    net_mark(3, TALK_MUTE, false);
    net_mark(2, TALK_PIN, true);
    UNTIL(!net_starred_count() && !chat(3).muted && chat(2).pinned);
    assert(net_unread() == 2);
    net_send_place(4, 51.5, -0.125);
    UNTIL(newest(4).type == TALK_PLACE);
    double latitude, longitude;
    assert(talk_place(newest(4).id, &latitude, &longitude) && latitude == 51.5 && longitude == -0.125);
    net_send_person(4, "Cy", "+447700900126");
    UNTIL(newest(4).type == TALK_PERSON);
    char name[TALK_NAME], number[TALK_NUMBER];
    assert(talk_person(newest(4).id, name, number) && !strcmp(name, "Cy") && !strcmp(number, "+447700900126"));
    net_forward(1, 4);
    UNTIL(newest(4).forwarded && !strcmp(newest(4).text, "Hello"));
    net_delete(newest(4).id, false);
    UNTIL(newest(4).type == TALK_PERSON);
    talk_react(6, "😀");
    talk_vote(16, 1);

    // Somebody with a chat is found at once, and nobody knows about the others without a network.
    int64_t found[TALK_NETS];
    net_find("07700 900123");
    UNTIL(net_found(found) == TALK_FOUND);
    assert(found[TALK_SIGNAL] == 1 && !found[TALK_TELEGRAM]);
    net_find("07700 900127");
    enum talk_search how;
    UNTIL((how = net_found(found)) != TALK_ASKING);
    assert(how == TALK_NO_ANSWER && net_found(found) == TALK_IDLE);
    net_group(TALK_SIGNAL, "Club", (const char *const[]){ "07700 900123", "+447700900127" }, 2);
    UNTIL(net_found(found) == TALK_NO_ANSWER);
    net_clear(7);
    UNTIL(!in_list(7).id);
    talk_choose(TALK_GROUPS, 0);
    pass();
    assert(!talk_choice(TALK_GROUPS) && talk_choice(TALK_STAY) == 0);
}

static void photo(const char *picture)
{
    int w = 0, h = 0;
    bool film;
    assert(!talk_pick("/nowhere") && talk_picked(&film) == TALK_NO_PHOTO);
    assert(talk_pick(service)); // Not a picture
    UNTIL(talk_picked(&film) != TALK_PICKING);
    assert(talk_picked(&film) == TALK_NO_PHOTO && talk_pick(picture));
    UNTIL(talk_picked(&film) != TALK_PICKING);
    assert(talk_picked(&film) == TALK_PICKED && !film);
    struct talk_view view = { .message = TALK_PICK, .width = 240, .height = 200, .zoom = 1, .x = 50, .y = 50 };
    talk_show(&view);
    const uint16_t *pixels = NULL;
    UNTIL((pixels = talk_shown(&w, &h)));
    assert(w <= 240 && h <= 200 && (w == 240 || h == 200));
    unsigned sum = 0;
    for (int i = 0; i < w*h; ++i) sum += pixels[i];
    assert(sum);
    talk_send_picked(1, "Look", 3);
    talk_show(&(struct talk_view){0});
    UNTIL(newest(1).type == TALK_PHOTO && newest(1).width);
    struct talk_message m = newest(1);
    static uint16_t small[TALK_SMALL_W * TALK_SMALL_H];
    assert(!strcmp(m.text, "Look") && !strcmp(m.quote, "Yes") && m.file == TALK_HERE && m.width <= TALK_SMALL_W && m.height <= TALK_SMALL_H);
    UNTIL(talk_small(m.id, small, TALK_SMALL_W * TALK_SMALL_H));
    char path[TALK_PATH];
    assert(talk_file(m.id, path) && strstr(path, ".jpg") && !access(path, R_OK));
}

// The service dies, and what the owner does meanwhile isn't lost.
static void killed(void)
{
    int64_t look_at;
    stop(SIGKILL);
    UNTIL(!status().there);
    assert(account(TALK_SIGNAL).link == TALK_ABSENT && status().accounts == 2 && status().online == TALK_OFFLINE);
    assert(!talk_awake(&look_at) && !look_at);
    net_send(2, "While it was away", 0);
    net_star(1, true);
    start();
    UNTIL(net_starred_count() == 1 && !strcmp(newest(2).text, "While it was away"));
    assert(newest(2).state == TALK_SENDING && newest(1).type == TALK_PHOTO);
    // It looks for a network, then lets the phone sleep and says when to try again.
    UNTIL(talk_awake(&look_at));
}

int main(int argc, char **argv)
{
    if (argc != 3) return 2;
    service = argv[1];
    alarm(60);
    assert(!mkdir(TALK_FOLDER, 0700));
    talk_start();
    assert(account(TALK_SIGNAL).link == TALK_OUT && !listed());
    talk_front(true, true, true); // There's no account, so only looking at the tool calls the service.
    UNTIL(account(TALK_TELEGRAM).link == TALK_ABSENT && !status().there);
    start();
    UNTIL(account(TALK_TELEGRAM).link == TALK_OUT && status().there);
    talk_join(TALK_TELEGRAM, "12");
    assert(account(TALK_TELEGRAM).link == TALK_JOINING);
    UNTIL(account(TALK_TELEGRAM).link == TALK_OUT && account(TALK_TELEGRAM).trouble == TALK_WRONG);
    talk_front(false, false, true);
    for (int i = 0; i < 10; ++i) pass();
    // It has nothing to do then and ends by itself.
    assert(waitpid(child, NULL, 0) == child);
    unlink(TALK_SOCKET);
    records();
    writing();
    photo(argv[2]);
    killed();
    // One account goes, and the other one stays.
    talk_sign_out(TALK_SIGNAL);
    UNTIL(account(TALK_SIGNAL).link == TALK_OUT && !in_list(1).id);
    assert(status().accounts == 1 && in_list(4).id && !net_starred_count());
    talk_sign_out(TALK_TELEGRAM);
    UNTIL(!status().accounts && !listed());
    assert(access(TALK_FOLDER "/files/20", F_OK));
    talk_close();
    stop(SIGTERM);
    puts("Messages link: OK");
}
