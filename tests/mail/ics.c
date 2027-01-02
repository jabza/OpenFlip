// Tests reading, changing and making calendar entries. With a number it also
// reads that many damaged ones.
#define _GNU_SOURCE
#include "mail/ics.h"
#include "mail/mail.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); dump(); exit(1); } } while (0)
#define ME "alex@example.com"
static struct ics_event got[4000];
static int count;
static struct ics_series series;

static struct text made;

static void dump(void)
{
    for (int i = 0; i < count && i < 12; ++i)
        printf("  %lld %lld-%lld day=%d repeats=%d remind=%d '%s' '%s'\n", (long long)got[i].which, (long long)got[i].start, (long long)got[i].end,
               got[i].all_day, got[i].repeats, got[i].remind, got[i].title, got[i].place);
    if (made.data) puts(made.data);
}
static void keep(void *ctx, const struct ics_event *e) { (void)ctx; if (count < 4000) got[count++] = *e; }

static int64_t at(const char *when)  // "2027-03-28 12:30" in UTC
{
    struct tm t = {0};
    sscanf(when, "%d-%d-%d %d:%d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min);
    t.tm_year -= 1900;
    t.tm_mon -= 1;
    return timegm(&t);
}
static bool times(const char *source, const char *from, const char *to)
{
    count = 0;
    return ics_times(source, ME, at(from), at(to), &series, keep, NULL);
}
static void begin(void) { text_free(&made); }

#define BERLIN "BEGIN:VTIMEZONE\r\nTZID:Europe/Berlin\r\nBEGIN:DAYLIGHT\r\nTZOFFSETFROM:+0100\r\nTZOFFSETTO:+0200\r\nTZNAME:CEST\r\nDTSTART:19700329T020000\r\n" \
    "RRULE:FREQ=YEARLY;BYMONTH=3;BYDAY=-1SU\r\nEND:DAYLIGHT\r\nBEGIN:STANDARD\r\nTZOFFSETFROM:+0200\r\nTZOFFSETTO:+0100\r\nTZNAME:CET\r\nDTSTART:19701025T030000\r\n" \
    "RRULE:FREQ=YEARLY;BYMONTH=10;BYDAY=-1SU\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\n"
#define FILE_OF(events) "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:x\r\n" BERLIN events "END:VCALENDAR\r\n"
#define ALARM(trigger) "BEGIN:VALARM\r\nACTION:DISPLAY\r\nDESCRIPTION:x\r\nTRIGGER:" trigger "\r\nEND:VALARM\r\n"

// Every second Monday at 9 across the change of the clocks. One was moved, one is gone.
static const char weekly[] = FILE_OF(
    "BEGIN:VEVENT\r\nUID:a1@google.com\r\nDTSTAMP:20270101T000000Z\r\nDTSTART;TZID=Europe/Berlin:20270301T090000\r\nDTEND;TZID=Europe/Berlin:20270301T093000\r\n"
    "RRULE:FREQ=WEEKLY;INTERVAL=2;BYDAY=MO\r\nEXDATE;TZID=Europe/Berlin:20270412T090000\r\nSUMMARY:Team\\, all\r\nLOCATION:Room 2\r\n"
    ALARM("-P0DT0H10M0S") "BEGIN:VALARM\r\nACTION:EMAIL\r\nDESCRIPTION:x\r\nTRIGGER:-PT5M\r\nEND:VALARM\r\n" "END:VEVENT\r\n"
    "BEGIN:VEVENT\r\nUID:a1@google.com\r\nDTSTAMP:20270101T000000Z\r\nRECURRENCE-ID;TZID=Europe/Berlin:20270329T090000\r\nDTSTART;TZID=Europe/Berlin:20270330T110000\r\n"
    "DTEND;TZID=Europe/Berlin:20270330T113000\r\nSUMMARY:Team moved\r\nEND:VEVENT\r\n");

static void reading(void)
{
    CHECK(times(weekly, "2027-03-01 00:00", "2027-05-01 00:00"));
    CHECK(count == 4 && !strcmp(series.uid, "a1@google.com"));
    CHECK(got[0].start == at("2027-03-01 08:00") && got[0].end == at("2027-03-01 08:30") && got[0].repeats && got[0].remind == 10);
    CHECK(!strcmp(got[0].title, "Team, all") && !strcmp(got[0].place, "Room 2"));
    CHECK(got[1].start == at("2027-03-15 08:00"));
    CHECK(got[2].start == at("2027-04-26 07:00"));
    CHECK(got[3].start == at("2027-03-30 09:00") && got[3].which == at("2027-03-29 07:00") && !strcmp(got[3].title, "Team moved") && got[3].remind == ICS_NO_REMINDER);
    CHECK(times(weekly, "2027-03-01 08:15", "2027-03-02 00:00") && count == 1); // It's on right now.

    CHECK(times(FILE_OF("BEGIN:VEVENT\r\nUID:b\r\nDTSTART;VALUE=DATE:20270105\r\nDTEND;VALUE=DATE:20270108\r\nSUMMARY:Trip\r\n" ALARM("-PT15H") "END:VEVENT\r\n"), "2027-01-07 00:00", "2027-01-08 00:00"));
    CHECK(count == 1 && got[0].all_day && got[0].start == at("2027-01-05 00:00") && got[0].end == at("2027-01-08 00:00") && got[0].remind == 15*60 && !got[0].repeats);
    CHECK(times(FILE_OF("BEGIN:VEVENT\r\nUID:b\r\nDTSTART;VALUE=DATE:19840229\r\nRRULE:FREQ=YEARLY\r\nSUMMARY:Birthday\r\nEND:VEVENT\r\n"), "2027-01-01 00:00", "2029-01-01 00:00"));
    CHECK(count == 1 && got[0].start == at("2028-02-29 00:00") && got[0].end == at("2028-03-01 00:00"));
    // Without a zone it's the phone's own time. New York here.
    CHECK(times(FILE_OF("BEGIN:VEVENT\r\nUID:c\r\nDTSTART:20270701T120000\r\nDURATION:PT1H\r\nRRULE:FREQ=DAILY;COUNT=2\r\nSUMMARY:x\r\nEND:VEVENT\r\n"), "2027-07-01 00:00", "2027-07-09 00:00"));
    CHECK(count == 2 && got[0].start == at("2027-07-01 16:00") && got[1].end == at("2027-07-02 17:00"));
    // Called off, or declined
    CHECK(times(FILE_OF("BEGIN:VEVENT\r\nUID:d\r\nDTSTART:20270701T120000Z\r\nSTATUS:CANCELLED\r\nEND:VEVENT\r\n"), "2027-07-01 00:00", "2027-07-09 00:00") && !count);
    CHECK(times(FILE_OF("BEGIN:VEVENT\r\nUID:d\r\nDTSTART:20270701T120000Z\r\nATTENDEE;PARTSTAT=DECLINED:mailto:Alex@example.com\r\nEND:VEVENT\r\n"), "2027-07-01 00:00", "2027-07-09 00:00") && !count && series.reply == MAIL_NO);
    // Nobody can read that many.
    CHECK(times(FILE_OF("BEGIN:VEVENT\r\nUID:e\r\nDTSTART:20270701T120000Z\r\nRRULE:FREQ=SECONDLY\r\nEND:VEVENT\r\n"), "2027-07-01 00:00", "2028-07-09 00:00") && count == 1);
    CHECK(times(FILE_OF("BEGIN:VEVENT\r\nUID:e\r\nDTSTART:19000701T120000Z\r\nRRULE:FREQ=HOURLY\r\nEND:VEVENT\r\n"), "2027-07-01 00:00", "2028-07-09 00:00") && count <= 3000);
    CHECK(!times("hello", "2027-07-01 00:00", "2027-07-09 00:00") && !times("", "2027-07-01 00:00", "2027-07-09 00:00"));
}

static void inviting(void)
{
    static const char source[] = "BEGIN:VCALENDAR\r\nMETHOD:REQUEST\r\nVERSION:2.0\r\nPRODID:x\r\n" BERLIN
        "BEGIN:VEVENT\r\nUID:inv@x\r\nSEQUENCE:3\r\nDTSTART;TZID=Europe/Berlin:20270205T140000\r\nDTEND;TZID=Europe/Berlin:20270205T150000\r\nSUMMARY:Planning\r\n"
        "LOCATION:Room 1\r\nDESCRIPTION:Secret plan\r\nORGANIZER;CN=Anna:mailto:anna@example.com\r\nATTENDEE;CN=Alex;PARTSTAT=NEEDS-ACTION;RSVP=TRUE:mailto:ALEX@example.com\r\n"
        "ATTENDEE;PARTSTAT=ACCEPTED:mailto:ben@example.org\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n";
    struct ics_invite i;
    CHECK(ics_invite(source, ME, &i) && i.request && !i.cancelled && i.reply == MAIL_NO_REPLY);
    CHECK(!strcmp(i.uid, "inv@x") && !strcmp(i.organiser, "anna@example.com") && !strcmp(i.event.title, "Planning") && i.event.start == at("2027-02-05 13:00"));
    begin();
    CHECK(ics_answer(&made, source, ME, "Alex", MAIL_YES, at("2027-01-02 10:00")));
    CHECK(strstr(made.data, "METHOD:REPLY") && strstr(made.data, "PARTSTAT=ACCEPTED") && strstr(made.data, "SEQUENCE:3") && strstr(made.data, "UID:inv@x"));
    CHECK(!strstr(made.data, "ben@") && !strstr(made.data, "Secret") && strstr(made.data, "DTSTAMP:20270102T100000Z"));
    // The same in the calendar leaves the others as they are.
    begin();
    CHECK(ics_reply(&made, source, ME, MAIL_MAYBE, 0) && strstr(made.data, "PARTSTAT=TENTATIVE") && strstr(made.data, "ben@example.org") && strstr(made.data, "Secret plan"));
    CHECK(ics_invite(made.data, ME, &i) && i.reply == MAIL_MAYBE);
    begin();
    CHECK(!ics_reply(&made, source, "nobody@example.com", MAIL_YES, 0));
    char other[sizeof source + 8];
    strcpy(other, source);
    memcpy(strstr(other, "REQUEST"), "CANCEL\r", 7);
    CHECK(ics_invite(other, ME, &i) && i.cancelled);
    memcpy(strstr(other, "CANCEL\r"), "REPLY\r\n", 7);
    CHECK(!ics_invite(other, ME, &i));
}

static void changing(void)
{
    begin();
    CHECK(ics_without(&made, weekly, at("2027-03-15 08:00"), 0) && times(made.data, "2027-03-01 00:00", "2027-05-01 00:00"));
    CHECK(count == 3 && got[0].start == at("2027-03-01 08:00") && got[1].start == at("2027-04-26 07:00"));
    begin();
    CHECK(ics_without(&made, weekly, at("2027-03-29 07:00"), 0) && times(made.data, "2027-03-01 00:00", "2027-05-01 00:00"));
    CHECK(count == 3 && got[2].start == at("2027-04-26 07:00"));
    CHECK(!ics_change(&made, weekly, &got[0], 0, 0));

    static const char one[] = FILE_OF("BEGIN:VEVENT\r\nUID:o\r\nDTSTART;TZID=Europe/Berlin:20270705T140000\r\nDURATION:PT1H\r\nSUMMARY:Old\r\nDESCRIPTION:Keep me\r\n"
                                      ALARM("-PT10M") "END:VEVENT\r\n");
    CHECK(times(one, "2027-07-01 00:00", "2027-08-01 00:00") && count == 1);
    struct ics_event e = got[0];
    strcpy(e.title, "New; with, signs");
    strcpy(e.place, "Café");
    e.start = at("2027-12-05 08:00");
    e.end = at("2027-12-05 10:00");
    e.remind = 60;
    begin();
    CHECK(ics_change(&made, one, &e, 0, 0) && times(made.data, "2027-07-01 00:00", "2028-01-01 00:00") && count == 1);
    CHECK(got[0].start == e.start && got[0].end == e.end && got[0].remind == 60 && !strcmp(got[0].title, e.title) && !strcmp(got[0].place, "Café"));
    CHECK(strstr(made.data, "DTSTART;TZID=Europe/Berlin:20271205T090000") && strstr(made.data, "Keep me") && strstr(made.data, "SEQUENCE:1"));
    e.all_day = true;
    e.start = at("2027-12-06 00:00");
    e.end = at("2027-12-07 00:00");
    e.remind = ICS_NO_REMINDER;
    struct text again = {0};
    CHECK(ics_change(&again, made.data, &e, 0, 0) && times(again.data, "2027-07-01 00:00", "2028-01-01 00:00") && count == 1);
    CHECK(got[0].all_day && got[0].start == e.start && got[0].end == e.end && got[0].remind == ICS_NO_REMINDER && strstr(again.data, "DTSTART;VALUE=DATE:20271206"));
    text_free(&again);
    // At nine on the day itself, and every week from now on
    e.remind = -540;
    CHECK(ics_change(&again, made.data, &e, 2, 0) && times(again.data, "2027-12-01 00:00", "2027-12-31 00:00") && count == 4);
    CHECK(got[1].remind == -540 && got[1].repeats && got[1].start == at("2027-12-13 00:00") && strstr(again.data, "TRIGGER:PT540M"));
    text_free(&again);
}

static void making(void)
{
    static const struct { struct ics_zone zone; const char *first, *winter, *summer; } zones[] = {
        // 9 in the morning there, on 4 January and in July
        { { "CET-1CEST,M3.5.0,M10.5.0/3", "Europe/Berlin" }, "2027-01-04 08:00", "2027-10-31 08:00", "2027-07-04 07:00" },
        { { "EST5EDT,M3.2.0,M11.1.0", "America/New_York" }, "2027-01-04 14:00", "2027-11-07 14:00", "2027-07-04 13:00" },
        { { "NZST-12NZDT,M9.5.0,M4.1.0/3", "Pacific/Auckland" }, "2027-01-04 20:00", "2027-09-24 21:00", "2027-07-04 21:00" },
        { { "<+0545>-5:45", "Asia/Kathmandu" }, "2027-01-04 03:15", "2027-10-31 03:15", "2027-07-04 03:15" },
        { { "IST-2IDT,M3.4.4/26,M10.5.0", "Asia/Jerusalem" }, "2027-01-04 07:00", "2027-03-25 07:00", "2027-03-26 06:00" },
        { { "EET-2EEST,M4.5.5/0,M10.5.4/24", "Africa/Cairo" }, "2027-01-04 07:00", "2027-10-29 07:00", "2027-10-28 06:00" },
        { { "<-01>1<+00>,M3.5.0/0,M10.5.0/1", "Atlantic/Azores" }, "2027-01-04 10:00", "2027-10-31 10:00", "2027-07-04 09:00" },
    };
    for (size_t i = 0; i < sizeof zones / sizeof *zones; ++i) {
        struct ics_event e = { .start = at(zones[i].first), .end = at(zones[i].first) + 1800, .remind = 10, .title = "Every day at nine, as long as it lasts, in a title that needs a second line: Ä" };
        begin();
        CHECK(ics_make(&made, &e, 1, "new@phone", &zones[i].zone, 0));
        bool winter = false, summer = false;
        CHECK(times(made.data, "2027-01-01 00:00", "2027-12-31 00:00") && count >= 360);
        for (int k = 0; k < count; ++k) winter |= got[k].start == at(zones[i].winter), summer |= got[k].start == at(zones[i].summer);
        if (!winter || !summer) printf("%s %d %d\n", zones[i].zone.name, winter, summer);
        CHECK(winter && summer && !strcmp(got[0].title, e.title) && got[0].remind == 10 && !strcmp(series.uid, "new@phone"));
        for (const char *line = made.data; *line; line = strchr(line, '\n') + 1) CHECK(strcspn(line, "\r") <= 75);
    }
    struct ics_event day = { .all_day = true, .start = at("2027-02-01 00:00"), .end = at("2027-02-02 00:00"), .remind = ICS_NO_REMINDER, .title = "a\\b\nBEGIN:VEVENT" };
    begin();
    CHECK(ics_make(&made, &day, 0, "n", &zones[0].zone, 0) && times(made.data, "2027-01-01 00:00", "2027-12-31 00:00"));
    CHECK(count == 1 && got[0].all_day && got[0].start == day.start && got[0].end == day.end && !got[0].repeats && !strstr(made.data, "VTIMEZONE"));
}

int main(int argc, char **argv)
{
    setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1);
    tzset();
    reading();
    inviting();
    changing();
    making();
    int many = argc > 1 ? atoi(argv[1]) : 0;
    unsigned seed = 7;
    for (int i = 0; i < many; ++i) {
        char bad[sizeof weekly];
        memcpy(bad, weekly, sizeof weekly);
        for (int k = rand_r(&seed) % 6; k >= 0; --k) bad[rand_r(&seed) % (sizeof weekly - 1)] = "0123456789:;=\r\n,-TZ\xff"[rand_r(&seed) % 21];
        if (i % 3 == 0) bad[rand_r(&seed) % sizeof weekly] = 0;
        struct ics_invite v;
        times(bad, "2027-03-01 00:00", "2027-05-01 00:00");
        ics_invite(bad, ME, &v);
        begin();
        ics_without(&made, bad, at("2027-03-15 08:00"), 0);
    }
    begin();
    puts("OPENFLIP_MAIL_ICS_OK");
    return 0;
}
