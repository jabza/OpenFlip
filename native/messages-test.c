// Messages over the made-up texts of phone/fake.c and the made-up accounts of
// talk/fake.c. What the services do is tested by itself, and tests/talk-link.c brings
// the one for Signal and Telegram together with the shell.
#include "test.h"
#include "app.h"
#include "device/fake.h"
#include "notices.h"
#include "phone/fake.h"
#include "platform.h"
#include "settings.h"
#include "talk/fake.h"
#include "tools/arrows.h"
#include "tools/messages.h"
#include "web/app.h"
#include <lvgl.h>
#include <string.h>

static int64_t now;
static void keys(struct phone *s, const char *k)
{
    press(s, k, now);
    now = wait_ms(s, now + 400*(int64_t)strlen(k), 100);
}
static bool did(const char *what) { return !strncmp(fake_talk_last, what, strlen(what)); }
static void start(struct phone *s)
{
    os_leave_apps(s);
    s->page = HOME;
    CHECK(os_open(s, tool_find("messages"), now));
}
static void chat(struct phone *s, int id)
{
    char number[16];
    start(s);
    snprintf(number, sizeof number, "#%d", id);
    messages_app.show(number);
    os_draw(s, now);
}
static struct talk_message newest(int64_t id)
{
    struct talk_message m = {0};
    CHECK(talk_message(id, 0, &m));
    return m;
}

static void sizes(void)
{
    static const struct { const char *unit; int times; struct sms_size is; } at[] = {
        { "a", 0, { 0, 160, 1 } }, { "a", 132, { 132, 160, 1 } }, { "a", 160, { 160, 160, 1 } },
        { "a", 161, { 8, 153, 2 } }, { "a", 306, { 153, 153, 2 } }, { "a", 307, { 1, 153, 3 } },
        // A euro sign takes two places and isn't divided, so 76 fit in one part.
        { "€", 80, { 160, 160, 1 } }, { "€", 81, { 10, 153, 2 } }, { "à\n", 80, { 160, 160, 1 } },
        // One letter that GSM lacks makes them all larger. An emoji counts twice.
        { "á", 70, { 70, 70, 1 } }, { "á", 71, { 4, 67, 2 } }, { "\U0001f642", 35, { 70, 70, 1 } },
        { "\U0001f642", 36, { 6, 67, 2 } }
    };
    for (size_t i = 0; i < sizeof at / sizeof *at; ++i) {
        char text[PHONE_TEXT] = "";
        for (int n = 0; n < at[i].times; ++n) strcat(text, at[i].unit);
        struct sms_size is = sms_size(text);
        CHECK(is.used == at[i].is.used && is.room == at[i].is.room && is.parts == at[i].is.parts);
    }
}

static void signs(void)
{
    static const char *const at[][2] = {
        { "Caf\u00e9 \u2013 \u20ac5", "Caf\u00e9 \u2013 \u20ac5" }, { "cafe\u0301", "cafe" }, { "6:30\u202fPM\r\n", "6:30 PM\n" },
        { "\U0001f44d\U0001f3fd", "\U0001f44d" }, { "\u2764\ufe0f", "\u2764" }, { "\U0001f98a\U0001f3fd\u200d\U0001f469\ufe0f!", "\U0001f98a!" },
        { "cut \xf0\x9f", "cut ?" }, { "\x80", "?" }, { "", "" }
    };
    for (size_t i = 0; i < sizeof at / sizeof *at; ++i) {
        char text[40];
        strcpy(text, at[i][0]);
        readable(text);
        CHECK(!strcmp(text, at[i][1]));
    }
}


static void links(void)
{
    static const struct { const char *text, *to[3]; } at[] = {
        { "Follow it at https://example.com/p/8842?a=1#x.", { "https://example.com/p/8842?a=1#x" } },
        { "http://example.org", { "https://example.org" } }, { "(see www.Example.org/a_(b)), then \"bbc.co.uk\"!", { "https://www.Example.org/a_(b)", "https://bbc.co.uk" } },
        { "t.me/news\nor youtu.be/x-1", { "https://t.me/news", "https://youtu.be/x-1" } }, { "<https://a.example/b> c", { "https://a.example/b" } },
        { "https://de.wikipedia.org/wiki/K\u00f6ln", { "https://de.wikipedia.org/wiki/K%C3%B6ln" } },
        // Words with a full stop, numbers, mail and other things that only look like it
        { "Yes.No problem. See you at 5.30, or 17.10.2026", {0} }, { "ada@example.com and sip:ada@example.com", {0} }, { "https://", {0} }, { "https://ada:secret@example.com/", {0} },
        { "file.pdf ...com .com com. a..com", {0} }, { "", {0} }
    };
    for (size_t i = 0; i < sizeof at / sizeof *at; ++i) {
        struct link found[LINKS_MOST];
        char address[LINK_SIZE];
        int n = find_links(at[i].text, found);
        for (int k = 0; k < n; ++k) CHECK(at[i].to[k] && link_address(at[i].text, &found[k], address) && !strcmp(address, at[i].to[k]));
        CHECK(n == 3 || !at[i].to[n]);
    }
    char many[200] = "", address[LINK_SIZE], word[LINK_SIZE + 30] = "https://example.com/";
    for (int i = 0; i < 9; ++i) strcat(many, "example.com ");
    struct link found[LINKS_MOST];
    CHECK(find_links(many, found) == LINKS_MOST);
    memset(word + strlen(word), 'a', sizeof word - 1 - strlen(word));
    word[sizeof word - 1] = 0;
    CHECK(find_links(word, found) == 1 && !link_address(word, &found[0], address));
}

// --- texts, without an account anywhere ---

static unsigned show(struct phone *s, const char *number, const char *name)
{
    start(s);
    talk_update(now);
    messages_app.show(number);
    return frame(s, name, now);
}
static bool on(const char *text)   // The chosen message begins like this.
{
    struct talk_message m;
    return chat_chosen(&m) && !strncmp(m.text, text, strlen(text));
}
static struct talk_message last_to(const char *number) { return newest(talk_text_chat(number)); }

