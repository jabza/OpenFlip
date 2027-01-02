// The WhatsApp screens over the made-up account of whatsapp/fake.c. What the service
// does is tested by itself, and tests/whatsapp-link.c joins both.
#include "test.h"
#include "app.h"
#include "device/fake.h"
#include "notices.h"
#include "phone/fake.h"
#include "platform.h"
#include "tools/whatsapp.h"
#include "whatsapp/fake.h"
#include <string.h>

static int64_t now;
static void keys(struct phone *s, const char *k)
{
    press(s, k, now);
    now = wait_ms(s, now + 400*(int64_t)strlen(k), 100);
}
static bool did(const char *what) { return !strncmp(fake_wa_last, what, strlen(what)); }
static void start(struct phone *s)
{
    os_leave_apps(s);
    s->page = HOME;
    CHECK(os_open(s, tool_find("whatsapp"), now));
}
static void chat(struct phone *s, int id)
{
    char number[16];
    start(s);
    snprintf(number, sizeof number, "#%d", id);
    whatsapp_app.show(number);
    os_draw(s, now);
}
static struct wa_message newest(int id)
{
    struct wa_message m = {0};
    CHECK(wa_message(id, 0, &m));
    return m;
}

static void linking(struct phone *s)
{
    struct wa_status is;
    fake_wa_link(WA_ABSENT, WA_FINE);
    start(s);
    frame(s, "whatsapp-absent", now);
    fake_wa_link(WA_UNLINKED, WA_FINE);
    start(s);
    frame(s, "whatsapp-welcome", now);
    for (int trouble = WA_LOGGED_OUT; trouble <= WA_NO_ROOM; ++trouble) {
        char name[32];
        fake_wa_link(WA_UNLINKED, (enum wa_trouble)trouble);
        snprintf(name, sizeof name, "whatsapp-trouble-%d", trouble);
        frame(s, name, now);
    }
    // A square code, then eight letters instead. Leaving stops it.
    keys(s, "o");
    frame(s, "whatsapp-asking", now);
    now = wait_ms(s, now, 2000);
    wa_status(&is);
    CHECK(is.link == WA_LINKING && *is.code);
    frame(s, "whatsapp-code", now);
    keys(s, ">");
    wa_status(&is);
    CHECK(is.link == WA_UNLINKED);
    keys(s, "07700900811");
    frame(s, "whatsapp-number", now);
    keys(s, "o");
    now = wait_ms(s, now, 2000);
    wa_status(&is);
    CHECK(!strcmp(is.typed, "FL1P2720") && !strcmp(is.number, "07700900811"));
    frame(s, "whatsapp-typed", now);
    keys(s, "e");
    wa_status(&is);
    CHECK(s->page == HOME && is.link == WA_UNLINKED);
    fake_wa_start(now);
}

static void lists(struct phone *s)
{
    struct wa_chat c;
    start(s);
    frame(s, "whatsapp", now);
    CHECK(wa_chats(false, NULL, 0, &c) && c.id == FAKE_WA_MUM && c.pinned && wa_unread() == 1);
    // A message moves its chat up. The choice stays with the chat that it was on.
    keys(s, "dd");
    fake_wa_text(FAKE_WA_SAM, NULL, "Tomorrow then");
    now = wait_ms(s, now, 100);
    frame(s, "whatsapp-moved", now);
    CHECK(wa_chats(false, NULL, 1, &c) && c.id == FAKE_WA_SAM && wa_unread() == 2);
    keys(s, "o");
    frame(s, "whatsapp-chat", now);
    CHECK(wa_unread() == 2); // Alex's chat was open already, so nothing of it was new
    keys(s, "buuuuo");       // Up over the first one: the settings
    frame(s, "whatsapp-settings", now);
    CHECK(wa_choice(WA_STAY) == 1);
    keys(s, "o");
    CHECK(wa_choice(WA_STAY) == 2);
    frame(s, "whatsapp-settings-open", now);
    keys(s, "o");
    CHECK(wa_choice(WA_STAY) == 0);
    frame(s, "whatsapp-settings-always", now);
    keys(s, "odododo");
    CHECK(wa_choice(WA_STAY) == 1 && wa_choice(WA_LOAD) == 2 && !wa_choice(WA_RECEIPTS) && !wa_choice(WA_GROUPS));
    frame(s, "whatsapp-settings-end", now);
    keys(s, "do");
    frame(s, "whatsapp-tidy", now);
    keys(s, "bdo");
    frame(s, "whatsapp-unlink", now);
    keys(s, "bb");
    keys(s, "uo");
    frame(s, "whatsapp-stars", now);
    CHECK(wa_starred_count() == 1);
    keys(s, "o");
    frame(s, "whatsapp-star", now);
    keys(s, "buo");
    frame(s, "whatsapp-archive", now);
    keys(s, "b");
    for (int i = 0; i < 3; ++i) {
        static const char *const names[] = { "whatsapp-offline", "whatsapp-connecting", "whatsapp" };
        fake_wa_online((enum wa_online)i);
        frame(s, names[i], now);
    }
}

