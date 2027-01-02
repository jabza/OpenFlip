// The FlipChat screens over the made-up account of flipchat/fake.c. What the service
// does is tested by itself, and tests/flipchat-link.c brings both together.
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

static struct fc_account account(enum fc_net net)
{
    struct fc_account a;
    fc_account(net, &a);
    return a;
}

static void joining(struct phone *s)
{
    fake_fc_all(FC_ABSENT, FC_FINE);
    start(s);
    frame(s, "flipchat-absent", now);
    fake_fc_all(FC_OUT, FC_FINE);
    start(s);
    frame(s, "flipchat-welcome", now);
    // Signal: a number, a puzzle in the Browser, and a code that fills itself in
    keys(s, "o07700900811");
    frame(s, "flipchat-number", now);
    for (int trouble = FC_ENDED; trouble <= FC_NOT_BUILT; ++trouble) {
        char name[32];
        fake_fc_link(FC_SIGNAL, FC_OUT, (enum fc_trouble)trouble);
        snprintf(name, sizeof name, "flipchat-trouble-%d", trouble);
        frame(s, name, now);
    }
    keys(s, "o");
    CHECK(did("join 0 07700900811") && account(FC_SIGNAL).link == FC_JOINING);
    frame(s, "flipchat-busy", now);
    now = wait_ms(s, now, 2000);
    CHECK(account(FC_SIGNAL).step == FC_HUMAN);
    frame(s, "flipchat-puzzle", now);
    flipchat_app.show("signalcaptcha://signal-hcaptcha.short.registration.P1");
    CHECK(did("answer 0 1 signalcaptcha:"));
    now = wait_ms(s, now, 2000);
    frame(s, "flipchat-code", now);
    now = wait_ms(s, now, 1000);
    // Leaving the page doesn't stop it, since the owner may have to look elsewhere.
    keys(s, "e");
    start(s);
    frame(s, "flipchat-code-again", now);
    now = wait_ms(s, now, 9000);
    CHECK(account(FC_SIGNAL).link == FC_IN);
    frame(s, "flipchat", now);

    // Telegram from the settings: a code that may be wrong, another way, and a password
    fake_fc_link(FC_TELEGRAM, FC_OUT, FC_FINE);
    start(s);
    frame(s, "flipchat-one", now);
    keys(s, "uodo");
    frame(s, "flipchat-telegram", now);
    keys(s, "b");
    frame(s, "flipchat-settings-out", now);
    keys(s, "o07700900811o");
    now = wait_ms(s, now, 2000);
    CHECK(account(FC_TELEGRAM).way == FC_BY_APP);
    frame(s, "flipchat-telegram-code", now);
    keys(s, "00000o");
    CHECK(account(FC_TELEGRAM).trouble == FC_WRONG);
    frame(s, "flipchat-telegram-wrong", now);
    keys(s, "bbbbb");
    now = wait_ms(s, now, 50000);
    frame(s, "flipchat-telegram-wait", now);
    keys(s, ">");
    CHECK(account(FC_TELEGRAM).way == FC_BY_TEXT);
    frame(s, "flipchat-telegram-text", now);
    keys(s, "27201o");
    now = wait_ms(s, now, 2000);
    CHECK(account(FC_TELEGRAM).step == FC_PASSWORD);
    frame(s, "flipchat-password", now);
    keys(s, "2o");
    now = wait_ms(s, now, 2000);
    CHECK(account(FC_TELEGRAM).link == FC_IN);
    static const char *const steps[] = { "pin", "name" };
    for (int i = 0; i < 2; ++i) {
        char name[32];
        fake_fc_all(FC_OUT, FC_FINE);
        fake_fc_word(steps[i]);
        start(s);
        snprintf(name, sizeof name, "flipchat-%s", steps[i]);
        frame(s, name, now);
        keys(s, "bb");
        CHECK(account(FC_SIGNAL).link == FC_OUT);
    }
    fake_fc_start(now);
}