static void reading_texts(struct phone *s)
{
    start(s);
    frame(s, "texts", now);
    CHECK(talk_unread() == 1);
    keys(s, "o");
    frame(s, "texts-chat", now);
    CHECK(!talk_unread());
    // Another one from the same person, while it's in front: read at once and
    // no line over the page. One from somebody else does show its line.
    fake_phone_text("+447700900142", "Nearly there.");
    now = wait_ms(s, now, 100);
    unsigned two = frame(s, "texts-arrived", now);
    CHECK(!talk_unread() && notices_due(now) == APP_IDLE && !strcmp(last_to("07700 900142").text, "Nearly there."));
    fake_phone_text("07700 900468", "Hello");
    now = wait_ms(s, now, 100);
    CHECK(frame(s, "texts-banner", now) != two && talk_unread() == 1);
    now = wait_ms(s, now, 6000);
    // The choice stays where it is. Back returns to the same row.
    keys(s, "uu");
    CHECK(on("On my way"));
    fake_phone_text("07700 900142", "Here.");
    now = wait_ms(s, now, 100);
    frame(s, "texts-kept", now);
    CHECK(on("On my way"));
    keys(s, "bb");
    CHECK(s->page == HOME);
}

static void writing_texts(struct phone *s)
{
    char draft[PHONE_TEXT];
    const char *number = "07700 900777";
    start(s);
    // A new number. Back keeps the letter in hand too, and so does End.
    keys(s, ">");
    frame(s, "texts-to", now);
    keys(s, "253");
    frame(s, "texts-filter", now);
    keys(s, ">>>");
    CHECK(os_typing(s) && os_key(s, HS_DIGIT_0, now) && os_key(s, HS_HOLD_0, now));
    keys(s, "447700900777o");
    CHECK(!os_key(s, HS_OK, now - 400)); // The same press again
    frame(s, "texts-first", now);
    keys(s, "4");
    press(s, "4<", now + 1000);
    phone_draft(number, draft);
    CHECK(!strcmp(draft, "Gg") && !phone_sms_count(number));
    now = wait_ms(s, now, 1000);
    frame(s, "texts-draft-only", now);
    keys(s, "o");
    press(s, "4e", now);
    phone_draft(number, draft);
    CHECK(s->page == HOME && !strcmp(draft, "Ggg") && !phone_sms_count(number));

    // Another one comes meanwhile. What is typed stays, and its line shows.
    start(s);
    frame(s, "texts-draft", now);
    keys(s, "oo");
    fake_phone_text("07700 900468", "Who is this?");
    now = wait_ms(s, now, 200);
    frame(s, "texts-meanwhile", now);
    // Without a network nothing leaves and nothing is lost.
    fake_phone_signal(-1);
    keys(s, "o");
    frame(s, "texts-no-network", now);
    CHECK(notices_due(now) == APP_IDLE && !phone_sms_count(number));
    fake_phone_sim(PHONE_SIM_ABSENT);
    keys(s, "o");
    frame(s, "texts-no-sim", now);
    phone_draft(number, draft);
    CHECK(!strcmp(draft, "Ggg") && !phone_sms_count(number));
    fake_phone_sim(PHONE_SIM_READY);
    keys(s, "o");
    frame(s, "texts-sending", now);
    phone_draft(number, draft);
    CHECK(!*draft && last_to(number).state == TALK_SENDING && !strcmp(last_to(number).text, "Ggg"));
    now = wait_ms(s, now, 4000);
    CHECK(last_to(number).state == TALK_DELIVERED);
    frame(s, "texts-delivered", now);
    now = wait_ms(s, now, 6000); // An answer
    CHECK(last_to(number).state == TALK_RECEIVED);
    // Spaces alone are no text.
    keys(s, "o0o");
    CHECK(phone_sms_count(number) == 2);
    frame(s, "texts-blank", now);
    keys(s, "b");
    phone_draft(number, draft);
    CHECK(!*draft);
    os_leave_apps(s);
}

static void failing_texts(struct phone *s)
{
    CHECK(phone_sms_send(FAKE_PHONE_LOST, "Running late, sorry"));
    now = wait_ms(s, now, 2000);
    start(s);
    frame(s, "texts-failed-list", now);
    keys(s, "o");
    frame(s, "texts-failed", now);
    CHECK(last_to(FAKE_PHONE_LOST).state == TALK_FAILED && notice_count() == 0);
    keys(s, "u>");
    frame(s, "texts-options", now);
    fake_phone_sim(PHONE_SIM_ABSENT);
    keys(s, "o");
    CHECK(last_to(FAKE_PHONE_LOST).state == TALK_FAILED);
    fake_phone_sim(PHONE_SIM_READY);
    keys(s, "o");
    CHECK(last_to(FAKE_PHONE_LOST).state == TALK_SENDING);
    now = wait_ms(s, now, 8000);
    // Back is always safe.
    keys(s, ">uo");
    frame(s, "texts-delete-one", now);
    keys(s, "bbb");
    CHECK(phone_sms_count(FAKE_PHONE_LOST) == 1);
    keys(s, "o>uo");
    frame(s, "texts-delete-all", now);
    keys(s, "o");
    CHECK(!phone_sms_count(FAKE_PHONE_LOST) && s->app[0] == &messages_app);
    frame(s, "texts-deleted", now);
    os_leave_apps(s);
    CHECK(!notice_count());
}

