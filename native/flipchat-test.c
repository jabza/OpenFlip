// The FlipChat screens over the made-up account of flipchat/fake.c. What the service
// does is tested by itself, and tests/flipchat-link.c joins both.
#include "test.h"
#include "app.h"
#include "device/fake.h"
#include "notices.h"
#include "phone/fake.h"
#include "platform.h"
#include "tools/flipchat.h"
#include "flipchat/fake.h"
#include <string.h>

static int64_t now;
static void keys(struct phone *s, const char *k)
{
    press(s, k, now);
    now = wait_ms(s, now + 400*(int64_t)strlen(k), 100);
}
static bool did(const char *what) { return !strncmp(fake_fc_last, what, strlen(what)); }
static void start(struct phone *s)
{
    os_leave_apps(s);
    s->page = HOME;
    CHECK(os_open(s, tool_find("flipchat"), now));
}
static void chat(struct phone *s, int id)
{
    char number[16];
    start(s);
    snprintf(number, sizeof number, "#%d", id);
    flipchat_app.show(number);
    os_draw(s, now);
}
static struct fc_message newest(int id)
{
    struct fc_message m = {0};
    CHECK(fc_message(id, 0, &m));
    return m;
}

static void linking(struct phone *s)
{
    struct fc_status is;
    fake_fc_link(FC_ABSENT, FC_FINE);
    start(s);
    frame(s, "flipchat-absent", now);
    fake_fc_link(FC_UNLINKED, FC_FINE);
    start(s);
    frame(s, "flipchat-welcome", now);
    for (int trouble = FC_LOGGED_OUT; trouble <= FC_NO_ROOM; ++trouble) {
        char name[32];
        fake_fc_link(FC_UNLINKED, (enum fc_trouble)trouble);
        snprintf(name, sizeof name, "flipchat-trouble-%d", trouble);
        frame(s, name, now);
    }
    // A square code, then eight letters instead. Leaving stops it.
    keys(s, "o");
    frame(s, "flipchat-asking", now);
    now = wait_ms(s, now, 2000);
    fc_status(&is);
    CHECK(is.link == FC_LINKING && *is.code);
    frame(s, "flipchat-code", now);
    keys(s, ">");
    fc_status(&is);
    CHECK(is.link == FC_UNLINKED);
    keys(s, "07700900811");
    frame(s, "flipchat-number", now);
    keys(s, "o");
    now = wait_ms(s, now, 2000);
    fc_status(&is);
    CHECK(!strcmp(is.typed, "FL1P2720") && !strcmp(is.number, "07700900811"));
    frame(s, "flipchat-typed", now);
    keys(s, "e");
    fc_status(&is);
    CHECK(s->page == HOME && is.link == FC_UNLINKED);
    fake_fc_start(now);
}

static void lists(struct phone *s)
{
    struct fc_chat c;
    start(s);
    frame(s, "flipchat", now);
    CHECK(fc_chats(false, NULL, 0, &c) && c.id == FAKE_WA_MUM && c.pinned && fc_unread() == 1);
    // A message moves its chat up. The choice stays with the chat that it was on.
    keys(s, "dd");
    fake_fc_text(FAKE_WA_SAM, NULL, "Tomorrow then");
    now = wait_ms(s, now, 100);
    frame(s, "flipchat-moved", now);
    CHECK(fc_chats(false, NULL, 1, &c) && c.id == FAKE_WA_SAM && fc_unread() == 2);
    keys(s, "o");
    frame(s, "flipchat-chat", now);
    CHECK(fc_unread() == 2); // Alex's chat was open already, so nothing of it was new
    keys(s, "buuuuo");       // Up over the first one: the settings
    frame(s, "flipchat-settings", now);
    CHECK(fc_choice(FC_STAY) == 1);
    keys(s, "o");
    CHECK(fc_choice(FC_STAY) == 2);
    frame(s, "flipchat-settings-open", now);
    keys(s, "o");
    CHECK(fc_choice(FC_STAY) == 0);
    frame(s, "flipchat-settings-always", now);
    keys(s, "odododo");
    CHECK(fc_choice(FC_STAY) == 1 && fc_choice(FC_LOAD) == 2 && !fc_choice(FC_RECEIPTS) && !fc_choice(FC_GROUPS));
    frame(s, "flipchat-settings-end", now);
    keys(s, "do");
    frame(s, "flipchat-tidy", now);
    keys(s, "bdo");
    frame(s, "flipchat-unlink", now);
    keys(s, "bb");
    keys(s, "uo");
    frame(s, "flipchat-stars", now);
    CHECK(fc_starred_count() == 1);
    keys(s, "o");
    frame(s, "flipchat-star", now);
    keys(s, "buo");
    frame(s, "flipchat-archive", now);
    keys(s, "b");
    for (int i = 0; i < 3; ++i) {
        static const char *const names[] = { "flipchat-offline", "flipchat-connecting", "flipchat" };
        fake_fc_online((enum fc_online)i);
        frame(s, names[i], now);
    }
}

