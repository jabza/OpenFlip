// Calls and the Tools around them: who can be called, from where, and what the
// lid, the lock and a locked SIM change.
#include "test.h"
#include "lock.h"
#include "device/fake.h"
#include "hardware.h"
#include "phone/fake.h"
#include "platform.h"
#include "settings.h"
#include "tools/contacts.h"
#include <string.h>

static struct phone_call call[PHONE_CALLS];
static int calls(void) { return phone_calls(call); }

static int64_t start(struct phone *s)
{
    static int64_t begin = 100000000; // Later than any other test
    begin += 1000000;
    *s = (struct phone){ .page = HOME };
    fake_phone_start(begin);
    return wait_ms(s, begin, 1000);
}

static int64_t hang_up(struct phone *s, int64_t now)
{
    while (s->call) {
        os_key(s, HS_END, now);
        now = wait_ms(s, now, 500);
    }
    return now;
}

// Keys, and a moment for the phone to act on them.
static int64_t keys(struct phone *s, const char *text, int64_t now)
{
    press(s, text, now);
    return wait_ms(s, now, 100);
}

static int64_t incoming(struct phone *s, const char *number, int64_t now)
{
    fake_phone_ring(number);
    return wait_ms(s, now, 600);
}

static void answering(void)
{
    struct phone s;
    int64_t now = start(&s);
    // The key that was on its way to another screen neither answers nor declines.
    CHECK(ring(&s, "07700 900142", now) && s.call == RINGING && fake_alert == ALERT_RING);
    CHECK(!os_key(&s, HS_OK, now + 100) && !os_key(&s, HS_LEFT_SOFT, now + 100) && calls() && call->state == CALL_INCOMING);
    now = wait_ms(&s, now, 600);
    // A volume key only silences this call.
    CHECK(os_key(&s, HS_VOLUME_DOWN, now) && !fake_alert && s.call == RINGING);
    frame(&s, "call-silenced", now);
    // Still held when the caller gives up, it isn't meant for the volume.
    os_again = true;
    CHECK(!os_key(&s, HS_VOLUME_DOWN, now) && !os_key(&s, HS_VOLUME_DOWN, now));
    os_again = false;
    CHECK(os_key(&s, HS_CALL, now) && calls() && call->state == CALL_ACTIVE);
    CHECK(os_next(&s, now + 200) == now + 1000);

    // Each key says what it does next, and the lid doesn't end a call on speaker.
    press(&s, "<o12#", now);
    CHECK(phone_audio().muted && phone_audio().route == ROUTE_SPEAKER && !strcmp(fake_phone_tones(), "12#"));
    frame(&s, "call-speaker", now);
    CHECK(os_key(&s, HS_CLOSED, now) && calls() && call->state == CALL_ACTIVE);
    frame(&s, "cover-active", now);
    os_key(&s, HS_OPENED, now);
    press(&s, "o", now);
    CHECK(phone_audio().route == ROUTE_EARPIECE && os_key(&s, HS_CLOSED, now));
    CHECK(calls() && call->state == CALL_ENDED && !call->end);
    now = wait_ms(&s, now, 2500);
    CHECK(!s.call);
    os_key(&s, HS_OPENED, now);

    // Closed: silence without declining. Opening doesn't answer.
    os_key(&s, HS_CLOSED, now);
    now = incoming(&s, "07700 900888", now);
    unsigned named = frame(&s, "cover-ringing", now);
    CHECK(fake_alert == ALERT_RING && !os_key(&s, HS_OK, now) && os_key(&s, HS_VOLUME_UP, now) && !fake_alert);
    setting_set(SET_cover_names, 0);
    CHECK(frame(&s, "cover-unnamed", now) != named);
    setting_set(SET_cover_names, 1);
    os_key(&s, HS_OPENED, now);
    CHECK(calls() && call->state == CALL_INCOMING);
    CHECK(os_key(&s, HS_LEFT_SOFT, now));
    now = wait_ms(&s, now, 2500);
    CHECK(!s.call && phone_missed() == 1); // Declined isn't missed.
    // The next one rings again.
    now = incoming(&s, "07700 900888", now);
    CHECK(fake_alert == ALERT_RING);
    hang_up(&s, now);
    CHECK(!fake_alert);
}