// Pinned, muted and put away, with a star, sent on, and told apart from a call
static void keeping_texts(struct phone *s)
{
    struct talk_chat c;
    struct talk_message m;
    int64_t id, riley = talk_text_chat("07700 900468");
    show(s, "07700 900468", "texts-riley");
    keys(s, ">");
    frame(s, "texts-chat-options", now);
    keys(s, "ddddo"); // Send something, Call, Contact, Mute, Pin
    CHECK(talk_chat(riley, &c) && c.pinned && talk_chats(false, NULL, 0, &c) && c.id == riley);
    keys(s, ">dddo");
    CHECK(talk_chat(riley, &c) && c.muted);
    now = wait_ms(s, now, 8000);
    os_leave_apps(s);
    s->page = HOME;
    fake_phone_text("07700 900468", "Nobody hears this");
    now = wait_ms(s, now, 100);
    CHECK(notices_due(now) == APP_IDLE && talk_chat(riley, &c) && c.unread == 1);
    CHECK(!talk_unread());
    show(s, "07700 900468", "texts-muted");
    keys(s, ">dddo");
    keys(s, ">dddddo");
    CHECK(talk_chat(riley, &c) && !c.muted && c.archived && talk_chat_count(true, NULL) == 1);
    start(s);
    keys(s, "uuo");
    frame(s, "texts-archive", now);
    // A new one takes it out again.
    fake_phone_text("07700 900468", "Everybody hears this");
    now = wait_ms(s, now, 100);
    CHECK(talk_unread() == 1 && talk_chat(riley, &c) && !c.archived && !talk_chat_count(true, NULL));
    show(s, "07700 900468", "texts-back");
    keys(s, "u>ddo"); // Reply, Forward, Keep with a star
    CHECK(talk_starred_count() == 1 && talk_starred(0, &id, &m) && id == riley && !strncmp(m.text, "Everybody", 9) && m.starred);
    keys(s, ">do");
    frame(s, "texts-forward", now);
    CHECK(talk_chats(false, NULL, 1, &c));
    keys(s, "do");
    CHECK(!strcmp(newest(c.id).text, "Everybody hears this") && talk_starred_count() == 1);
    talk_star(m.id, riley, false);
    talk_mark(riley, TALK_PIN, false);
    CHECK(!talk_starred_count() && !store_load("texts", &c, sizeof c));
    now = wait_ms(s, now, 12000);

    show(s, "07700 900468", "texts-riley");
    keys(s, ">o");
    frame(s, "texts-send", now);
    keys(s, "do");
    frame(s, "texts-person", now);
    keys(s, "o");
    CHECK(strstr(last_to("07700 900468").text, "07700"));
    keys(s, "c");
    CHECK(s->call);
    frame(s, "texts-call", now);
    keys(s, "e");
    now = wait_ms(s, now, 5000);
    os_leave_apps(s);
}

// A link opens in the Browser, and Back leads to the message again.
static void linked(struct phone *s)
{
    struct web_want want;
    show(s, "Parcel", "texts-link");
    CHECK(on("Your parcel"));
    keys(s, "o");
    want = web_app_want();
    CHECK(s->app[0] == &web_app && want.open && want.shown && !want.tool && s->app[1] == &messages_app);
    frame(s, "texts-browser", now);
    keys(s, "b");
    CHECK(s->app[0] == &messages_app && !s->app[1] && on("Your parcel"));
    fake_phone_text("07700 900142", "Either example.com/one or http://example.org/two");
    show(s, "07700 900142", "texts-two-links");
    keys(s, "uo");
    frame(s, "texts-links", now);
    keys(s, "do");
    CHECK(s->app[0] == &web_app);
    keys(s, "b");
    frame(s, "texts-two-links", now);
    keys(s, ">o"); // Reply comes first, since OK opens the link
    CHECK(messages_app.typing());
    keys(s, "e");
}

// Draws no more than what is in view, however long a text or a chat is.
static void light(struct phone *s, const char *name)
{
    int before = fake_phone_reads;
    frame(s, name, now);
    CHECK(lv_obj_get_child_count(lv_screen_active()) < 50 && fake_phone_reads - before <= 40);
}

static void scroll(struct phone *s, enum handset_key key, const char *name)
{
    int steps = 0;
    while (os_key(s, key, now) && ++steps < 2000) if (steps % 9 == 1) light(s, name);
    CHECK(steps && steps < 2000);
    light(s, name);
}

static void odd(struct phone *s)
{
    static char text[PHONE_TEXT];
    struct talk_message m;
    const char *number = "07700 900321";
    memset(text, 'W', PHONE_TEXT - 1);
    fake_phone_text(number, text);
    show(s, number, "texts-word");
    scroll(s, HS_DOWN, "texts-word-end");
    *text = 0;
    for (int i = 0; strlen(text) < PHONE_TEXT - 40; ++i) sprintf(text + strlen(text), "%d. Bring milk and bread\n", i + 1);
    fake_phone_text(number, text);
    show(s, number, "texts-lines");
    scroll(s, HS_DOWN, "texts-lines-end");
    scroll(s, HS_UP, "texts-lines-start");

    fake_phone_text("07700 900322", "Cze\u015b\u0107, \u017c\u00f3\u0142w \U0001f44d\U0001f3fd \u041f\u0440\u0438\u0432\u0435\u0442 \U0001f468\u200d\U0001f469\u200d\U0001f467 <3 \U0001f602");
    fake_phone_text("07700 900322", "");
    show(s, "07700 900322", "texts-signs");

    // Nobody to answer. The keys say so instead of doing nothing.
    fake_phone_text("INFO", "Your parcel arrives tomorrow.");
    now = wait_ms(s, now, 6000);
    show(s, "INFO", "texts-sender");
    CHECK(on("Your parcel arrives"));
    keys(s, "do");
    frame(s, "texts-no-reply", now);
    CHECK(s->app[0] == &messages_app && !s->call);
    keys(s, ">");
    frame(s, "texts-sender-options", now);
    fake_phone_text("", "Hello?");
    show(s, "", "texts-private");
    CHECK(phone_sms_count("") == 1);

    // Two hundred, and the newest first.
    for (int i = 0; i < 200; ++i) {
        sprintf(text, "Number %d", i);
        fake_phone_text(number, text);
        now += 7*60000;
        phone_update(now);
    }
    show(s, number, "texts-many");
    CHECK(on("Number 0") && talk_message(talk_text_chat(number), 0, &m) && !strcmp(m.text, "Number 199"));
    scroll(s, HS_DOWN, "texts-many-end");
    scroll(s, HS_UP, "texts-many-start");
    CHECK(chat_chosen(&m) && !strcmp(m.text, "Number 0"));
    // Gone while it's open.
    talk_delete(m.id, false);
    now = wait_ms(s, now, 100);
    light(s, "texts-one-less");
    CHECK(on("Number 1"));
    phone_conversation_delete(number);
    now = wait_ms(s, now, 100);
    frame(s, "texts-gone", now);
    keys(s, ">");
    frame(s, "texts-gone-options", now);
    os_leave_apps(s);
}