static void writing(struct phone *s)
{
    struct fc_message m;
    char draft[FC_TEXT];
    chat(s, FAKE_WA_ALEX);
    // A digit begins to write, and leaving keeps the draft.
    keys(s, "2");
    frame(s, "flipchat-write", now);
    keys(s, "e");
    fc_draft(FAKE_WA_ALEX, draft);
    CHECK(*draft && s->page == HOME);
    frame(s, "home", now);
    chat(s, FAKE_WA_ALEX);
    keys(s, "o");
    keys(s, "o");
    m = newest(FAKE_WA_ALEX);
    CHECK(!strcmp(m.text, draft) && !*m.from && m.state == FC_SENDING);
    fc_draft(FAKE_WA_ALEX, draft);
    CHECK(!*draft);
    // It can be changed for a while. The other one writes and answers.
    keys(s, "u>");
    frame(s, "flipchat-options", now);
    now = wait_ms(s, now, 2000);
    keys(s, "b");
    frame(s, "flipchat-typing", now);
    now = wait_ms(s, now, 4000);
    m = newest(FAKE_WA_ALEX);
    CHECK(!strncmp(m.text, "Sounds good", 11));
    frame(s, "flipchat-answer", now);
    keys(s, ">dddo"); // Reply, Forward, Keep with a star, Edit
    frame(s, "flipchat-edit", now);
    now = wait_ms(s, now, 2000);
    keys(s, "2o");
    CHECK(did("edit ") && fc_message(FAKE_WA_ALEX, 1, &m) && m.edited);
    frame(s, "flipchat-edited", now);
    // Reply to what was chosen, and a reaction by its digit
    keys(s, "o");
    frame(s, "flipchat-reply", now);
    keys(s, "b<");
    frame(s, "flipchat-react", now);
    keys(s, "2");
    CHECK(did("react \u2764"));
    keys(s, "<*");
    frame(s, "flipchat-react-more", now);
    keys(s, "o");
    CHECK(did("react ") && !did("react \u2764"));
    // Deleting asks first.
    keys(s, ">uuo");
    frame(s, "flipchat-delete", now);
    keys(s, "o");
    CHECK(did("delete 1") && fc_message(FAKE_WA_ALEX, 1, &m) && m.type == FC_DELETED);
    frame(s, "flipchat-deleted", now);
    // A message that can't go says so, and OK tries again.
    fake_fc_online(FC_OFFLINE);
    chat(s, FAKE_WA_JAMIE);
    keys(s, "o");
    keys(s, "o");
    frame(s, "flipchat-empty", now);
    now = wait_ms(s, now, 4000);
    fake_fc_online(FC_ONLINE);
}

