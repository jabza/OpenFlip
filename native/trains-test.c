// The form for a journey by train, and the addresses that the ticket site gets from it.
#include "test.h"
#include "platform.h"
#include "tools/ticket.h"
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
    struct journey j = { .from = "YRK", .to = "1072", .day = day, .minute = 9*60 + 5, .back = day + 1, .back_minute = 17*60,
                         .who = { .adults = 2, .children = 1, .cards = 2, .card = "NEW" } };
    struct address_fill with = { .language = "en", .journey = &j };
    CHECK(address_fill(url, sizeof url, "{origin}/{destination}/{when}/{back}", &with));
    CHECK(!strcmp(url, "YRK/1072/2027-01-02T09%3A05/2027-01-03T17%3A00"));
    CHECK(address_fill(url, sizeof url, "{who}?{lang}", &with));
    CHECK(!strcmp(url, "2/1/NEWx2?en"));
    j.who = (struct travellers){ .adults = 1, .cards = 1 };
    CHECK(address_fill(url, sizeof url, "{who}", &with) && !strcmp(url, "1//"));
    for (size_t size = 1; size < 5; ++size) CHECK(!address_fill(url, size, "{who}", &with));
}

// The lines of tests/fixtures/media/eticket.pdf as the media program gives them, the last one first, and some that are
// put together differently.
static void tickets(int today)
{
    struct ticket t;
    CHECK(ticket_read(&t, "80\t1311\t20\tBought on 02 Jan 2027\n117\t1215\t27\tBrighton\n117\t1181\t27\t12:50\n117\t1148\t27\tThameslink\n"
        "117\t1121\t27\tTrain to Brighton\n117\t1087\t27\t11:27\n117\t1053\t27\tLondon St Pancras International\n117\t996\t27\tLondon Kings Cross\n"
        "117\t963\t27\t11:01\n638\t929\t27\tCoach B Seat 21A\n117\t929\t27\tLNER\n117\t902\t27\tTrain to London Kings Cross\n117\t869\t27\t09:02\n"
        "117\t835\t27\tYork\n806\t785\t27\t12 January\n80\t785\t27\tItinerary - Mandatory Reservations\n80\t717\t27\tADULT\n"
        "638\t650\t27\tBooked trains only\n638\t629\t20\tROUTE\n80\t650\t27\tAdvance Single\n80\t629\t20\tTICKET TYPE\n638\t531\t50\tBrighton\n"
        "80\t531\t50\tYork\n638\t482\t27\tYRK - BTN\n80\t482\t27\t12 Jan 2027\n440\t391\t27\tT5TESTTEST1"));
    CHECK(!strcmp(t.from, "YRK") && !strcmp(t.to, "BTN") && t.day == today + 10 && t.leave == 9*60 + 2 && !strcmp(t.seat, "Coach B Seat 21A"));
    CHECK(!strcmp(t.kind, "Advance Single") && !strcmp(t.route, "Booked trains only") && !strcmp(t.who, "Adult") && !strcmp(t.number, "T5TESTTEST1"));
    CHECK(t.trains == 2 && !strcmp(t.train[0].from, "York") && !strcmp(t.train[0].to, "London Kings Cross") && t.train[0].arrive == 11*60 + 1);
    CHECK(!strcmp(t.train[0].name, "Train to London Kings Cross, LNER") && !strcmp(t.train[0].seat, "Coach B Seat 21A"));
    CHECK(!strcmp(t.train[1].from, "London St Pancras International") && !strcmp(t.train[1].to, "Brighton") && t.train[1].leave == 11*60 + 27);
    CHECK(!strcmp(t.train[1].name, "Train to Brighton, Thameslink") && !*t.train[1].seat && t.train[1].arrive == 12*60 + 50);

    // Good for any train: no itinerary. The date has dashes, and "Out:" or "Ret:" stands before the stations.
    CHECK(ticket_read(&t, "80\t100\t27\t14-Jan-2027\n638\t100\t27\tRet: BTN-YRK\n80\t200\t27\tTicket type: Off-Peak Return\n80\t240\t27\tRoute Any permitted"));
    CHECK(!strcmp(t.from, "BTN") && !strcmp(t.to, "YRK") && t.day == today + 12 && t.leave < 0 && !t.trains && !*t.seat && !*t.number);
    CHECK(!strcmp(t.kind, "Off-Peak Return") && !strcmp(t.route, "Any permitted"));

    // All in one line, the time and seat under headings, the stations beside their times, and a train that says nothing.
    CHECK(ticket_read(&t, "80\t100\t27\t12 Jan 2027 YRK - LDS\n80\t200\t20\tDEPART\n300\t200\t20\tCOACH\n500\t200\t20\tSEAT\n"
        "82\t225\t30\t09:08\n300\t225\t30\tC\n500\t225\t30\t42\n80\t300\t30\tStandard Anytime"));
    CHECK(t.day == today + 10 && t.leave == 9*60 + 8 && !strcmp(t.seat, "Coach C Seat 42") && !t.trains);
    CHECK(ticket_read(&t, "80\t100\t27\t12 Jan 2027\n400\t103\t27\tYRK - LDS\n80\t200\t20\tItinerary\n80\t240\t27\t09:08\n200\t240\t27\tYork\n"
        "200\t270\t27\tNorthern\n80\t300\t27\t09:34\n200\t300\t27\tLeeds"));
    CHECK(t.trains == 1 && !strcmp(t.train[0].from, "York") && !strcmp(t.train[0].to, "Leeds") && !strcmp(t.train[0].name, "Northern"));

    // Anything else isn't one, and nothing that's too long, too much or cut off goes wrong.
    static const char *const others[] = { "", "x", "1\t2", "80\t100\t27\tALL - DAY", "80\t100\t27\tXXX - YYY 12 Jan 2027", "80\t100\t27\tYRK" };
    // Nor do places that no page has
    CHECK(!ticket_read(&t, "0\t-2147483648\t2147483647\t12 Jan 2027 YRK - LDS\n99999999\t1\t27\tYRK - LDS\n80\t100\t0\tYRK - LDS\n80\t100\t-27\tYRK - LDS"));
    for (int i = 0; i < (int)(sizeof others / sizeof *others); ++i) CHECK(!ticket_read(&t, others[i]) && !*t.from && !t.trains);
    static char many[24000];
    size_t n = (size_t)snprintf(many, sizeof many, "80\t1\t27\tYRK - LDS 99 Foo 2027\n80\t2\t1\tItinerary\n");
    for (int i = 0; n + 160 < sizeof many; ++i)
        n += (size_t)snprintf(many + n, sizeof many - n, i & 1 ? "80\t%d\t1\t%0120d\n" : "80\t%d\t1\t12:%02d\n", 10 + i * 9, i % 60);
    CHECK(ticket_read(&t, many) && !t.day && t.trains <= 6);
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
    tickets(today);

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
    // Or as many presses as in a text, right on the form: "Leeds" again, a letter too many and away with it, and York by its code.
    press(&s, "uuuuu555333337777999", 0);
    frame(&s, "trains-nothing", 0);
    press(&s, ">>>", 0);
    frame(&s, "trains-tapped", 0);
    press(&s, "ou", 0);
    press(&s, "99977755odddddd", 0);
    frame(&s, "trains", 0);
    press(&s, "o", 0);
    CHECK(times == 1 && went("YRK", "LDS", today, 13*60 + 7, 0, 0) && got.who.adults == 1 && !got.who.children && !*got.who.card);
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
    CHECK(times == 3 && went("YRK", "LDS", today, 13*60 + 7, today, 18*60 + 30));
    press(&s, "uuuuu3102", 0);          // there is no 31 February
    frame(&s, "trains-no-date", 0);
    press(&s, "0301", 0);
    press(&s, "dddddo", 0);
    CHECK(times == 4 && went("YRK", "LDS", today + 1, 9*60, today + 1, 18*60 + 30));
    press(&s, "uuur", 0);               // a day later
    press(&s, "u23", 0);                // a whole hour needs no more
    press(&s, "u0201ddddd<o", 0);       // today, and the other way round
    CHECK(times == 5 && went("LDS", "YRK", today, 23*60, today + 2, 18*60 + 30));
    CHECK(!strcmp(trains_last(0), "York") && !strcmp(trains_last(1), "Leeds"));

    // What is over becomes now.
    clock_show(0, when_moment(today + 1, 8*60));
    press(&s, "o", 0);
    CHECK(times == 6 && got.day == today + 1 && got.minute == 8*60);
    press(&s, "b*o", 0);
    CHECK(times == 7 && went("YRK", "LDS", today + 1, 8*60, 0, 0) && !strcmp(trains_last(0), "Leeds"));
    trains_drop(0);
    CHECK(!strcmp(trains_last(0), "York") && !trains_last(1));
    trains_forget();
    CHECK(!trains_last(0));
    press(&s, "e", 0);
    clock_show(0, 0);
}