// A draft of full length shows its end, also without a single space.
static void long_draft(struct phone *s)
{
    static char text[PHONE_TEXT], draft[PHONE_TEXT];
    for (int i = 0; i < PHONE_TEXT - 1; ++i) text[i] = (char)('a' + i / 100);
    phone_draft_save("07700 900323", text);
    show(s, "07700 900323", "texts-long-draft"); // Nothing to read, so writing goes on.
    unsigned full = frame(s, "texts-long-write", now);
    press(s, "4>>", now); // The letter in hand, then the last one
    CHECK(frame(s, "texts-long-write", now + 1000) != full);
    press(s, "<", now + 1000);
    phone_draft("07700 900323", draft);
    CHECK(strlen(draft) == PHONE_TEXT - 2 && !strncmp(draft, text, PHONE_TEXT - 2));
    os_leave_apps(s);
}

// Notices opens a conversation and gets the screen back. So does Back from
// writing to somebody new.
static void visiting(struct phone *s)
{
    fake_phone_text("07700 900142", "Where are you?");
    now = wait_ms(s, now, 6000);
    CHECK(os_key(s, HS_MESSAGES, now) && s->app[0] == &notices_app);
    keys(s, "o");
    CHECK(s->app[0] == &messages_app && s->app[1] == &notices_app);
    frame(s, "texts-from-notices", now);
    keys(s, "b");
    CHECK(s->app[0] == &notices_app && !talk_unread());
    os_leave_apps(s);
    show(s, "020 7946 0300", "texts-first");
    CHECK(messages_app.typing());
    keys(s, "bb");
    CHECK(!s->app[0]);
}

static void looks(struct phone *s)
{
    static const char *const names[] = { "matrix", "one-bit", "minimal" };
    for (int i = 0; i < 2*UI_THEMES; ++i) {
        char name[48];
        setting_set(SET_theme, i % UI_THEMES);
        setting_set(SET_large_text, i >= UI_THEMES);
        snprintf(name, sizeof name, "texts-%s%s", names[i % UI_THEMES], i < UI_THEMES ? "" : "-large");
        show(s, "07700 900317", name);
    }
    settings_reset();
    os_leave_apps(s);
}


// --- chats over Signal and Telegram ---

static struct talk_account account(enum talk_net net)
{
    struct talk_account a;
    talk_account(net, &a);
    return a;
}

static void joining(struct phone *s)
{
    fake_talk_all(TALK_ABSENT, TALK_FINE);
    start(s);
    keys(s, "uo");
    frame(s, "chats-absent", now);
    fake_talk_all(TALK_OUT, TALK_FINE);
    start(s);
    keys(s, "uo");
    frame(s, "chats-welcome", now);
    // Signal: a number, a puzzle in the Browser, and a code that fills itself in
    keys(s, "o07700900811");
    frame(s, "chats-number", now);
    for (int trouble = TALK_ENDED; trouble <= TALK_NOT_BUILT; ++trouble) {
        char name[32];
        fake_talk_link(TALK_SIGNAL, TALK_OUT, (enum talk_trouble)trouble);
        snprintf(name, sizeof name, "chats-trouble-%d", trouble);
        frame(s, name, now);
    }
    keys(s, "o");
    CHECK(did("join 0 07700900811") && account(TALK_SIGNAL).link == TALK_JOINING);
    frame(s, "chats-busy", now);
    now = wait_ms(s, now, 2000);
    CHECK(account(TALK_SIGNAL).step == TALK_HUMAN);
    frame(s, "chats-puzzle", now);
    keys(s, "o");
    CHECK(s->app[0] == &web_app && s->app[1] == &messages_app);
    static const char answer[] = "wsignalcaptcha://signal-hcaptcha.short.registration.P1";
    web_app_message(answer, sizeof answer - 1, now);
    now = wait_ms(s, now, 100);
    CHECK(s->app[0] == &messages_app && !s->app[1]);
    CHECK(did("answer 0 1 signalcaptcha:"));
    now = wait_ms(s, now, 2000);
    frame(s, "chats-code", now);
    now = wait_ms(s, now, 1000);
    // Leaving the page doesn't stop it, since the owner may have to look elsewhere.
    keys(s, "e");
    start(s);
    keys(s, "u");
    frame(s, "chats-unfinished", now);
    keys(s, "o");
    frame(s, "chats-code-again", now);
    now = wait_ms(s, now, 9000);
    CHECK(account(TALK_SIGNAL).link == TALK_IN);
    frame(s, "chats", now);

    // Later Signal asks again, before a message goes to somebody new. It can wait, and comes when Messages is opened again.
    keys(s, "e");
    fake_talk_word("asks");
    now = wait_ms(s, now, 100);
    CHECK(notice_count());
    start(s);
    frame(s, "chats-asks", now);
    keys(s, "b");
    frame(s, "chats", now);
    start(s);
    keys(s, "o");
    CHECK(s->app[0] == &web_app && account(TALK_SIGNAL).link == TALK_IN);
    web_app_message(answer, sizeof answer - 1, now);
    now = wait_ms(s, now, 100);
    CHECK(s->app[0] == &messages_app && account(TALK_SIGNAL).link == TALK_IN && !notice_count());
    frame(s, "chats", now);

    // Telegram from the settings: a code that may be wrong, another way, and a password
    fake_talk_link(TALK_TELEGRAM, TALK_OUT, TALK_FINE);
    start(s);
    frame(s, "chats-one", now);
    keys(s, "uodo");
    frame(s, "chats-telegram", now);
    keys(s, "b");
    frame(s, "chats-settings-out", now);
    keys(s, "o07700900811o");
    now = wait_ms(s, now, 2000);
    CHECK(account(TALK_TELEGRAM).way == TALK_BY_APP);
    frame(s, "chats-telegram-code", now);
    keys(s, "00000o");
    CHECK(account(TALK_TELEGRAM).trouble == TALK_WRONG);
    frame(s, "chats-telegram-wrong", now);
    keys(s, "bbbbb");
    now = wait_ms(s, now, 50000);
    frame(s, "chats-telegram-wait", now);
    keys(s, ">");
    CHECK(account(TALK_TELEGRAM).way == TALK_BY_TEXT);
    frame(s, "chats-telegram-text", now);
    keys(s, "27201o");
    now = wait_ms(s, now, 2000);
    CHECK(account(TALK_TELEGRAM).step == TALK_PASSWORD);
    frame(s, "chats-password", now);
    keys(s, "2o");
    now = wait_ms(s, now, 2000);
    CHECK(account(TALK_TELEGRAM).link == TALK_IN);
    static const char *const steps[] = { "pin", "name" };
    for (int i = 0; i < 2; ++i) {
        char name[32];
        fake_talk_all(TALK_OUT, TALK_FINE);
        fake_talk_word(steps[i]);
        start(s);
        keys(s, "uo");
        snprintf(name, sizeof name, "chats-%s", steps[i]);
        frame(s, name, now);
        keys(s, "bb");
        CHECK(account(TALK_SIGNAL).link == TALK_OUT);
    }
    fake_talk_start(now);
}