static void kinds(struct phone *s)
{
    struct fc_audio a;
    struct fc_poll poll;
    struct fc_message m;
    chat(s, FAKE_WA_MUM);
    keys(s, "uuu"); // A photo that isn't here yet
    CHECK(chat_chosen(&m) && m.type == FC_PHOTO && m.file == FC_NOT_HERE);
    frame(s, "flipchat-load", now);
    keys(s, "o");
    CHECK(chat_chosen(&m) && m.file == FC_COMING);
    frame(s, "flipchat-loading", now);
    now = wait_ms(s, now, 4000);
    CHECK(chat_chosen(&m) && m.file == FC_HERE);
    keys(s, "o");
    frame(s, "flipchat-photo", now);
    keys(s, "orrd");
    frame(s, "flipchat-photo-closer", now);
    keys(s, "b");

    chat(s, FAKE_WA_FOOTBALL);
    frame(s, "flipchat-group", now);
    while (chat_chosen(&m) ? m.type != FC_VIDEO : true) keys(s, "u");
    keys(s, "o");
    CHECK(flipchat_film());
    frame(s, "flipchat-film", now);
    fc_audio(&a);
    int ms = a.ms;
    keys(s, "r");
    fc_audio(&a);
    CHECK(a.ms > ms + 5000);
    keys(s, ">");
    frame(s, "flipchat-film-turned", now);
    keys(s, "o");
    CHECK(!flipchat_film());
    keys(s, "bb");

    chat(s, FAKE_WA_FLAT);
    while (chat_chosen(&m) ? m.type != FC_POLL : true) keys(s, "u");
    frame(s, "flipchat-poll", now);
    keys(s, "o");
    frame(s, "flipchat-vote", now);
    keys(s, "o");
    CHECK(fc_poll(m.id, &poll) && poll.option[0].mine && !poll.option[1].mine);
    frame(s, "flipchat-voted", now);

    // A voice message of one's own: dropped, heard again, sent
    chat(s, FAKE_WA_RILEY);
    keys(s, "<");
    frame(s, "flipchat-record", now);
    keys(s, "b");
    CHECK(did("drop"));
    keys(s, "<");
    now = wait_ms(s, now, 3000);
    keys(s, "o");
    fc_audio(&a);
    CHECK(a.recorded && a.length >= 3000);
    frame(s, "flipchat-recorded", now);
    keys(s, "o");
    CHECK(newest(FAKE_WA_RILEY).type == FC_VOICE);
    keys(s, "uuo");
    frame(s, "flipchat-voice", now);
    fc_audio(&a);
    CHECK(a.message && !a.paused);
    keys(s, "e"); // Nothing plays on after the End key
    fc_audio(&a);
    CHECK(!a.message);

    // A document opens in the Tool for it and comes back here.
    chat(s, FAKE_WA_ALEX);
    while (chat_chosen(&m) ? m.type != FC_FILE : true) keys(s, "u");
    keys(s, "o");
    now = wait_ms(s, now, 4000);
    frame(s, "flipchat-file", now);
    while (chat_chosen(&m) ? m.type != FC_PLACE : true) keys(s, "d");
    frame(s, "flipchat-place", now);
}

static void sending(struct phone *s)
{
    struct fc_message m;
    // Options on the field are about the chat.
    chat(s, FAKE_WA_JAMIE);
    keys(s, ">");
    frame(s, "flipchat-chat-options", now);
    if (media_test) { // The Gallery's pictures are made up
        keys(s, "do"); // Send a photo
        now = wait_ms(s, now, 100);
        frame(s, "flipchat-pick", now);
        keys(s, "o");
        now = wait_ms(s, now, 500);
        frame(s, "flipchat-caption", now);
        keys(s, "4");
        frame(s, "flipchat-caption-letter", now);
        keys(s, "o");
        m = newest(FAKE_WA_JAMIE);
        CHECK(did("photo G") && m.type == FC_PHOTO && !strcmp(m.text, "G"));
        frame(s, "flipchat-photo-sent", now);
    } else keys(s, "b");

    keys(s, ">ddo");
    frame(s, "flipchat-where", now);
    if (fake_device_place) {
        struct device_position here = { .latitude = 53.4794, .longitude = -2.2453, .accuracy = 12, .time = wall_clock(now)/1000 };
        fake_device_place(&here);
        now = wait_ms(s, now, 1000);
        frame(s, "flipchat-here", now);
        keys(s, "o");
        fake_device_place(NULL);
        CHECK(did("place 53.479 -2.245") && newest(FAKE_WA_JAMIE).type == FC_PLACE);
    } else keys(s, "b");
    keys(s, ">dddo");
    frame(s, "flipchat-person", now);
    keys(s, "o");
    CHECK(newest(FAKE_WA_JAMIE).type == FC_PERSON);
    frame(s, "flipchat-person-sent", now);

    // Forwarding goes to the other chat.
    keys(s, "u>do");
    frame(s, "flipchat-forward", now);
    keys(s, "o");
    CHECK(did("forward "));

    // By number: one that isn't on FlipChat gets a text instead.
    start(s);
    keys(s, ">");
    frame(s, "flipchat-new", now);
    keys(s, "07700900000o");
    frame(s, "flipchat-searching", now);
    now = wait_ms(s, now, 3000);
    frame(s, "flipchat-not-there", now);
    keys(s, "b>");
    keys(s, "07700900142o");
    now = wait_ms(s, now, 3000);
    frame(s, "flipchat-found", now);
}