static void writing(struct phone *s)
{
    struct wa_message m;
    char draft[WA_TEXT];
    chat(s, FAKE_WA_ALEX);
    // A digit begins to write, and leaving keeps the draft.
    keys(s, "2");
    frame(s, "whatsapp-write", now);
    keys(s, "e");
    wa_draft(FAKE_WA_ALEX, draft);
    CHECK(*draft && s->page == HOME);
    frame(s, "home", now);
    chat(s, FAKE_WA_ALEX);
    keys(s, "o");
    keys(s, "o");
    m = newest(FAKE_WA_ALEX);
    CHECK(!strcmp(m.text, draft) && !*m.from && m.state == WA_SENDING);
    wa_draft(FAKE_WA_ALEX, draft);
    CHECK(!*draft);
    // It can be changed for a while. The other one writes and answers.
    keys(s, "u>");
    frame(s, "whatsapp-options", now);
    now = wait_ms(s, now, 2000);
    keys(s, "b");
    frame(s, "whatsapp-typing", now);
    now = wait_ms(s, now, 4000);
    m = newest(FAKE_WA_ALEX);
    CHECK(!strncmp(m.text, "Sounds good", 11));
    frame(s, "whatsapp-answer", now);
    keys(s, ">dddo"); // Reply, Forward, Keep with a star, Edit
    frame(s, "whatsapp-edit", now);
    now = wait_ms(s, now, 2000);
    keys(s, "2o");
    CHECK(did("edit ") && wa_message(FAKE_WA_ALEX, 1, &m) && m.edited);
    frame(s, "whatsapp-edited", now);
    // Reply to what was chosen, and a reaction by its digit
    keys(s, "o");
    frame(s, "whatsapp-reply", now);
    keys(s, "b<");
    frame(s, "whatsapp-react", now);
    keys(s, "2");
    CHECK(did("react \u2764"));
    keys(s, "<*");
    frame(s, "whatsapp-react-more", now);
    keys(s, "o");
    CHECK(did("react ") && !did("react \u2764"));
    // Deleting asks first.
    keys(s, ">uuo");
    frame(s, "whatsapp-delete", now);
    keys(s, "o");
    CHECK(did("delete 1") && wa_message(FAKE_WA_ALEX, 1, &m) && m.type == WA_DELETED);
    frame(s, "whatsapp-deleted", now);
    // A message that can't go says so, and OK tries again.
    fake_wa_online(WA_OFFLINE);
    chat(s, FAKE_WA_JAMIE);
    keys(s, "o");
    keys(s, "o");
    frame(s, "whatsapp-empty", now);
    now = wait_ms(s, now, 4000);
    fake_wa_online(WA_ONLINE);
}