static void lists(struct phone *s)
{
    struct talk_chat c;
    start(s);
    frame(s, "chats", now);
    CHECK(talk_chats(false, NULL, 0, &c) && c.id == FAKE_TALK_MUM && c.pinned && talk_unread() == 2);
    // A message moves its chat up. The choice stays with the chat that it was on.
    keys(s, "ddd");
    fake_talk_text(FAKE_TALK_SAM, NULL, "Tomorrow then");
    now = wait_ms(s, now, 100);
    frame(s, "chats-moved", now);
    CHECK(talk_chats(false, NULL, 1, &c) && c.id == FAKE_TALK_SAM && talk_unread() == 3);
    keys(s, "o");
    frame(s, "chats-chat", now);
    CHECK(talk_unread() == 3); // Alex's chat was open already, so nothing of it was new
    keys(s, "buuuuuo");       // Up over the first one: the settings
    frame(s, "chats-settings", now);
    CHECK(talk_choice(TALK_STAY) == 0);
    keys(s, "ddo");
    CHECK(talk_choice(TALK_STAY) == 1);
    frame(s, "chats-settings-sometimes", now);
    keys(s, "o");
    CHECK(talk_choice(TALK_STAY) == 2);
    frame(s, "chats-settings-open", now);
    keys(s, "odododo");
    CHECK(talk_choice(TALK_STAY) == 0 && talk_choice(TALK_LOAD) == 2 && !talk_choice(TALK_RECEIPTS) && !talk_choice(TALK_GROUPS));
    frame(s, "chats-settings-end", now);
    keys(s, "do");
    frame(s, "chats-tidy", now);
    keys(s, "bdo");
    frame(s, "chats-sign-out", now);
    keys(s, "bdo");
    frame(s, "chats-sign-out-telegram", now);
    keys(s, "bb");
    keys(s, "uo");
    frame(s, "chats-stars", now);
    CHECK(talk_starred_count() == 1);
    keys(s, "o");
    frame(s, "chats-star", now);
    keys(s, "buo");
    frame(s, "chats-archive", now);
    keys(s, "b");
    for (int i = 0; i < 3; ++i) {
        static const char *const names[] = { "chats-offline", "chats-connecting", "chats" };
        fake_talk_online((enum talk_online)i);
        frame(s, names[i], now);
    }
}

static void writing(struct phone *s)
{
    struct talk_message m;
    char draft[TALK_TEXT];
    chat(s, FAKE_TALK_ALEX);
    // A digit begins to write, and leaving keeps the draft.
    keys(s, "2");
    frame(s, "chats-write", now);
    keys(s, "e");
    talk_draft(FAKE_TALK_ALEX, draft);
    CHECK(*draft && s->page == HOME);
    frame(s, "home", now);
    chat(s, FAKE_TALK_ALEX);
    keys(s, "o");
    keys(s, "o");
    m = newest(FAKE_TALK_ALEX);
    CHECK(!strcmp(m.text, draft) && !*m.from && m.state == TALK_SENDING);
    talk_draft(FAKE_TALK_ALEX, draft);
    CHECK(!*draft);
    // It can be changed for a while. The other one writes and answers.
    keys(s, "u>");
    frame(s, "chats-options", now);
    now = wait_ms(s, now, 2000);
    keys(s, "b");
    frame(s, "chats-typing", now);
    now = wait_ms(s, now, 4000);
    m = newest(FAKE_TALK_ALEX);
    CHECK(!strncmp(m.text, "Sounds good", 11));
    frame(s, "chats-answer", now);
    keys(s, ">dddo"); // Reply, Forward, Keep with a star, Edit
    frame(s, "chats-edit", now);
    now = wait_ms(s, now, 2000);
    keys(s, "2o");
    CHECK(did("edit ") && talk_message(FAKE_TALK_ALEX, 1, &m) && m.edited);
    frame(s, "chats-edited", now);
    // Reply to what was chosen, and a reaction by its digit
    keys(s, "o");
    frame(s, "chats-reply", now);
    keys(s, "b<");
    frame(s, "chats-react", now);
    keys(s, "2");
    CHECK(did("react \u2764"));
    keys(s, "<*");
    frame(s, "chats-react-more", now);
    keys(s, "o");
    CHECK(did("react ") && !did("react \u2764"));
    // Deleting asks first.
    keys(s, ">uuo");
    frame(s, "chats-delete", now);
    keys(s, "o");
    CHECK(did("delete 1") && talk_message(FAKE_TALK_ALEX, 1, &m) && m.type == TALK_DELETED);
    frame(s, "chats-deleted", now);
    // A message that can't go says so, and OK tries again.
    fake_talk_online(TALK_OFFLINE);
    chat(s, FAKE_TALK_JAMIE);
    keys(s, "o");
    keys(s, "o");
    frame(s, "chats-empty", now);
    now = wait_ms(s, now, 4000);
    fake_talk_online(TALK_ONLINE);
}