static void two_calls(void)
{
    struct phone s;
    int64_t now = start(&s);
    now = incoming(&s, "07700 900142", now);
    press(&s, "o", now);
    now = incoming(&s, "020 7946 0112", now);
    CHECK(s.call == RINGING && fake_alert == ALERT_WAITING && call[0].state != CALL_ENDED);
    frame(&s, "call-second", now);
    // Declining keeps the first.
    press(&s, "<", now);
    CHECK(calls() == 2 && !fake_alert && call[0].state == CALL_ACTIVE && !strcmp(call[0].name, "Alex Morgan"));
    now = wait_ms(&s, now, 2500);
    now = incoming(&s, "020 7946 0112", now);
    press(&s, "o", now);
    CHECK(calls() == 2 && !strcmp(call[0].name, "Mum") && call[1].state == CALL_HELD);
    frame(&s, "call-held", now);
    now = keys(&s, "c", now);
    CHECK(calls() == 2 && !strcmp(call[0].name, "Alex Morgan"));
    // One press of End can arrive twice. It ends one call only.
    CHECK(os_key(&s, HS_END, now) && !os_key(&s, HS_POWER, now + 5));
    CHECK(calls() == 2 && call[0].state == CALL_HELD && call[1].state == CALL_ENDED);
    press(&s, "o", now + 1000);
    CHECK(calls() && call[0].state == CALL_ACTIVE);
    now = hang_up(&s, now + 2000);
    CHECK(s.page == HOME);
}

static void loudness(void)
{
    struct phone s;
    int64_t now = start(&s);
    now = incoming(&s, "07700 900142", now);
    now = keys(&s, "o", now);
    fake_device.volume[DEVICE_CALL] = 80;
    now = wait_ms(&s, now, 200);
    unsigned plain = frame(&s, "call-plain", now);
    for (int i = 0; i < 4; ++i) CHECK(os_key(&s, HS_VOLUME_UP, now + i));
    CHECK(fake_device.volume[DEVICE_CALL] == 100 && frame(&s, "call-volume", now + 4) != plain);
    CHECK(os_next(&s, now + 1999) <= now + 2003); // The bar goes by itself.
    for (int i = 0; i < 14; ++i) CHECK(os_key(&s, HS_VOLUME_DOWN, now + 10 + i));
    CHECK(fake_device.volume[DEVICE_CALL] == 10 && setting(SET_ring_volume) == 70);
    // Also with the lid closed, as long as the call goes on.
    press(&s, "o", now + 100);
    CHECK(!os_key(&s, HS_CLOSED, now + 200) || s.closed);
    CHECK(s.call == CONNECTED && os_key(&s, HS_VOLUME_UP, now + 300) && fake_device.volume[DEVICE_CALL] == 20);
    os_key(&s, HS_OPENED, now + 400);
    fake_device.volume[DEVICE_CALL] = DEVICE_UNKNOWN;
    now = wait_ms(&s, now + 400, 2100);
    CHECK(os_hardware.volume[DEVICE_CALL] < 0 && !os_key(&s, HS_VOLUME_UP, now)); // No sound card, nothing to show
    fake_device.volume[DEVICE_CALL] = 50;
    hang_up(&s, now);
}