static void kinds(struct phone *s)
{
    struct wa_audio a;
    struct wa_poll poll;
    struct wa_message m;
    chat(s, FAKE_WA_MUM);
    keys(s, "uuu"); // A photo that isn't here yet
    CHECK(chat_chosen(&m) && m.type == WA_PHOTO && m.file == WA_NOT_HERE);
    frame(s, "whatsapp-load", now);
    keys(s, "o");
    CHECK(chat_chosen(&m) && m.file == WA_COMING);
    frame(s, "whatsapp-loading", now);
    now = wait_ms(s, now, 4000);
    CHECK(chat_chosen(&m) && m.file == WA_HERE);
    keys(s, "o");
    frame(s, "whatsapp-photo", now);
    keys(s, "orrd");
    frame(s, "whatsapp-photo-closer", now);
    keys(s, "b");

    chat(s, FAKE_WA_FOOTBALL);
    frame(s, "whatsapp-group", now);
    while (chat_chosen(&m) ? m.type != WA_VIDEO : true) keys(s, "u");
    keys(s, "o");
    CHECK(whatsapp_film());
    frame(s, "whatsapp-film", now);
    wa_audio(&a);
    int ms = a.ms;
    keys(s, "r");
    wa_audio(&a);
    CHECK(a.ms > ms + 5000);
    keys(s, ">");
    frame(s, "whatsapp-film-turned", now);
    keys(s, "o");
    CHECK(!whatsapp_film());
    keys(s, "bb");

    chat(s, FAKE_WA_FLAT);
    while (chat_chosen(&m) ? m.type != WA_POLL : true) keys(s, "u");
    frame(s, "whatsapp-poll", now);
    keys(s, "o");
    frame(s, "whatsapp-vote", now);
    keys(s, "o");
    CHECK(wa_poll(m.id, &poll) && poll.option[0].mine && !poll.option[1].mine);
    frame(s, "whatsapp-voted", now);

    // A voice message of one's own: dropped, heard again, sent
    chat(s, FAKE_WA_RILEY);
    keys(s, "<");
    frame(s, "whatsapp-record", now);
    keys(s, "b");
    CHECK(did("drop"));
    keys(s, "<");
    now = wait_ms(s, now, 3000);
    keys(s, "o");
    wa_audio(&a);
    CHECK(a.recorded && a.length >= 3000);
    frame(s, "whatsapp-recorded", now);
    keys(s, "o");
    CHECK(newest(FAKE_WA_RILEY).type == WA_VOICE);
    keys(s, "uuo");
    frame(s, "whatsapp-voice", now);
    wa_audio(&a);
    CHECK(a.message && !a.paused);
    keys(s, "e"); // Nothing plays on after the End key
    wa_audio(&a);
    CHECK(!a.message);

    // A document opens in the Tool for it and comes back here.
    chat(s, FAKE_WA_ALEX);
    while (chat_chosen(&m) ? m.type != WA_FILE : true) keys(s, "u");
    keys(s, "o");
    now = wait_ms(s, now, 4000);
    frame(s, "whatsapp-file", now);
    while (chat_chosen(&m) ? m.type != WA_PLACE : true) keys(s, "d");
    frame(s, "whatsapp-place", now);
}

static void sending(struct phone *s)
{
    struct wa_message m;
    // Options on the field are about the chat.
    chat(s, FAKE_WA_JAMIE);
    keys(s, ">");
    frame(s, "whatsapp-chat-options", now);
    if (media_test) { // The Gallery's pictures are made up
        keys(s, "do"); // Send a photo
        now = wait_ms(s, now, 100);
        frame(s, "whatsapp-pick", now);
        keys(s, "o");
        now = wait_ms(s, now, 500);
        frame(s, "whatsapp-caption", now);
        keys(s, "4");
        frame(s, "whatsapp-caption-letter", now);
        keys(s, "o");
        m = newest(FAKE_WA_JAMIE);
        CHECK(did("photo G") && m.type == WA_PHOTO && !strcmp(m.text, "G"));
        frame(s, "whatsapp-photo-sent", now);
    } else keys(s, "b");

    keys(s, ">ddo");
    frame(s, "whatsapp-where", now);
    if (fake_device_place) {
        struct device_position here = { .latitude = 53.4794, .longitude = -2.2453, .accuracy = 12, .time = wall_clock(now)/1000 };
        fake_device_place(&here);
        now = wait_ms(s, now, 1000);
        frame(s, "whatsapp-here", now);
        keys(s, "o");
        fake_device_place(NULL);
        CHECK(did("place 53.479 -2.245") && newest(FAKE_WA_JAMIE).type == WA_PLACE);
    } else keys(s, "b");
    keys(s, ">dddo");
    frame(s, "whatsapp-person", now);
    keys(s, "o");
    CHECK(newest(FAKE_WA_JAMIE).type == WA_PERSON);
    frame(s, "whatsapp-person-sent", now);

    // Forwarding goes to the other chat.
    keys(s, "u>do");
    frame(s, "whatsapp-forward", now);
    keys(s, "o");
    CHECK(did("forward "));

    // By number: one that isn't on WhatsApp gets a text instead.
    start(s);
    keys(s, ">");
    frame(s, "whatsapp-new", now);
    keys(s, "07700900000o");
    frame(s, "whatsapp-searching", now);
    now = wait_ms(s, now, 3000);
    frame(s, "whatsapp-not-there", now);
    keys(s, "b>");
    keys(s, "07700900142o");
    now = wait_ms(s, now, 3000);
    frame(s, "whatsapp-found", now);
}