static void kinds(struct phone *s)
{
    struct talk_audio a;
    struct talk_poll poll;
    struct talk_message m;
    chat(s, FAKE_TALK_MUM);
    keys(s, "uuu"); // A photo that isn't here yet
    CHECK(chat_chosen(&m) && m.type == TALK_PHOTO && m.file == TALK_NOT_HERE);
    frame(s, "chats-load", now);
    keys(s, "o");
    CHECK(chat_chosen(&m) && m.file == TALK_COMING);
    frame(s, "chats-loading", now);
    now = wait_ms(s, now, 4000);
    CHECK(chat_chosen(&m) && m.file == TALK_HERE);
    keys(s, "o");
    frame(s, "chats-photo", now);
    keys(s, "orrd");
    frame(s, "chats-photo-closer", now);
    keys(s, "b");

    chat(s, FAKE_TALK_FOOTBALL);
    frame(s, "chats-group", now);
    while (chat_chosen(&m) ? m.type != TALK_VIDEO : true) keys(s, "u");
    keys(s, "o");
    CHECK(messages_film());
    frame(s, "chats-film", now);
    talk_audio(&a);
    int ms = a.ms;
    keys(s, "r");
    talk_audio(&a);
    CHECK(a.ms > ms + 5000);
    // Held, it goes on, and waits before the end.
    hold_ms(s, HS_RIGHT, 12000, now);
    talk_audio(&a);
    CHECK(messages_film() && a.ms >= a.length - ARROWS_END_MS && a.ms < a.length);
    hold_ms(s, HS_LEFT, 12000, now);
    talk_audio(&a);
    CHECK(messages_film() && a.ms < 3000);
    keys(s, ">");
    frame(s, "chats-film-turned", now);
    keys(s, "o");
    CHECK(!messages_film());
    keys(s, "bb");

    chat(s, FAKE_TALK_FLAT);
    while (chat_chosen(&m) ? m.type != TALK_POLL : true) keys(s, "u");
    frame(s, "chats-poll", now);
    keys(s, "o");
    frame(s, "chats-vote", now);
    keys(s, "o");
    CHECK(talk_poll(m.id, &poll) && poll.option[0].mine && !poll.option[1].mine);
    frame(s, "chats-voted", now);

    // A voice message of one's own: dropped, heard again, sent
    chat(s, FAKE_TALK_RILEY);
    keys(s, "<");
    frame(s, "chats-record", now);
    CHECK(messages_sound());
    keys(s, "b");
    CHECK(did("drop"));
    keys(s, "<");
    now = wait_ms(s, now, 3000);
    keys(s, "o");
    talk_audio(&a);
    CHECK(a.recorded && a.length >= 3000);
    CHECK(!messages_sound());
    frame(s, "chats-recorded", now);
    keys(s, "o");
    CHECK(newest(FAKE_TALK_RILEY).type == TALK_VOICE);
    keys(s, "uuo");
    frame(s, "chats-voice", now);
    talk_audio(&a);
    CHECK(a.message && !a.paused);
    keys(s, "e"); // Nothing plays on after the End key
    talk_audio(&a);
    CHECK(!a.message);

    // A document opens in the Tool for it and comes back here.
    chat(s, FAKE_TALK_ALEX);
    while (chat_chosen(&m) ? m.type != TALK_FILE : true) keys(s, "u");
    keys(s, "o");
    now = wait_ms(s, now, 4000);
    frame(s, "chats-file", now);
    while (chat_chosen(&m) ? m.type != TALK_PLACE : true) keys(s, "d");
    frame(s, "chats-place", now);
}

static void sending(struct phone *s)
{
    struct talk_message m;
    // Options on the field are about the chat, and the first one is what can be sent.
    chat(s, FAKE_TALK_JAMIE);
    keys(s, ">");
    frame(s, "chats-chat-options", now);
    keys(s, "o");
    frame(s, "chats-send", now);
    keys(s, "o");
    frame(s, "chats-camera", now);
    keys(s, "b>oo");
    keys(s, "o");
    frame(s, "chats-caption", now);
    keys(s, "4");
    frame(s, "chats-caption-letter", now);
    keys(s, "o");
    m = newest(FAKE_TALK_JAMIE);
    CHECK(did("photo G") && m.type == TALK_PHOTO && !strcmp(m.text, "G"));
    frame(s, "chats-photo-sent", now);
    keys(s, ">oo>");
    now = wait_ms(s, now, 2000);
    frame(s, "chats-filming", now);
    keys(s, "o");
    frame(s, "chats-film-caption", now);
    now = wait_ms(s, now, 500);
    keys(s, "o");
    CHECK(newest(FAKE_TALK_JAMIE).type == TALK_VIDEO);
    if (media_test) { // The Gallery's pictures are made up
        keys(s, ">odo");
        os_draw(s, now); // It looks for them once it's on the screen.
        now = wait_ms(s, now, 100);
        frame(s, "chats-pick", now);
        keys(s, "o");
        now = wait_ms(s, now, 500);
        frame(s, "chats-picked", now);
        keys(s, "b");
    }

    keys(s, ">oddo");
    frame(s, "chats-gifs-wait", now);
    now = wait_ms(s, now, 1500);
    frame(s, "chats-gifs", now);
    keys(s, "228");
    now = wait_ms(s, now, 4000);
    CHECK(did("gifs "));
    frame(s, "chats-gifs-found", now);
    keys(s, "ro");
    CHECK(did("gif 1") && newest(FAKE_TALK_JAMIE).type == TALK_GIF);
    frame(s, "chats-gif-sent", now);

    keys(s, ">odddo");
    frame(s, "chats-where", now);
    if (fake_device_place) {
        struct device_position here = { .latitude = 53.4794, .longitude = -2.2453, .accuracy = 12, .time = wall_clock(now)/1000 };
        fake_device_place(&here);
        now = wait_ms(s, now, 1000);
        frame(s, "chats-here", now);
        keys(s, "o");
        fake_device_place(NULL);
        CHECK(did("place 53.479 -2.245") && newest(FAKE_TALK_JAMIE).type == TALK_PLACE);
    } else keys(s, "b");
    keys(s, ">ouo");
    frame(s, "chats-person", now);
    keys(s, "o");
    CHECK(newest(FAKE_TALK_JAMIE).type == TALK_PERSON);
    frame(s, "chats-person-sent", now);

    // Forwarding goes to the other chat.
    keys(s, "u>do");
    frame(s, "chats-forward", now);
    keys(s, "o");
    CHECK(did("forward "));
}