// The keys on the side are for all the phone plays, everywhere. They never change how loud it rings.
static void volume_keys(void)
{
    struct phone s;
    int64_t now = start(&s);
    setting_set(SET_media_volume, 60);
    now = wait_ms(&s, now, 2100);
    CHECK(fake_device.volume[DEVICE_MEDIA] == 60);
    unsigned plain = frame(&s, "volume-before", now);
    CHECK(os_key(&s, HS_VOLUME_UP, now) && setting(SET_media_volume) == 60 && frame(&s, "volume", now) != plain);
    CHECK(os_key(&s, HS_VOLUME_UP, now) && setting(SET_media_volume) == 70 && fake_device.volume[DEVICE_MEDIA] == 70);
    // Held they go on to the end.
    now = hold_ms(&s, HS_VOLUME_DOWN, 1000, now);
    CHECK(!setting(SET_media_volume) && frame(&s, "volume-none", now) != plain);
    now = hold_ms(&s, HS_VOLUME_UP, 1000, now);
    CHECK(setting(SET_media_volume) == 100);
    setting_set(SET_media_volume, 60);
    // Also at the lock, and with the phone closed.
    s.locked = true;
    now = wait_ms(&s, now, 3000);
    CHECK(os_key(&s, HS_VOLUME_UP, now) && os_key(&s, HS_VOLUME_UP, now) && setting(SET_media_volume) == 70);
    s.locked = false;
    os_key(&s, HS_CLOSED, now);
    now = wait_ms(&s, now, 3000);
    plain = frame(&s, "cover-volume-before", now);
    CHECK(os_key(&s, HS_VOLUME_DOWN, now) && setting(SET_media_volume) == 70 && frame(&s, "cover-volume", now) != plain);
    CHECK(os_key(&s, HS_VOLUME_DOWN, now) && setting(SET_media_volume) == 60);
    os_key(&s, HS_OPENED, now);
    CHECK(setting(SET_ring_volume) == 70);
    // The phone plays nothing without its sound part, and the keys say so.
    now = wait_ms(&s, now, 3000);
    os_key(&s, HS_VOLUME_UP, now);
    unsigned bar = frame(&s, "volume", now);
    fake_device.volume[DEVICE_MEDIA] = DEVICE_UNKNOWN;
    now = wait_ms(&s, now, 2100);
    CHECK(os_key(&s, HS_VOLUME_DOWN, now) && frame(&s, "volume-no-sound", now) != bar);
    // It comes some seconds after the service, with volumes of its own.
    fake_device.volume[DEVICE_MEDIA] = 30;
    fake_device.volume[DEVICE_RING] = 80;
    now = wait_ms(&s, now, 2100);
    CHECK(fake_device.volume[DEVICE_MEDIA] == 60 && fake_device.volume[DEVICE_RING] == 100);
    os_key(&s, HS_CLOSED, now);             // The bar goes with the page
    os_key(&s, HS_OPENED, now);
}

static void endings(void)
{
    static const struct { enum call_end end; const char *name; } all[] = {
        { CALL_END_BUSY, "call-busy" }, { CALL_END_REFUSED, "call-refused" },
        { CALL_END_NO_SERVICE, "call-no-service" }, { CALL_END_ERROR, "call-failed" }, { CALL_END_NORMAL, "call-over" }
    };
    struct phone s;
    int64_t now = start(&s);
    unsigned before = 0;
    for (size_t i = 0; i < sizeof all / sizeof *all; ++i) {
        press(&s, "0770", now);
        now = keys(&s, "c", now);
        CHECK(s.call == CONNECTED && calls() && call->state == CALL_DIALLING && s.page == HOME);
        now = wait_ms(&s, now, 1000);
        CHECK(calls() && call->state == CALL_ALERTING);
        fake_phone_remote_end(all[i].end);
        now = wait_ms(&s, now, 100);
        unsigned after = frame(&s, all[i].name, now);
        CHECK(after != before && !os_key(&s, HS_OK, now));
        before = after;
        now = wait_ms(&s, now, 2500);
        CHECK(!s.call);
    }
}