static void about(struct phone *s)
{
    struct wa_chat c;
    struct wa_info info;
    chat(s, FAKE_WA_ALEX);
    keys(s, ">ddddo");
    frame(s, "whatsapp-info", now);
    keys(s, "o");
    CHECK(wa_info(FAKE_WA_ALEX, &info) && info.vanish == 86400);
    keys(s, "ooo");
    CHECK(wa_info(FAKE_WA_ALEX, &info) && !info.vanish);
    keys(s, "do");
    frame(s, "whatsapp-block", now);
    keys(s, "o");
    CHECK(wa_info(FAKE_WA_ALEX, &info) && info.blocked);
    frame(s, "whatsapp-blocked", now);
    keys(s, "o");
    CHECK(wa_info(FAKE_WA_ALEX, &info) && !info.blocked);
    keys(s, "b>dddddo>");
    CHECK(wa_chat(FAKE_WA_ALEX, &c) && c.muted);
    frame(s, "whatsapp-muted", now);
    keys(s, "dddddo>");
    CHECK(wa_chat(FAKE_WA_ALEX, &c) && !c.muted);
    keys(s, "uo");
    frame(s, "whatsapp-clear", now);
    keys(s, "bb");

    chat(s, FAKE_WA_FOOTBALL);
    keys(s, ">dddo");
    frame(s, "whatsapp-people", now);
    keys(s, ">");
    frame(s, "whatsapp-leave", now);
    keys(s, "ob");
    CHECK(wa_chat(FAKE_WA_FOOTBALL, &c) && c.closed);
    frame(s, "whatsapp-left", now);
}

// What arrives elsewhere is announced, and nothing tells of the chat in front.
static void arriving(struct phone *s)
{
    os_leave_apps(s);
    s->page = HOME;
    now = wait_ms(s, now, 8000);
    int before = wa_unread();
    CHECK(notices_due(now) == APP_IDLE);
    fake_wa_text(FAKE_WA_ALEX, NULL, "Are you there?");
    now = wait_ms(s, now, 100);
    frame(s, "whatsapp-banner", now);
    CHECK(wa_unread() == before + 1 && notices_due(now) != APP_IDLE && notices_news());
    now = wait_ms(s, now, 8000);
    chat(s, FAKE_WA_ALEX);
    now = wait_ms(s, now, 100);
    CHECK(wa_unread() == before);
    frame(s, "whatsapp-read", now);
    fake_wa_text(FAKE_WA_ALEX, NULL, "Good");
    now = wait_ms(s, now, 100);
    frame(s, "whatsapp-read-more", now);
    CHECK(wa_unread() == before && notices_due(now) == APP_IDLE);
    fake_wa_ring(FAKE_WA_SAM);
    now = wait_ms(s, now, 100);
    frame(s, "whatsapp-rings", now);
    CHECK(notices_due(now) != APP_IDLE);
    now = wait_ms(s, now, 8000);
    // The other phone took this one off its list. The chats are gone at once.
    fake_wa_link(WA_UNLINKED, WA_LOGGED_OUT);
    now = wait_ms(s, now, 100);
    frame(s, "whatsapp-lost", now);
    fake_wa_start(now);
    os_leave_apps(s);
    s->page = HOME;
}

void whatsapp_test(void)
{
    struct phone s = { .page = HOME };
    now = 85000000;
    fake_wa_start(now);
    linking(&s);
    lists(&s);
    writing(&s);
    kinds(&s);
    sending(&s);
    about(&s);
    arriving(&s);
}