static void finding(struct phone *s)
{
    struct talk_chat c;
    struct talk_info info;
    // By number: one that is nowhere can still have a text.
    start(s);
    keys(s, ">");
    frame(s, "chats-new", now);
    keys(s, "07700900000o");
    frame(s, "chats-searching", now);
    now = wait_ms(s, now, 3000);
    frame(s, "chats-not-there", now);
    keys(s, "o");
    frame(s, "chats-by-text", now);
    CHECK(messages_app.typing() && talk_by_key("=07700900000") == talk_text_chat("07700 900000"));
    keys(s, "bb");
    // Somebody known is written to where that was done last.
    CHECK(talk_latest("07700900142") == FAKE_TALK_ALEX);
    fake_phone_text("07700 900142", "No internet here");
    now = wait_ms(s, now, 100);
    int64_t alex = talk_text_chat("07700900142");
    CHECK(talk_latest("07700900142") == alex && talk_chat(alex, &c) && c.unread);
    keys(s, ">07700900142o");
    frame(s, "chats-latest", now);
    CHECK(talk_chat(alex, &c) && !c.unread);
    // Sam's newest chat is in Telegram, and the options lead to the other ways.
    keys(s, "b>07700900555o");
    frame(s, "chats-sam", now);
    keys(s, ">ddddo");
    now = wait_ms(s, now, 3000);
    frame(s, "chats-sam-ways", now);
    keys(s, "o");
    frame(s, "chats-sam-signal", now);
    keys(s, "b");
    // A new group
    keys(s, "b>o");
    frame(s, "chats-which", now);
    keys(s, "o");
    frame(s, "chats-invite", now);
    keys(s, "odod");
    frame(s, "chats-invited", now);
    keys(s, ">");
    frame(s, "chats-group-name", now);
    keys(s, "2o");
    CHECK(did("group 0 A 2"));
    now = wait_ms(s, now, 2000);
    frame(s, "chats-group-new", now);
    keys(s, ">do");
    frame(s, "chats-group-own", now);
    int id = 0;
    for (int i = 0; talk_chats(false, NULL, i, &c); ++i) if (!strcmp(c.name, "A")) id = (int)c.id;
    CHECK(id && talk_info(id, &info) && info.members == 3 && info.admin);
    keys(s, "dddd>");
    frame(s, "chats-take-out", now);
    keys(s, "o");
    CHECK(did("remove ") && talk_info(id, &info) && info.members == 2);
    keys(s, "uuuo22o");
    frame(s, "chats-group-renamed", now);
}

static void about(struct phone *s)
{
    struct talk_chat c;
    struct talk_info info;
    chat(s, FAKE_TALK_ALEX);
    keys(s, ">dddo"); // Send, Call, Video call, Details
    frame(s, "chats-info", now);
    keys(s, "o");
    CHECK(talk_info(FAKE_TALK_ALEX, &info) && info.vanish == 86400);
    keys(s, "ooo");
    CHECK(talk_info(FAKE_TALK_ALEX, &info) && !info.vanish);
    keys(s, "do");
    frame(s, "chats-safety", now);
    keys(s, "bdo");
    frame(s, "chats-block", now);
    keys(s, "o");
    CHECK(talk_info(FAKE_TALK_ALEX, &info) && info.blocked);
    frame(s, "chats-blocked", now);
    keys(s, "o");
    CHECK(talk_info(FAKE_TALK_ALEX, &info) && !info.blocked);
    keys(s, "b>dddddo>");
    CHECK(talk_chat(FAKE_TALK_ALEX, &c) && c.muted);
    frame(s, "chats-muted", now);
    keys(s, "dddddo>");
    CHECK(talk_chat(FAKE_TALK_ALEX, &c) && !c.muted);
    keys(s, "uo");
    frame(s, "chats-clear", now);
    keys(s, "bb");

    chat(s, FAKE_TALK_FOOTBALL);
    keys(s, ">do");
    frame(s, "chats-people", now);
    keys(s, ">");
    frame(s, "chats-leave", now);
    keys(s, "ob");
    CHECK(talk_chat(FAKE_TALK_FOOTBALL, &c) && c.closed);
    frame(s, "chats-left", now);
}