static void dialler(void)
{
    struct phone s;
    int64_t now = start(&s);
    // A name by its keys. Down chooses the match and a digit returns to the number.
    press(&s, "253d", now);
    frame(&s, "dial-match", now);
    press(&s, "1", now);
    frame(&s, "dial-none", now);
    now = keys(&s, "bdc", now);
    CHECK(calls() && !strcmp(call->name, "Alex Morgan"));
    now = hang_up(&s, now);

    // A held 0 is a plus, also as the first key on Home.
    CHECK(os_typing(&s) && os_key(&s, HS_DIGIT_0, now) && s.app[0] == &phone_app && os_typing(&s));
    CHECK(os_key(&s, HS_HOLD_0, now) && !os_key(&s, HS_HOLD_1, now));
    now = keys(&s, "447700900142c", now);
    CHECK(calls() && !strcmp(call->number, "+447700900142") && !strcmp(call->name, "Alex Morgan"));
    now = hang_up(&s, now);

    // Longer than any number, and a code that isn't one.
    press(&s, "0123456789012345678901234567890", now);
    CHECK(!os_key(&s, HS_DIGIT_1, now));
    frame(&s, "dial-long", now);
    press(&s, "e*100#", now);
    unsigned plain = frame(&s, "dial-code", now);
    now = keys(&s, "c", now);
    CHECK(!s.call && s.app[0] == &phone_app && frame(&s, "dial-refused", now) != plain);
    CHECK(os_next(&s, now) < now + 4000); // The reason goes by itself.
    now = wait_ms(&s, now, 4000);
    CHECK(frame(&s, "dial-code", now) == plain);
    press(&s, "<", now); // No message to a code, so it is Back: to the calls of the past
    CHECK(s.app[0] == &phone_app && frame(&s, "dial-left", now) != plain);

    // Nothing but emergency numbers without a SIM, a network or the radio.
    for (int i = 0; i < 3; ++i) {
        fake_phone_sim(i ? PHONE_SIM_READY : PHONE_SIM_ABSENT);
        if (i == 1) fake_phone_signal(-1);
        if (i == 2) phone_radio(false);
        press(&s, "e5", now);
        frame(&s, i ? i == 1 ? "dial-no-service" : "dial-radio-off" : "dial-no-sim", now);
        now = keys(&s, "c", now);
        CHECK(!s.call && s.page == APP);
        now = keys(&s, "b112c", now);
        CHECK(calls() && !strcmp(call->number, "112"));
        now = hang_up(&s, now);
    }
    // Without a number these are the calls of the past, and a digit starts one.
    now = start(&s);
    press(&s, "1", now);
    frame(&s, "dial-one", now);
    CHECK(phone_missed() == 1); // Not seen yet
    press(&s, "b", now);
    unsigned calls_before = frame(&s, "dial-empty", now);
    CHECK(s.app[0] == &phone_app && !phone_missed());
    press(&s, "5", now);
    CHECK(frame(&s, "dial-five", now) != calls_before);
    press(&s, "b>", now);
    CHECK(s.app[0] == &contacts_app);
    press(&s, "b<", now);
    CHECK(s.app[0] == &messages_app);
    press(&s, "b", now);
    CHECK(s.app[0] == &phone_app && frame(&s, "dial-empty", now) == calls_before);
    // Not on the page of a call, where a digit would do something unseen.
    press(&s, "o", now);
    CHECK(!os_typing(&s) && !os_key(&s, HS_DIGIT_5, now));
    press(&s, "b", now);
    CHECK(os_typing(&s));
    press(&s, "b", now);
    CHECK(s.page == HOME);
}

static char number[PHONE_NUMBER];
static void picked(const char *n) { strcpy(number, n); }
static enum app_action borrow_key(enum handset_key key, int64_t now)
{
    (void)now;
    if (key == HS_OK) contacts_pick(picked);
    else if (key == HS_UP) contacts_add("07700 900777");
    else return key == HS_BACK ? APP_BACK : APP_IGNORED;
    return APP_DRAW;
}
static void borrow_draw(int64_t now) { (void)now; }

