// The form for a journey by train, and the addresses that Trainline gets from it.
#include "test.h"
#include "platform.h"
#include "tools/trains.h"
#include "ui.h"
#include "web/address.h"
#include "when.h"
#include <string.h>

static struct journey got;
static int times;
static void take(const struct journey *j) { got = *j; ++times; }

static void addresses(int day)
{
    char url[400];
    struct journey j = { .from = "YRK8263", .to = "LDS8487", .day = day, .minute = 9*60 + 5, .back = day + 1, .back_minute = 17*60,
                         .who = { .adults = 2, .children = 1, .cards = 2, .card = "NEW" } };
    struct address_fill with = { .language = "en", .journey = &j };
    CHECK(address_fill(url, sizeof url, "{origin}gb&{destination}gb&{when}&{back}", &with));
    CHECK(!strcmp(url, "YRK8263gb&LDS8487gb&2027-01-02T09%3A05%3A00&2027-01-03T17%3A00%3A00"));
    CHECK(address_fill(url, sizeof url, "?{who}&lang={lang}", &with));
    CHECK(!strcmp(url, "?passengers%5B%5D=1990-01-01&passengers%5B%5D=1990-01-01&passengers%5B%5D=2017-01-01"
                       "&passengerDiscountCards%5B%5D=urn%3Atrainline%3Aatoc%3Acard%3ANEW"
                       "&passengerDiscountCards%5B%5D=urn%3Atrainline%3Aatoc%3Acard%3ANEW&lang=en"));
    j.who = (struct travellers){ .adults = 1, .cards = 1 };
    CHECK(address_fill(url, sizeof url, "{who}", &with) && !strcmp(url, "passengers%5B%5D=1990-01-01"));
    for (size_t size = 1; size < 28; ++size) CHECK(!address_fill(url, size, "{who}", &with));
}

// Stands for the tool that asks. * goes the last way but one again.
static enum app_action asker_key(enum handset_key key, int64_t now)
{
    (void)now;
    if (key == HS_BACK) return APP_BACK;
    if (key == HS_STAR) trains_again(1, take);
    else trains_ask(key == HS_OK ? HS_NONE : key, take);
    return APP_DRAW;
}
static void asker_draw(int64_t now) { (void)now; ui_empty(UI_ICON_TRAIN, "Trains", NULL); }
static const struct app asker = { .name = "Asker", .key = asker_key, .draw = asker_draw };

static bool went(const char *from, const char *to, int day, int minute, int back, int back_minute)
{
    return !strcmp(got.from, from) && !strcmp(got.to, to) && got.day == day && got.minute == minute && got.back == back &&
           (!back || got.back_minute == back_minute);
}

void trains_test(void)
{
    struct phone s = { .page = APP, .app_origin = HOME };
    int today = when_number(&(struct tm){ .tm_year = 127, .tm_mon = 0, .tm_mday = 2 });
    clock_show(0, when_moment(today, 13*60 + 7));
    s.app[0] = &asker;
    addresses(today);

    // Without a journey before, it asks for both stations, and Back leaves as there is no form yet.
    trains_forget();
    press(&s, "o", 0);
    frame(&s, "trains-first", 0);
    press(&s, "b", 0);
    CHECK(s.app[0] == &asker && !times && !trains_last(0));
    press(&s, "53337", 0);              // "Leeds", and the letter that opened it counts
    frame(&s, "trains-to", 0);
    press(&s, "o975", 0);               // York as a timetable has it
    frame(&s, "trains-from", 0);
    press(&s, "o", 0);
    frame(&s, "trains", 0);
    press(&s, "o", 0);
    CHECK(times == 1 && went("YRK8263", "LDS8487", today, 13*60 + 7, 0, 0) && got.who.adults == 1 && !got.who.children && !*got.who.card);
    CHECK(!strcmp(trains_last(0), "Leeds") && !trains_last(1));

    // Who goes along. There is somebody, no more than nine, and no more cards than people.
    press(&s, "uo", 0);
    CHECK(!os_key(&s, HS_DIGIT_0, 0) && !os_key(&s, HS_LEFT, 0));
    press(&s, "2d", 0);
    CHECK(!os_key(&s, HS_DIGIT_8, 0) && !os_key(&s, HS_LEFT, 0));
    press(&s, "1drrrrrrrrd", 0);
    CHECK(!os_key(&s, HS_DIGIT_4, 0) && !os_key(&s, HS_DIGIT_0, 0));
    press(&s, "3", 0);
    frame(&s, "trains-party", 0);
    press(&s, "uul", 0);                // one less, so a card less as well
    CHECK(!os_key(&s, HS_LEFT, 0));
    press(&s, "bdo", 0);
    CHECK(times == 2 && got.who.adults == 2 && !got.who.children && got.who.cards == 2 && !strcmp(got.who.card, "NEW"));

    // A way back, later on the same day until something else is typed. Digits are a time or a date.
    press(&s, "uurd1830", 0);
    frame(&s, "trains-return", 0);
    press(&s, "ddo", 0);
    CHECK(times == 3 && went("YRK8263", "LDS8487", today, 13*60 + 7, today, 18*60 + 30));
    press(&s, "uuuuu3102", 0);          // there is no 31 February
    frame(&s, "trains-no-date", 0);
    press(&s, "0301", 0);
    press(&s, "dddddo", 0);
    CHECK(times == 4 && went("YRK8263", "LDS8487", today + 1, 9*60, today + 1, 18*60 + 30));
    press(&s, "uuur", 0);               // a day later
    press(&s, "u23", 0);                // a whole hour needs no more
    press(&s, "u0201ddddd<o", 0);       // today, and the other way round
    CHECK(times == 5 && went("LDS8487", "YRK8263", today, 23*60, today + 2, 18*60 + 30));
    CHECK(!strcmp(trains_last(0), "York") && !strcmp(trains_last(1), "Leeds"));

    // What is over becomes now.
    clock_show(0, when_moment(today + 1, 8*60));
    press(&s, "o", 0);
    CHECK(times == 6 && got.day == today + 1 && got.minute == 8*60);
    press(&s, "b*o", 0);
    CHECK(times == 7 && went("YRK8263", "LDS8487", today + 1, 8*60, 0, 0) && !strcmp(trains_last(0), "Leeds"));
    trains_drop(0);
    CHECK(!strcmp(trains_last(0), "York") && !trains_last(1));
    trains_forget();
    CHECK(!trains_last(0));
    press(&s, "e", 0);
    clock_show(0, 0);
}