// Calls are on the same screen as those of the phone network.
static void calling(struct phone *s)
{
    struct talk_call c;
    chat(s, FAKE_TALK_ALEX);
    keys(s, "c");
    CHECK(did("dial 3 0") && talk_call(&c) && c.state == TALK_CALLING);
    frame(s, "chats-calls", now);
    now = wait_ms(s, now, 1500);
    frame(s, "chats-calls-there", now);
    now = wait_ms(s, now, 4000);
    CHECK(talk_call(&c) && c.state == TALK_TALKS && s->call == CONNECTED);
    CHECK(fake_device.call_audio == 1 && fake_device.route == DEVICE_EARPIECE);
    keys(s, "<o");
    now = wait_ms(s, now, 100);
    CHECK(talk_call(&c) && c.muted && c.route == ROUTE_SPEAKER && fake_device.route == DEVICE_SPEAKER);
    frame(s, "chats-talks", now);
    keys(s, "e");
    frame(s, "chats-hung-up", now);
    now = wait_ms(s, now, 3000);
    CHECK(!talk_call(&c) && s->call == IDLE && newest(FAKE_TALK_ALEX).type == TALK_CALL && fake_device.call_audio == 0);
    frame(s, "chats-called", now);

    keys(s, ">ddo");
    CHECK(did("dial 3 1"));
    frame(s, "chats-video-calls", now);
    now = wait_ms(s, now, 6000);
    // Nobody sees the owner before the owner says so.
    CHECK(talk_call(&c) && c.video && !c.camera);
    frame(s, "chats-video-blind", now);
    keys(s, ">");
    CHECK(talk_call(&c) && c.camera);
    frame(s, "chats-video", now);
    keys(s, "e");
    now = wait_ms(s, now, 3000);

    // One that comes: declined, missed, and answered
    fake_talk_ring(FAKE_TALK_SAM, false);
    now = wait_ms(s, now, 1000);
    CHECK(s->call == RINGING && fake_device.call_audio == 0); // The ring tone has the loudspeaker.
    frame(s, "chats-rings", now);
    keys(s, "<");
    now = wait_ms(s, now, 3000);
    fake_talk_ring(FAKE_TALK_SAM, false);
    now = wait_ms(s, now, 1000);
    fake_talk_gone();
    now = wait_ms(s, now, 2500);
    frame(s, "chats-missed", now);
    fake_talk_ring(FAKE_TALK_ALEX, true);
    now = wait_ms(s, now, 1000);
    frame(s, "chats-rings-video", now);
    keys(s, "o");
    CHECK(talk_call(&c) && c.video && !c.camera);
    now = wait_ms(s, now, 1500);
    // The phone network rings into it. Answering that ends the other one.
    fake_phone_ring("07700900317");
    now = wait_ms(s, now, 1000);
    frame(s, "chats-second", now);
    keys(s, "o");
    now = wait_ms(s, now, 1000);
    CHECK(talk_call(&c) && c.state == TALK_OVER && s->call == CONNECTED);
    keys(s, "e");
    now = wait_ms(s, now, 4000);
    CHECK(s->call == IDLE);

    // They stand in Recents with the others, newest first, and are called back the same way.
    os_leave_apps(s);
    keys(s, "c");
    frame(s, "recents-chats", now);
    keys(s, "ddc");
    CHECK(did("dial 7 0"));
    keys(s, "e");
    now = wait_ms(s, now, 3000);
    keys(s, "o");
    frame(s, "recent-chat", now);
    int past = talk_past_calls(), before = phone_record_count();
    keys(s, "do");
    CHECK(s->app[0] == &messages_app);
    keys(s, "bddoo");
    CHECK(talk_past_calls() == past - 1 && phone_record_count() == before);

    // A person in Contacts can be called wherever they were met.
    os_leave_apps(s);
    os_open(s, tool_find("contacts"), now);
    keys(s, "o");
    frame(s, "contact-chats", now);
    keys(s, "ddo");
    CHECK(did("dial 3 0"));
    frame(s, "contact-chats-calls", now);
    keys(s, "e");
    now = wait_ms(s, now, 3000);
}

// What arrives elsewhere is announced, and nothing tells of the chat in front.
static void arriving(struct phone *s)
{
    os_leave_apps(s);
    s->page = HOME;
    now = wait_ms(s, now, 8000);
    int before = talk_unread();
    CHECK(notices_due(now) == APP_IDLE);
    fake_talk_text(FAKE_TALK_ALEX, NULL, "Are you there?");
    now = wait_ms(s, now, 100);
    frame(s, "chats-banner", now);
    CHECK(talk_unread() == before + 1 && notices_due(now) != APP_IDLE && notices_news());
    now = wait_ms(s, now, 8000);
    chat(s, FAKE_TALK_ALEX);
    now = wait_ms(s, now, 100);
    CHECK(talk_unread() == before);
    frame(s, "chats-read", now);
    fake_talk_text(FAKE_TALK_ALEX, NULL, "Good");
    now = wait_ms(s, now, 100);
    frame(s, "chats-read-more", now);
    CHECK(talk_unread() == before && notices_due(now) == APP_IDLE);
    now = wait_ms(s, now, 8000);
    // Another phone took the number. The chats are gone at once.
    fake_talk_all(TALK_OUT, TALK_ENDED);
    now = wait_ms(s, now, 100);
    frame(s, "chats-lost", now);
    fake_talk_start(now);
    os_leave_apps(s);
    s->page = HOME;
}

void messages_test(void)
{
    int64_t offset = fake_wall_offset;
    struct phone s = { .page = HOME };
    now = 1000;
    fake_wall_offset = 1798824600000; // Friday 1 January 2027, 17:30
    fake_phone_start(now);
    fake_talk_start(now);
    fake_talk_all(TALK_OUT, TALK_FINE);
    sizes();
    signs();
    links();
    reading_texts(&s);
    writing_texts(&s);
    failing_texts(&s);
    keeping_texts(&s);
    linked(&s);
    odd(&s);
    long_draft(&s);
    fake_phone_start(now);
    visiting(&s);
    looks(&s);
    notices_hide();
    fake_wall_offset = offset;

    now = 89000000;
    fake_phone_start(now);
    fake_talk_start(now);
    joining(&s);
    lists(&s);
    writing(&s);
    kinds(&s);
    sending(&s);
    finding(&s);
    about(&s);
    calling(&s);
    arriving(&s);
    fake_phone_start(0);
    puts("OPENFLIP_MESSAGES_OK");
}