static void people(void)
{
    struct phone s;
    struct contact c;
    int64_t now = start(&s);
    int count = phone_contact_count("");
    press(&s, "r", now);
    CHECK(s.app[0] == &contacts_app);
    frame(&s, "contacts", now);
    press(&s, "<", now);
    CHECK(s.app[0] == &messages_app);
    press(&s, "b", now);
    CHECK(s.app[0] == &contacts_app);
    // Filter, then open and call the only match.
    press(&s, "6", now);
    frame(&s, "contacts-filter", now);
    press(&s, "86o", now);
    unsigned mum = frame(&s, "contact", now);
    CHECK(!os_key(&s, HS_RIGHT, now)); // A second Right must not call.
    now = keys(&s, "o", now);
    CHECK(calls() && !strcmp(call->name, "Mum"));
    now = hang_up(&s, now);
    CHECK(frame(&s, "contact", now) == mum);
    // Change the number. A cancelled change is forgotten.
    press(&s, "ddo", now);
    press(&s, "d", now + 1000);
    press(&s, "bbb777<", now + 2000);
    CHECK(frame(&s, "contact-cancelled", now) != 0 && phone_contacts("686", 0, &c, 1) == 1 && !strcmp(c.number, "020 7946 0112"));
    press(&s, "odbbb777o", now + 3000);
    CHECK(phone_contacts("686", 0, &c, 1) == 1 && !strcmp(c.number, "020 7946 0777"));
    // Delete asks first.
    press(&s, "dob", now + 9000);
    CHECK(phone_contact_count("") == count);
    press(&s, "oo", now + 11000);
    CHECK(phone_contact_count("") == count - 1);
    frame(&s, "contacts-none", now + 11000);
    press(&s, "bbb", now + 12000);

    // A new one needs both parts.
    press(&s, ">", now + 13000);
    frame(&s, "contact-new", now + 13000);
    press(&s, "oo", now + 14000);
    CHECK(phone_contact_count("") == count - 1);
    press(&s, "2obo", now + 15000); // Back in an empty number keeps the name.
    CHECK(os_key(&s, HS_DIGIT_0, now + 17000) && os_key(&s, HS_HOLD_0, now + 17450));
    press(&s, "447700900999o", now + 18000);
    CHECK(phone_contacts("", 0, &c, 1) == 1 && !strcmp(c.name, "A") && !strcmp(c.number, "+447700900999"));
    press(&s, "e", now + 30000);

    // More than fit on the screen or in the window that is loaded.
    now += 40000;
    for (int i = 0; i < 60; ++i) {
        c = (struct contact){ .number = "07700 900000" };
        snprintf(c.name, sizeof c.name, "Person %02d", i);
        phone_contact_save(&c);
    }
    press(&s, "ru", now);
    frame(&s, "contacts-end", now);
    press(&s, "uuuuuuuuuuuuuuuuuuuuo", now + 1000);
    frame(&s, "contact-far", now + 11000);
    press(&s, "e", now + 20000);

    // For other Tools: choose somebody, add somebody, and come back.
    const struct app borrower = { .name = "Test", .key = borrow_key, .draw = borrow_draw };
    now += 30000;
    s.page = APP;
    s.app_origin = HOME;
    s.app[0] = &borrower;
    press(&s, "o253", now);
    frame(&s, "contacts-pick", now);
    press(&s, "o", now);
    CHECK(s.app[0] == &borrower && !strcmp(number, "07700 900142"));
    press(&s, "ob", now);
    CHECK(s.app[0] == &borrower);
    press(&s, "u", now);
    CHECK(s.app[0] == &contacts_app);
    press(&s, "9oo", now + 2000);
    CHECK(s.app[0] == &borrower && phone_name("07700900777", c.name) && !strcmp(c.name, "W"));
    // The same number again opens that person.
    press(&s, "u", now + 5000);
    frame(&s, "contact-known", now + 5000);
    press(&s, "bb", now + 6000);
    CHECK(s.page == HOME);
}

static void recents(void)
{
    struct phone s;
    int64_t now = start(&s);
    CHECK(phone_missed() == 1);
    now = keys(&s, "c", now);
    now = wait_ms(&s, now, 100);
    frame(&s, "recents", now);
    now = wait_ms(&s, now, 100);
    CHECK(s.app[0] == &phone_app && !phone_missed() && !ui_status.missed);
    press(&s, "<", now);
    CHECK(s.app[0] == &messages_app);
    press(&s, "b", now);
    CHECK(s.app[0] == &phone_app);
    // The row keeps its person when a newer call arrives above it.
    press(&s, "d", now);
    now = incoming(&s, "07700 900888", now);
    now = hang_up(&s, now);
    now = keys(&s, "c", now);
    CHECK(calls() && !strcmp(call->name, "Jamie Chen"));
    now = hang_up(&s, now);
    press(&s, "o", now);
    frame(&s, "recent", now);
    // Contact, and back to the same call.
    press(&s, "ddo", now);
    CHECK(s.app[0] == &contacts_app);
    press(&s, "b", now);
    CHECK(s.app[0] == &phone_app);
    int count = phone_record_count();
    press(&s, "dob", now);
    CHECK(phone_record_count() == count);
    press(&s, "oo", now);
    CHECK(phone_record_count() == count - 1);
    press(&s, "ouo", now);
    frame(&s, "recents-clear", now);
    press(&s, "o", now);
    CHECK(!phone_record_count());
    frame(&s, "recents-empty", now);
    // A withheld number can't be called back.
    now = incoming(&s, "", now);
    now = hang_up(&s, now);
    now = keys(&s, "c", now);
    CHECK(!s.call);
    frame(&s, "recents-private", now += 1000);
    press(&s, "<", now); // Nobody to write to, so it is Back
    CHECK(s.page != APP);
    press(&s, "co", now += 1000);
    frame(&s, "recent-private", now);
    press(&s, "oo", now);
    CHECK(!phone_record_count());
    press(&s, "b", now);
}