static void lists(struct phone *s)
{
    struct fc_chat c;
    start(s);
    frame(s, "flipchat", now);
    CHECK(fc_chats(false, NULL, 0, &c) && c.id == FAKE_FC_MUM && c.pinned && fc_unread() == 1);
    // A message moves its chat up. The choice stays with the chat that it was on.
    keys(s, "dd");
    fake_fc_text(FAKE_FC_SAM, NULL, "Tomorrow then");
    now = wait_ms(s, now, 100);
    frame(s, "flipchat-moved", now);
    CHECK(fc_chats(false, NULL, 1, &c) && c.id == FAKE_FC_SAM && fc_unread() == 2);
    keys(s, "o");
    frame(s, "flipchat-chat", now);
    CHECK(fc_unread() == 2); // Alex's chat was open already, so nothing of it was new
    keys(s, "buuuuo");       // Up over the first one: the settings
    frame(s, "flipchat-settings", now);
    CHECK(fc_choice(FC_STAY) == 1);
    keys(s, "ddo");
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
    frame(s, "flipchat-sign-out", now);
    keys(s, "bdo");
    frame(s, "flipchat-sign-out-telegram", now);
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
    chat(s, FAKE_FC_ALEX);
    // A digit begins to write, and leaving keeps the draft.
    keys(s, "2");
    frame(s, "flipchat-write", now);
    keys(s, "e");
    fc_draft(FAKE_FC_ALEX, draft);
    CHECK(*draft && s->page == HOME);
    frame(s, "home", now);
    chat(s, FAKE_FC_ALEX);
    keys(s, "o");
    keys(s, "o");
    m = newest(FAKE_FC_ALEX);
    CHECK(!strcmp(m.text, draft) && !*m.from && m.state == FC_SENDING);
    fc_draft(FAKE_FC_ALEX, draft);
    CHECK(!*draft);
    // It can be changed for a while. The other one writes and answers.
    keys(s, "u>");
    frame(s, "flipchat-options", now);
    now = wait_ms(s, now, 2000);
    keys(s, "b");
    frame(s, "flipchat-typing", now);
    now = wait_ms(s, now, 4000);
    m = newest(FAKE_FC_ALEX);
    CHECK(!strncmp(m.text, "Sounds good", 11));
    frame(s, "flipchat-answer", now);
    keys(s, ">dddo"); // Reply, Forward, Keep with a star, Edit
    frame(s, "flipchat-edit", now);
    now = wait_ms(s, now, 2000);
    keys(s, "2o");
    CHECK(did("edit ") && fc_message(FAKE_FC_ALEX, 1, &m) && m.edited);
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
    CHECK(did("delete 1") && fc_message(FAKE_FC_ALEX, 1, &m) && m.type == FC_DELETED);
    frame(s, "flipchat-deleted", now);
    // A message that can't go says so, and OK tries again.
    fake_fc_online(FC_OFFLINE);
    chat(s, FAKE_FC_JAMIE);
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
    chat(s, FAKE_FC_MUM);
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

    chat(s, FAKE_FC_FOOTBALL);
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

    chat(s, FAKE_FC_FLAT);
    while (chat_chosen(&m) ? m.type != FC_POLL : true) keys(s, "u");
    frame(s, "flipchat-poll", now);
    keys(s, "o");
    frame(s, "flipchat-vote", now);
    keys(s, "o");
    CHECK(fc_poll(m.id, &poll) && poll.option[0].mine && !poll.option[1].mine);
    frame(s, "flipchat-voted", now);

    // A voice message of one's own: dropped, heard again, sent
    chat(s, FAKE_FC_RILEY);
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
    CHECK(newest(FAKE_FC_RILEY).type == FC_VOICE);
    keys(s, "uuo");
    frame(s, "flipchat-voice", now);
    fc_audio(&a);
    CHECK(a.message && !a.paused);
    keys(s, "e"); // Nothing plays on after the End key
    fc_audio(&a);
    CHECK(!a.message);

    // A document opens in the Tool for it and comes back here.
    chat(s, FAKE_FC_ALEX);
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
    // Options on the field are about the chat, and the first one is what can be sent.
    chat(s, FAKE_FC_JAMIE);
    keys(s, ">");
    frame(s, "flipchat-chat-options", now);
    keys(s, "o");
    frame(s, "flipchat-send", now);
    keys(s, "o");
    frame(s, "flipchat-camera", now);
    keys(s, "b>oo");
    keys(s, "o");
    frame(s, "flipchat-caption", now);
    keys(s, "4");
    frame(s, "flipchat-caption-letter", now);
    keys(s, "o");
    m = newest(FAKE_FC_JAMIE);
    CHECK(did("photo G") && m.type == FC_PHOTO && !strcmp(m.text, "G"));
    frame(s, "flipchat-photo-sent", now);
    keys(s, ">oo>");
    now = wait_ms(s, now, 2000);
    frame(s, "flipchat-filming", now);
    keys(s, "o");
    frame(s, "flipchat-film-caption", now);
    now = wait_ms(s, now, 500);
    keys(s, "o");
    CHECK(newest(FAKE_FC_JAMIE).type == FC_VIDEO);
    if (media_test) { // The Gallery's pictures are made up
        keys(s, ">odo");
        now = wait_ms(s, now, 100);
        frame(s, "flipchat-pick", now);
        keys(s, "o");
        now = wait_ms(s, now, 500);
        frame(s, "flipchat-picked", now);
        keys(s, "b");
    }

    keys(s, ">oddo");
    frame(s, "flipchat-gifs-wait", now);
    now = wait_ms(s, now, 1500);
    frame(s, "flipchat-gifs", now);
    keys(s, "228");
    now = wait_ms(s, now, 4000);
    CHECK(did("gifs "));
    frame(s, "flipchat-gifs-found", now);
    keys(s, "ro");
    CHECK(did("gif 1") && newest(FAKE_FC_JAMIE).type == FC_GIF);
    frame(s, "flipchat-gif-sent", now);

    keys(s, ">odddo");
    frame(s, "flipchat-where", now);
    if (fake_device_place) {
        struct device_position here = { .latitude = 53.4794, .longitude = -2.2453, .accuracy = 12, .time = wall_clock(now)/1000 };
        fake_device_place(&here);
        now = wait_ms(s, now, 1000);
        frame(s, "flipchat-here", now);
        keys(s, "o");
        fake_device_place(NULL);
        CHECK(did("place 53.479 -2.245") && newest(FAKE_FC_JAMIE).type == FC_PLACE);
    } else keys(s, "b");
    keys(s, ">ouo");
    frame(s, "flipchat-person", now);
    keys(s, "o");
    CHECK(newest(FAKE_FC_JAMIE).type == FC_PERSON);
    frame(s, "flipchat-person-sent", now);

    // Forwarding goes to the other chat.
    keys(s, "u>do");
    frame(s, "flipchat-forward", now);
    keys(s, "o");
    CHECK(did("forward "));
}

