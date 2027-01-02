#include "test.h"
#include "notices.h"
#include "phone/fake.h"
#include "platform.h"
#include "settings.h"
#include "tools/messages.h"
#include <lvgl.h>
#include <string.h>

static int64_t now;
static void keys(struct phone *s, const char *k)
{
    press(s, k, now);
    now = wait_ms(s, now + 400*(int64_t)strlen(k), 100);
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

static unsigned show(struct phone *s, const char *number, const char *name)
{
    os_leave_apps(s);
    s->page = HOME;
    CHECK(os_open(s, tool_find("messages"), now));
    messages_app.show(number);
    return frame(s, name, now);
}

static void reading(struct phone *s)
{
    struct sms m;
    CHECK(os_open(s, tool_find("messages"), now));
    frame(s, "messages", now);
    CHECK(phone_unread() == 1);
    keys(s, "o");
    frame(s, "messages-thread", now);
    CHECK(!phone_unread());
    // Another one from the same person, while it's in front: read at once and
    // no line over the page. One from somebody else does show its line.
    fake_phone_text("+447700900142", "Nearly there.");
    now = wait_ms(s, now, 100);
    unsigned two = frame(s, "messages-arrived", now);
    CHECK(!phone_unread() && notices_due(now) == APP_IDLE && thread_chosen(&m) && !strcmp(m.text, "Nearly there."));
    fake_phone_text("07700 900468", "Hello");
    now = wait_ms(s, now, 100);
    CHECK(frame(s, "messages-banner", now) != two && phone_unread() == 1);
    now = wait_ms(s, now, 6000);
    // The choice stays where it is. Back returns to the same row.
    keys(s, "u");
    CHECK(thread_chosen(&m) && !strncmp(m.text, "On my way", 9));
    fake_phone_text("07700 900142", "Here.");
    now = wait_ms(s, now, 100);
    frame(s, "messages-kept", now);
    CHECK(thread_chosen(&m) && !strncmp(m.text, "On my way", 9) && phone_unread() == 1);
    keys(s, "bb");
    CHECK(s->page == HOME);
}

static void writing(struct phone *s)
{
    char draft[PHONE_TEXT];
    struct sms m;
    CHECK(os_open(s, tool_find("messages"), now));
    // A new number. Back keeps the letter in hand too, and so does End.
    keys(s, ">");
    frame(s, "messages-to", now);
    keys(s, "253");
    frame(s, "messages-filter", now);
    keys(s, ">>>");
    CHECK(os_typing(s) && os_key(s, HS_DIGIT_0, now) && os_key(s, HS_HOLD_0, now));
    keys(s, "447700900777o");
    CHECK(!os_key(s, HS_OK, now - 400)); // The same press again
    keys(s, "4");
    press(s, "4<", now + 1000);
    phone_draft("07700 900777", draft);
    CHECK(!strcmp(draft, "Gg") && !phone_sms_count("07700 900777"));
    now = wait_ms(s, now, 1000);
    frame(s, "messages-draft", now);
    keys(s, "o");
    frame(s, "messages-draft-only", now);
    keys(s, "o");
    press(s, "4e", now);
    phone_draft("07700 900777", draft);
    CHECK(s->page == HOME && !strcmp(draft, "Ggg") && !phone_sms_count("07700 900777"));

    // Another one comes meanwhile. What is typed stays, and its line shows.
    CHECK(os_open(s, tool_find("messages"), now));
    keys(s, "oo");
    fake_phone_text("07700 900777", "Who is this?");
    now = wait_ms(s, now, 200);
    frame(s, "messages-meanwhile", now);
    CHECK(phone_unread());
    // Without a network nothing leaves and nothing is lost.
    fake_phone_signal(-1);
    keys(s, "o");
    frame(s, "messages-no-network", now);
    CHECK(notices_due(now) == APP_IDLE);
    CHECK(phone_sms_count("07700 900777") == 1);
    fake_phone_sim(PHONE_SIM_ABSENT);
    keys(s, "o");
    frame(s, "messages-no-sim", now);
    fake_phone_sim(PHONE_SIM_READY);
    keys(s, "o");
    frame(s, "messages-sending", now);
    phone_draft("07700 900777", draft);
    CHECK(!*draft && thread_chosen(&m) && m.state == SMS_SENDING && !strcmp(m.text, "Ggg") && phone_unread() == 1);
    now = wait_ms(s, now, 4000);
    CHECK(thread_chosen(&m) && m.state == SMS_DELIVERED);
    frame(s, "messages-delivered", now);
    now = wait_ms(s, now, 6000); // An answer
    CHECK(thread_chosen(&m) && m.state == SMS_RECEIVED);
    // Spaces alone are no text.
    keys(s, "o0o");
    CHECK(phone_sms_count("07700 900777") == 3);
    frame(s, "messages-blank", now);
    keys(s, "<");
    phone_draft("07700 900777", draft);
    CHECK(!*draft);
    os_leave_apps(s);
}

static void failing(struct phone *s)
{
    struct sms m;
    CHECK(phone_sms_send(FAKE_PHONE_LOST, "Running late, sorry"));
    now = wait_ms(s, now, 2000);
    CHECK(os_open(s, tool_find("messages"), now));
    frame(s, "messages-failed-list", now);
    keys(s, "o");
    frame(s, "messages-failed", now);
    CHECK(thread_chosen(&m) && m.state == SMS_FAILED);
    keys(s, ">");
    frame(s, "messages-options", now);
    fake_phone_sim(PHONE_SIM_ABSENT);
    keys(s, "o");
    CHECK(thread_chosen(&m) && m.state == SMS_FAILED);
    fake_phone_sim(PHONE_SIM_READY);
    keys(s, ">");
    keys(s, "o");
    CHECK(thread_chosen(&m) && m.state == SMS_SENDING);
    now = wait_ms(s, now, 8000);
    // Back is always safe.
    keys(s, ">uuo");
    frame(s, "messages-delete-one", now);
    keys(s, "bbb");
    CHECK(phone_sms_count(FAKE_PHONE_LOST) == 1);
    keys(s, "o>uo");
    frame(s, "messages-delete-all", now);
    keys(s, "o");
    CHECK(!phone_sms_count(FAKE_PHONE_LOST) && s->app[0] == &messages_app);
    frame(s, "messages-deleted", now);
    os_leave_apps(s);
    CHECK(!notice_count());
}

// Draws no more than what is in view, however long a text or a thread is.
static void light(struct phone *s, const char *name)
{
    int before = fake_phone_reads;
    frame(s, name, now);
    CHECK(lv_obj_get_child_count(lv_screen_active()) < 40 && fake_phone_reads - before <= 12);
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
    struct sms m;
    const char *number = "07700 900321";
    memset(text, 'W', PHONE_TEXT - 1);
    fake_phone_text(number, text);
    show(s, number, "messages-word");
    scroll(s, HS_DOWN, "messages-word-end");
    *text = 0;
    for (int i = 0; strlen(text) < PHONE_TEXT - 40; ++i) sprintf(text + strlen(text), "%d. Bring milk and bread\n", i + 1);
    fake_phone_text(number, text);
    show(s, number, "messages-lines");
    scroll(s, HS_DOWN, "messages-lines-end");
    scroll(s, HS_UP, "messages-lines-start");

    fake_phone_text("07700 900322", "Cze\u015b\u0107, \u017c\u00f3\u0142w \U0001f44d\U0001f3fd \u041f\u0440\u0438\u0432\u0435\u0442 \U0001f468\u200d\U0001f469\u200d\U0001f467 <3 \U0001f602");
    fake_phone_text("07700 900322", "");
    show(s, "07700 900322", "messages-signs");

    // Nobody to answer. The keys say so instead of doing nothing.
    fake_phone_text("INFO", "Your parcel arrives tomorrow.");
    now = wait_ms(s, now, 6000);
    show(s, "INFO", "messages-sender");
    keys(s, "o");
    frame(s, "messages-no-reply", now);
    CHECK(s->app[0] == &messages_app && !s->call);
    keys(s, ">");
    frame(s, "messages-sender-options", now);
    fake_phone_text("", "Hello?");
    show(s, "", "messages-private");
    CHECK(phone_sms_count("") == 1);

    // Two hundred, and the newest first.
    for (int i = 0; i < 200; ++i) {
        sprintf(text, "Number %d", i);
        fake_phone_text(number, text);
        now += 7*60000;
        phone_update(now);
    }
    show(s, number, "messages-many");
    CHECK(thread_chosen(&m) && !strcmp(m.text, "Number 199"));
    scroll(s, HS_UP, "messages-many-start");
    CHECK(thread_chosen(&m) && !strcmp(m.text, "Number 0"));
    // Gone while it's open.
    phone_sms_delete(m.id);
    now = wait_ms(s, now, 100);
    light(s, "messages-one-less");
    CHECK(thread_chosen(&m) && !strcmp(m.text, "Number 1"));
    phone_conversation_delete(number);
    now = wait_ms(s, now, 100);
    frame(s, "messages-gone", now);
    keys(s, ">");
    frame(s, "messages-gone-options", now);
    CHECK(!os_key(s, HS_RIGHT_SOFT, now));
    os_leave_apps(s);
}

// A draft of full length shows its end, also without a single space.
static void long_draft(struct phone *s)
{
    static char text[PHONE_TEXT], draft[PHONE_TEXT];
    for (int i = 0; i < PHONE_TEXT - 1; ++i) text[i] = (char)('a' + i / 100);
    phone_draft_save("07700 900323", text);
    show(s, "07700 900323", "messages-long-draft");
    keys(s, "o");
    unsigned full = frame(s, "messages-long-write", now);
    press(s, "4>>", now); // The letter in hand, then the last one
    CHECK(frame(s, "messages-long-write", now + 1000) != full);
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
    CHECK(os_key(s, HS_RIGHT_SOFT, now) && s->app[0] == &notices_app);
    keys(s, "o");
    CHECK(s->app[0] == &messages_app && s->app[1] == &notices_app);
    frame(s, "messages-from-notices", now);
    keys(s, "b");
    CHECK(s->app[0] == &notices_app && !phone_unread());
    os_leave_apps(s);
    show(s, "020 7946 0300", "messages-first");
    CHECK(messages_app.typing());
    CHECK(os_key(s, HS_LEFT_SOFT, now) && !s->app[0]);
}

static void looks(struct phone *s)
{
    static const char *const names[] = { "matrix", "one-bit", "minimal" };
    for (int i = 0; i < 2*UI_THEMES; ++i) {
        char name[48];
        setting_set(SET_theme, i % UI_THEMES);
        setting_set(SET_large_text, i >= UI_THEMES);
        snprintf(name, sizeof name, "messages-%s%s", names[i % UI_THEMES], i < UI_THEMES ? "" : "-large");
        show(s, "07700 900317", name);
    }
    settings_reset();
    os_leave_apps(s);
}

void messages_test(void)
{
    int64_t offset = fake_wall_offset;
    struct phone s = { .page = HOME };
    now = 1000;
    fake_wall_offset = 1798824600000; // Friday 1 January 2027, 17:30
    fake_phone_start(now);
    sizes();
    signs();
    reading(&s);
    writing(&s);
    failing(&s);
    odd(&s);
    long_draft(&s);
    fake_phone_start(now);
    visiting(&s);
    looks(&s);
    notices_hide();
    fake_wall_offset = offset;
    fake_phone_start(0);
    puts("OPENFLIP_MESSAGES_OK");
}