static struct phone_status cell(void)
{
    struct phone_status out;
    phone_status(&out);
    return out;
}

static void sim_codes(void)
{
    struct phone s;
    int64_t now = start(&s);
    // Never over a tool, only on Home.
    now = keys(&s, "c", now);
    fake_phone_sim(PHONE_SIM_LOCKED);
    now = wait_ms(&s, now, 100);
    CHECK(s.app[0] == &phone_app && os_key(&s, HS_DOWN, now));
    press(&s, "b", now);
    unsigned asked = frame(&s, "sim-pin", now);
    CHECK(!os_rains(&s) && !os_typing(&s));
    // Three digits aren't a PIN. One OK is one attempt.
    press(&s, "111", now);
    CHECK(!os_key(&s, HS_OK, now) && cell().tries == 3);
    press(&s, "1o", now);
    CHECK(!os_key(&s, HS_OK, now) && cell().tries == 2);
    now = wait_ms(&s, now, 5000);
    CHECK(cell().tries == 2);
    frame(&s, "sim-wrong", now);
    press(&s, "<", now);
    CHECK(frame(&s, "sim-skipped", now) != asked && s.page == HOME);
    // Wanting to call asks again. Afterwards the number is still there.
    now = keys(&s, "5c", now);
    CHECK(!s.call);
    press(&s, "e", now); // End leaves both.
    CHECK(s.page == HOME && !s.app[0]);
    now = keys(&s, "5c", now);
    frame(&s, "sim-from-dialler", now);
    press(&s, "1234o", now);
    CHECK(cell().sim == PHONE_SIM_READY && os_tick(&s, now) && s.page == APP);
    now = keys(&s, "c", now);
    CHECK(calls() && !strcmp(call->number, "5"));
    now = hang_up(&s, now);

    // The PUK, mistyping the new PIN once.
    fake_phone_sim(PHONE_SIM_BLOCKED);
    now = wait_ms(&s, now, 100);
    frame(&s, "sim-puk", now);
    press(&s, "87654321o1111o1111o", now);
    now = wait_ms(&s, now, 100);
    CHECK(cell().tries == 9);
    frame(&s, "sim-puk-wrong", now);
    press(&s, "12345678o1111o1112o", now);
    CHECK(cell().tries == 9);
    frame(&s, "sim-puk-differ", now);
    press(&s, "2222o2222o", now);
    now = wait_ms(&s, now, 100);
    CHECK(cell().sim == PHONE_SIM_READY && s.page == HOME && os_rains(&s));
}

static void emergency(void)
{
    struct phone s;
    int64_t now = start(&s);
    CHECK(lock_set("2468"));
    setting_set(SET_guided, 1);
    os_wake(&s);
    fake_phone_sim(PHONE_SIM_LOCKED);
    now = wait_ms(&s, now, 100);
    unsigned locked = frame(&s, "lock-sos", now);
    press(&s, "<", now);
    CHECK(s.locked && s.emergency);
    now = keys(&s, "07700900142c", now);
    CHECK(!s.call && s.locked);
    frame(&s, "sos-refused", now);
    // Not even the PIN opens the phone here.
    now = keys(&s, "<<2468c", now);
    CHECK(!s.call && s.locked);
    now = keys(&s, "bbbb112c", now);
    CHECK(s.call && calls() && !strcmp(call->number, "112"));
    frame(&s, "sos-call", now);
    now = hang_up(&s, now);
    CHECK(s.locked && !s.emergency && frame(&s, "lock-after", now) == locked);
    // The SIM's PIN comes after the phone's.
    press(&s, "2468", now);
    CHECK(!s.locked && frame(&s, "sim-after-lock", now) != locked);
    press(&s, "1234o", now);
    wait_ms(&s, now, 100);
    lock_clear();
}

void calls_test(void)
{
    answering();
    two_calls();
    loudness();
    volume_keys();
    endings();
    dialler();
    people();
    recents();
    sim_codes();
    emergency();
    puts("OPENFLIP_CALLS_OK");
}