static void finding(struct phone *s)
{
    struct fc_chat c;
    struct fc_info info;
    // By number: one that is nowhere gets a text instead.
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
    // Sam is in both. Telegram has the newer chat, and the options lead to the other one.
    keys(s, "b>07700900555o");
    now = wait_ms(s, now, 3000);
    frame(s, "flipchat-sam", now);
    keys(s, ">ddddo");
    frame(s, "flipchat-sam-signal", now);
    // A new group
    keys(s, "b>o");
    frame(s, "flipchat-which", now);
    keys(s, "o");
    frame(s, "flipchat-invite", now);
    keys(s, "odod");
    frame(s, "flipchat-invited", now);
    keys(s, ">");
    frame(s, "flipchat-group-name", now);
    keys(s, "2o");
    CHECK(did("group 0 A 2"));
    now = wait_ms(s, now, 2000);
    frame(s, "flipchat-group-new", now);
    keys(s, ">do");
    frame(s, "flipchat-group-own", now);
    int id = 0;
    for (int i = 0; fc_chats(false, NULL, i, &c); ++i) if (!strcmp(c.name, "A")) id = (int)c.id;
    CHECK(id && fc_info(id, &info) && info.members == 3 && info.admin);
    keys(s, "dddd>");
    frame(s, "flipchat-take-out", now);
    keys(s, "o");
    CHECK(did("remove ") && fc_info(id, &info) && info.members == 2);
    keys(s, "uuuo22o");
    frame(s, "flipchat-group-renamed", now);
}

static void about(struct phone *s)
{
    struct fc_chat c;
    struct fc_info info;
    chat(s, FAKE_FC_ALEX);
    keys(s, ">dddo"); // Send, Call, Video call, Details
    frame(s, "flipchat-info", now);
    keys(s, "o");
    CHECK(fc_info(FAKE_FC_ALEX, &info) && info.vanish == 86400);
    keys(s, "ooo");
    CHECK(fc_info(FAKE_FC_ALEX, &info) && !info.vanish);
    keys(s, "do");
    frame(s, "flipchat-safety", now);
    keys(s, "bdo");
    frame(s, "flipchat-block", now);
    keys(s, "o");
    CHECK(fc_info(FAKE_FC_ALEX, &info) && info.blocked);
    frame(s, "flipchat-blocked", now);
    keys(s, "o");
    CHECK(fc_info(FAKE_FC_ALEX, &info) && !info.blocked);
    keys(s, "b>ddddo>");
    CHECK(fc_chat(FAKE_FC_ALEX, &c) && c.muted);
    frame(s, "flipchat-muted", now);
    keys(s, "ddddo>");
    CHECK(fc_chat(FAKE_FC_ALEX, &c) && !c.muted);
    keys(s, "uo");
    frame(s, "flipchat-clear", now);
    keys(s, "bb");

    chat(s, FAKE_FC_FOOTBALL);
    keys(s, ">do");
    frame(s, "flipchat-people", now);
    keys(s, ">");
    frame(s, "flipchat-leave", now);
    keys(s, "ob");
    CHECK(fc_chat(FAKE_FC_FOOTBALL, &c) && c.closed);
    frame(s, "flipchat-left", now);
}

