#include "test.h"
#include "hue/fake.h"
#include "settings.h"
#include <string.h>

static struct hue_light light(int id)
{
    struct hue_light all[HUE_LIGHTS];
    int n = hue_lights(all);
    for (int i = 0; i < n; ++i) if (all[i].id == id) return all[i];
    return (struct hue_light){0};
}

// The ids that fake.c gives.
enum { KITCHEN = 1, HALLWAY, DESK, NEW, TAKEN };

static int64_t switching(struct phone *s, int64_t now)
{
    // Everything is off at first. OK turns Bluetooth on.
    setting_set(SET_bluetooth, 0);
    CHECK(os_open(s, tool_find("hue"), now));
    frame(s, "hue-bluetooth", now);
    press(s, "o", now);
    CHECK(setting(SET_bluetooth) && light(KITCHEN).state == HUE_CONNECTING);
    frame(s, "hue-connecting", now);

    // OK on a light that isn't there yet switches it once it is.
    press(s, "do", now);
    CHECK(light(KITCHEN).on);
    frame(s, "hue-soon", now);
    now = wait_ms(s, now, 3000);
    CHECK(light(KITCHEN).state == HUE_CONNECTED && !light(KITCHEN).on && light(DESK).on);
    frame(s, "hue-list", now);

    // A digit dims and switches on. All of them do as one.
    press(s, "3", now);
    CHECK(light(KITCHEN).on && light(KITCHEN).brightness == 30);
    press(s, "0", now);
    CHECK(light(KITCHEN).brightness == 100);
    press(s, "uo", now);
    CHECK(!light(KITCHEN).on && !light(DESK).on);
    press(s, "5", now);
    CHECK(light(KITCHEN).on && light(DESK).on && light(DESK).brightness == 50);

    // One that doesn't answer explains itself, and keeps nothing for later.
    now = wait_ms(s, now, 2000);
    CHECK(light(HALLWAY).state == HUE_AWAY);
    press(s, "ddo", now);
    frame(s, "hue-away", now);
    CHECK(!os_key(s, HS_OK, now));
    now = wait_ms(s, now, 15000);
    CHECK(light(HALLWAY).state == HUE_CONNECTED && !light(HALLWAY).on);
    frame(s, "hue-white", now);
    press(s, "b", now);
    return now;
}

static int64_t dials(struct phone *s, int64_t now)
{
    press(s, "dr", now);
    press(s, "l", now);
    CHECK(light(DESK).brightness == 40);
    press(s, "llllll", now);
    CHECK(light(DESK).brightness == 1 && light(DESK).on);
    press(s, "r", now);
    CHECK(light(DESK).brightness == 10);
    press(s, "rrrrrrrrrrr", now);
    CHECK(light(DESK).brightness == 100);

    // Warmth gives white light, and so does White among the colours.
    CHECK(light(DESK).colour.x);
    frame(s, "hue-colour", now);
    press(s, "dr", now);
    CHECK(!light(DESK).colour.x && light(DESK).warmth == 60);
    press(s, "r", now);
    CHECK(light(DESK).warmth == 70);
    press(s, "dr", now);
    CHECK(light(DESK).colour.x > 6000);
    unsigned red = frame(s, "hue-red", now);
    press(s, "l", now);
    CHECK(!light(DESK).colour.x && frame(s, "hue-candle", now) != red);
    press(s, "l", now);
    CHECK(light(DESK).colour.y == 2290); // Round to pink
    press(s, "b", now);

    // All lights offer what any of them can do.
    press(s, "dr", now);
    frame(s, "hue-all", now);
    press(s, "uo", now);
    CHECK(!light(KITCHEN).on && !light(HALLWAY).on && !light(DESK).on);
    press(s, "r", now); // A colour leaves those alone that have none.
    CHECK(!light(KITCHEN).on && light(DESK).on && light(DESK).colour.x == 0);
    press(s, "b", now);
    return now;
}

static int64_t adding(struct phone *s, int64_t now)
{
    press(s, ">", now);
    CHECK(hue_scanning());
    frame(s, "hue-looking", now);
    now = wait_ms(s, now, 4000);
    frame(s, "hue-found", now);
    press(s, "do", now);
    CHECK(!hue_scanning() && hue_adding() == HUE_ADDING);
    frame(s, "hue-adding", now);
    now = wait_ms(s, now, 2000);
    CHECK(hue_adding() == HUE_REFUSED && !light(TAKEN).id);
    frame(s, "hue-refused", now);
    press(s, ">", now);
    frame(s, "hue-help", now);
    press(s, "bo", now);
    now = wait_ms(s, now, 2000);
    press(s, "o", now);
    now = wait_ms(s, now, 2000);
    // The new one is selected, so that OK shows which it is.
    CHECK(light(NEW).on);
    frame(s, "hue-added", now);
    press(s, "o", now);
    CHECK(!light(NEW).on);

    press(s, ">", now);
    frame(s, "hue-options", now);
    press(s, "do", now);
    CHECK(os_typing(s));
    press(s, ">2", now);
    frame(s, "hue-rename", now);
    press(s, "o", now);
    CHECK(!strcmp(light(NEW).name, "Hue color lama"));
    press(s, ">uo", now);
    frame(s, "hue-forget", now);
    press(s, "b", now);
    CHECK(light(NEW).id);
    press(s, "oo", now);
    CHECK(!light(NEW).id);
    return now;
}

void hue_test(void)
{
    struct phone s = { .page = TOOLS };
    int64_t now = 1000;
    fake_hue_start();
    hue_update(now);
    now = switching(&s, now);
    now = dials(&s, now);
    now = adding(&s, now);

    // A search ends by itself, and with the Tool.
    os_leave_apps(&s);
    CHECK(os_open(&s, tool_find("hue"), now));
    for (int id = KITCHEN; id <= NEW; ++id) hue_forget(id);
    frame(&s, "hue-empty", now);
    press(&s, "o", now);
    CHECK(hue_scanning());
    now = wait_ms(&s, now, 31000);
    CHECK(!hue_scanning());
    frame(&s, "hue-all-found", now);
    press(&s, "be", now);
    fake_hue_start();

    CHECK(os_open(&s, tool_find("hue"), now));
    now = wait_ms(&s, now, 3000);
    fake_hue_state(KITCHEN, HUE_UNPAIRED);
    press(&s, "d", now);
    frame(&s, "hue-unpaired", now);
    press(&s, "o", now);
    CHECK(hue_scanning());
    press(&s, "e", now);
    CHECK(!hue_scanning());
    setting_set(SET_bluetooth, 0);
    fake_hue_start();
}