static void about(struct phone *s)
{
    struct fc_chat c;
    struct fc_info info;
    chat(s, FAKE_WA_ALEX);
    keys(s, ">ddddo");
    frame(s, "flipchat-info", now);
    keys(s, "o");
    CHECK(fc_info(FAKE_WA_ALEX, &info) && info.vanish == 86400);
    keys(s, "ooo");
    CHECK(fc_info(FAKE_WA_ALEX, &info) && !info.vanish);
    keys(s, "do");
    frame(s, "flipchat-block", now);
    keys(s, "o");
    CHECK(fc_info(FAKE_WA_ALEX, &info) && info.blocked);
    frame(s, "flipchat-blocked", now);
    keys(s, "o");
    CHECK(fc_info(FAKE_WA_ALEX, &info) && !info.blocked);
    keys(s, "b>dddddo>");
    CHECK(fc_chat(FAKE_WA_ALEX, &c) && c.muted);
    frame(s, "flipchat-muted", now);
    keys(s, "dddddo>");
    CHECK(fc_chat(FAKE_WA_ALEX, &c) && !c.muted);
    keys(s, "uo");
    frame(s, "flipchat-clear", now);
    keys(s, "bb");

    chat(s, FAKE_WA_FOOTBALL);
    keys(s, ">dddo");
    frame(s, "flipchat-people", now);
    keys(s, ">");
    frame(s, "flipchat-leave", now);
    keys(s, "ob");
    CHECK(fc_chat(FAKE_WA_FOOTBALL, &c) && c.closed);
    frame(s, "flipchat-left", now);
}

// What arrives elsewhere is announced, and nothing tells of the chat in front.
static void arriving(struct phone *s)
{
    os_leave_apps(s);
    s->page = HOME;
    now = wait_ms(s, now, 8000);
    int before = fc_unread();
    CHECK(notices_due(now) == APP_IDLE);
    fake_fc_text(FAKE_WA_ALEX, NULL, "Are you there?");
    now = wait_ms(s, now, 100);
    frame(s, "flipchat-banner", now);
    CHECK(fc_unread() == before + 1 && notices_due(now) != APP_IDLE && notices_news());
    now = wait_ms(s, now, 8000);
    chat(s, FAKE_WA_ALEX);
    now = wait_ms(s, now, 100);
    CHECK(fc_unread() == before);
    frame(s, "flipchat-read", now);
    fake_fc_text(FAKE_WA_ALEX, NULL, "Good");
    now = wait_ms(s, now, 100);
    frame(s, "flipchat-read-more", now);
    CHECK(fc_unread() == before && notices_due(now) == APP_IDLE);
    fake_fc_ring(FAKE_WA_SAM);
    now = wait_ms(s, now, 100);
    frame(s, "flipchat-rings", now);
    CHECK(notices_due(now) != APP_IDLE);
    now = wait_ms(s, now, 8000);
    // The other phone took this one off its list. The chats are gone at once.
    fake_fc_link(FC_UNLINKED, FC_LOGGED_OUT);
    now = wait_ms(s, now, 100);
    frame(s, "flipchat-lost", now);
    fake_fc_start(now);
    os_leave_apps(s);
    s->page = HOME;
}

void flipchat_test(void)
{
    struct phone s = { .page = HOME };
    now = 85000000;
    fake_fc_start(now);
    linking(&s);
    lists(&s);
    writing(&s);
    kinds(&s);
    sending(&s);
    about(&s);
    arriving(&s);
}