// Calls are on the same screen as those of the phone network.
static void calling(struct phone *s)
{
    struct fc_call c;
    chat(s, FAKE_FC_ALEX);
    keys(s, "c");
    CHECK(did("dial 3 0") && fc_call(&c) && c.state == FC_CALLING);
    frame(s, "flipchat-calls", now);
    now = wait_ms(s, now, 1500);
    frame(s, "flipchat-calls-there", now);
    now = wait_ms(s, now, 4000);
    CHECK(fc_call(&c) && c.state == FC_TALKS && s->call == CONNECTED);
    keys(s, "<o");
    CHECK(fc_call(&c) && c.muted && c.route == ROUTE_SPEAKER);
    frame(s, "flipchat-talks", now);
    keys(s, "e");
    frame(s, "flipchat-hung-up", now);
    now = wait_ms(s, now, 3000);
    CHECK(!fc_call(&c) && s->call == IDLE && newest(FAKE_FC_ALEX).type == FC_CALL);
    frame(s, "flipchat-called", now);

    keys(s, ">ddo");
    CHECK(did("dial 3 1"));
    frame(s, "flipchat-video-calls", now);
    now = wait_ms(s, now, 6000);
    // Nobody sees the owner before the owner says so.
    CHECK(fc_call(&c) && c.video && !c.camera);
    frame(s, "flipchat-video-blind", now);
    keys(s, ">");
    CHECK(fc_call(&c) && c.camera);
    frame(s, "flipchat-video", now);
    keys(s, "e");
    now = wait_ms(s, now, 3000);

    // One that comes: declined, missed, and answered
    fake_fc_ring(FAKE_FC_SAM, false);
    now = wait_ms(s, now, 1000);
    CHECK(s->call == RINGING);
    frame(s, "flipchat-rings", now);
    keys(s, "<");
    now = wait_ms(s, now, 3000);
    fake_fc_ring(FAKE_FC_SAM, false);
    now = wait_ms(s, now, 1000);
    fake_fc_gone();
    now = wait_ms(s, now, 2500);
    frame(s, "flipchat-missed", now);
    fake_fc_ring(FAKE_FC_ALEX, true);
    now = wait_ms(s, now, 1000);
    frame(s, "flipchat-rings-video", now);
    keys(s, "o");
    CHECK(fc_call(&c) && c.video && !c.camera);
    now = wait_ms(s, now, 1500);
    // The phone network rings into it. Answering that ends the other one.
    fake_phone_ring("07700900317");
    now = wait_ms(s, now, 1000);
    frame(s, "flipchat-second", now);
    keys(s, "o");
    now = wait_ms(s, now, 1000);
    CHECK(fc_call(&c) && c.state == FC_OVER && s->call == CONNECTED);
    keys(s, "e");
    now = wait_ms(s, now, 4000);
    CHECK(s->call == IDLE);
}

// What arrives elsewhere is announced, and nothing tells of the chat in front.
static void arriving(struct phone *s)
{
    os_leave_apps(s);
    s->page = HOME;
    now = wait_ms(s, now, 8000);
    int before = fc_unread();
    CHECK(notices_due(now) == APP_IDLE);
    fake_fc_text(FAKE_FC_ALEX, NULL, "Are you there?");
    now = wait_ms(s, now, 100);
    frame(s, "flipchat-banner", now);
    CHECK(fc_unread() == before + 1 && notices_due(now) != APP_IDLE && notices_news());
    now = wait_ms(s, now, 8000);
    chat(s, FAKE_FC_ALEX);
    now = wait_ms(s, now, 100);
    CHECK(fc_unread() == before);
    frame(s, "flipchat-read", now);
    fake_fc_text(FAKE_FC_ALEX, NULL, "Good");
    now = wait_ms(s, now, 100);
    frame(s, "flipchat-read-more", now);
    CHECK(fc_unread() == before && notices_due(now) == APP_IDLE);
    now = wait_ms(s, now, 8000);
    // Another phone took the number. The chats are gone at once.
    fake_fc_all(FC_OUT, FC_ENDED);
    now = wait_ms(s, now, 100);
    frame(s, "flipchat-lost", now);
    fake_fc_start(now);
    os_leave_apps(s);
    s->page = HOME;
}

void flipchat_test(void)
{
    struct phone s = { .page = HOME };
    now = 89000000;
    fake_fc_start(now);
    joining(&s);
    lists(&s);
    writing(&s);
    kinds(&s);
    sending(&s);
    finding(&s);
    about(&s);
    calling(&s);
    arriving(&s);
}
