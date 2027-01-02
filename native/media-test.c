// Files over the made-up ones of media/fake.c, and how another tool
// shows, keeps and chooses one.
#include "test.h"
#include "app.h"
#include "media/fake.h"
#include "media/play.h"
#include "phone/fake.h"
#include "settings.h"
#include "spotify/fake.h"
#include "spotify/spotify.h"
#include "text.h"
#include "tools/files-tool.h"
#include "tools/track.h"
#include "when.h"
#include <string.h>

// What a screen asked for while it was drawn comes a moment later.
static int64_t come(struct phone *s, int64_t now)
{
    os_draw(s, now);
    os_next(s, now);
    return wait_ms(s, now, 100);
}

static const struct media_view *view(void) { return media_view(); }
static bool bars(void) { return ui_page_end() == UI_BOTTOM; }

static bool plays(const char *name, enum playing state)
{
    return play_now()->state == state && !strcmp(files_name(play_now()->path), name);
}

// Opens Files with one kind of them: 1 pictures, 2 films, 3 sounds,
// 4 documents, 5 archives.
static int64_t only(struct phone *s, int which, int64_t now)
{
    CHECK(os_open(s, tool_find("files"), now));
    now = come(s, now);
    press(s, "<", now);
    for (int i = 0; i < which; ++i) press(s, "d", now);
    press(s, "o", now);
    return come(s, now);
}

// All of them: the pictures that follow each other lie side by side, the rest is rows.
static int64_t mixed(struct phone *s, int64_t now)
{
    CHECK(os_open(s, tool_find("files"), now));
    now = come(s, now);
    now = come(s, now);
    frame(s, "files", now);
    CHECK(media_listed() == MEDIA_ALL && media_count() == 25);
    press(s, "rr", now);
    frame(s, "files-third", now);
    CHECK(!os_key(s, HS_RIGHT, now));       // The end of these. Down goes on
    press(s, "ddl", now);                   // Past the ticket, and beside a film
    press(s, "o", now);
    now = come(s, now);
    CHECK(!strcmp(view()->part.path, "/phone/Pictures/Map.png"));
    press(s, "r", now);                     // The next picture, past the film and all documents
    now = come(s, now);
    frame(s, "files-next-picture", now);
    CHECK(!strcmp(view()->part.path, "/media/card/DCIM/IMG_0214.jpg"));
    press(s, "b", now);
    now = come(s, now);
    now = come(s, now);
    frame(s, "files-between", now);
    press(s, "u", now);
    now = come(s, now);
    frame(s, "files-archive-chosen", now);
    press(s, "dddo", now);                  // Four more pictures in two rows, then the book
    now = come(s, now);
    CHECK(!strcmp(files_name(view()->part.path), "The lighthouse keeper.epub") && view()->form == MEDIA_AS_BOOK);
    press(s, "bddddddd", now);
    now = come(s, now);
    now = come(s, now);
    frame(s, "files-end", now);
    press(s, "rrd", now);                   // Around to the first row, in the same column
    press(s, "o", now);
    now = come(s, now);
    CHECK(!strcmp(view()->part.path, "/media/card/DCIM/IMG_0231.jpg"));
    press(s, "b", now);
    press(s, "ud", now);
    press(s, "d", now);
    CHECK(os_key(s, HS_LEFT, now) && s->page != APP && media_listed() == MEDIA_NONE); // Left from a name goes back
    return now;
}

static int64_t pictures(struct phone *s, int64_t now)
{
    char second[MEDIA_PATH];
    now = only(s, 1, now);
    int count = media_count();
    CHECK(media_listed() == MEDIA_PICTURE && count == 13);
    now = come(s, now);
    frame(s, "files-pictures", now);

    // Left and Right go through all of them, Up and Down stay in the column. Both ends wrap.
    press(s, "ldo", now);
    now = come(s, now);
    CHECK(!strcmp(view()->part.path, media_file(0)->path));
    press(s, "b", now);
    press(s, "ruo", now); // From the second one up to the last row, which has only one
    now = come(s, now);
    CHECK(!strcmp(view()->part.path, media_file(count - 1)->path));
    frame(s, "files-last-picture", now);
    press(s, "b", now);
    now = come(s, now);
    frame(s, "files-pictures-end", now);
    press(s, "rro", now);
    now = come(s, now);
    snprintf(second, sizeof second, "%s", media_file(1)->path);
    CHECK(!strcmp(view()->part.path, second) && view()->width == 240 && view()->height == 320);

    // The bars go by themselves, and come back before a softkey does anything.
    frame(s, "files-picture", now);
    CHECK(bars() && os_next(s, now) < now + 4000);
    now = wait_ms(s, now, 4000);
    frame(s, "files-picture-bare", now);
    CHECK(!bars());
    press(s, ">", now);
    frame(s, "files-picture-again", now);
    CHECK(bars() && !strcmp(view()->part.path, second));

    // Closer, across, and back to the whole picture before Back leaves it.
    press(s, "o", now);
    now = come(s, now);
    CHECK(view()->part.zoom == 2 && view()->part.x == 120 && view()->part.y == 160);
    frame(s, "files-picture-closer", now);
    press(s, "rrrd", now);
    now = come(s, now);
    frame(s, "files-picture-corner", now);
    CHECK(!bars() && view()->part.x == 240 && view()->part.y == 266);
    press(s, "oo", now);
    now = come(s, now);
    CHECK(view()->part.zoom == 8 && !view()->closer);
    press(s, "b", now);
    now = come(s, now);
    CHECK(view()->part.zoom == 1 && view()->width == 240);

    // Turned, it lies across the screen.
    press(s, "<", now);
    now = come(s, now);
    frame(s, "files-picture-turned", now);
    CHECK(view()->width == 240 && view()->height == 180);

    // The neighbours, without the bars if they were gone.
    now = wait_ms(s, now, 4000);
    press(s, "r", now);
    now = come(s, now);
    os_draw(s, now);
    CHECK(!bars() && !strcmp(view()->part.path, media_file(2)->path) && !view()->part.turn);

    // Deleting asks first, and the next one takes the place.
    press(s, "l", now);
    now = come(s, now);
    press(s, ">", now);
    press(s, ">", now);
    frame(s, "files-picture-options", now);
    press(s, "do", now);
    frame(s, "files-picture-delete", now);
    press(s, "b", now);
    CHECK(media_count() == count);
    press(s, ">do", now);
    press(s, "o", now);
    now = come(s, now);
    CHECK(media_count() == count - 1 && !strcmp(view()->part.path, media_file(1)->path) && strcmp(view()->part.path, second));
    press(s, "b", now);

    // One that can't be shown says so, and doesn't stop the others.
    fake_media_state = MEDIA_UNREADABLE;
    now = come(s, now);
    press(s, "o", now);
    now = come(s, now);
    CHECK(view()->state == MEDIA_UNREADABLE);
    unsigned damaged = frame(s, "files-picture-damaged", now);
    press(s, "<", now); // Nothing to turn, so it is Back
    CHECK(frame(s, "files-pictures-back", now) != damaged);
    press(s, "o", now);
    now = come(s, now);
    fake_media_state = MEDIA_SHOWN;
    press(s, "r", now);
    now = come(s, now);
    CHECK(view()->state == MEDIA_SHOWN);
    fake_media_state = MEDIA_UNAVAILABLE;
    press(s, "r", now);
    now = come(s, now);
    frame(s, "files-picture-unavailable", now);
    fake_media_state = MEDIA_SHOWN;
    press(s, "b", now);

    // All gone
    for (now = come(s, now); media_count();) {
        press(s, ">do", now);
        press(s, "o", now);
    }
    frame(s, "files-no-pictures", now);
    press(s, "b", now);
    CHECK(s->page != APP && media_listed() == MEDIA_NONE);
    return now;
}

static int64_t documents(struct phone *s, int64_t now)
{
    now = only(s, 4, now);
    frame(s, "files-documents", now);
    press(s, "<", now);
    frame(s, "files-show", now);
    press(s, "b", now);
    CHECK(media_listed() == MEDIA_DOCUMENT && media_count() == 6);

    // Down reads on, over the end of a page to the next one, and Up goes back to that end.
    press(s, "dddo", now);
    now = come(s, now);
    frame(s, "files-page", now);
    CHECK(view()->form == MEDIA_AS_PAGES && view()->pages == 12 && view()->width == 240 && view()->part.h == UI_H && !bars());
    // A softkey shows both bars first, and another key takes them away.
    CHECK(os_key(s, HS_RIGHT_SOFT, now) && !view()->part.words);
    frame(s, "files-page-keys", now);
    CHECK(bars() && os_next(s, now) <= now + 2500);
    now = wait_ms(s, now, 2600);
    os_draw(s, now);
    CHECK(!bars() && os_key(s, HS_LEFT_SOFT, now));
    os_draw(s, now);
    CHECK(bars());
    press(s, "d", now);
    now = come(s, now);
    int end = view()->part.y;
    CHECK(end == view()->height - view()->part.h && !view()->part.page);
    press(s, "d", now);
    now = come(s, now);
    CHECK(view()->part.page == 1 && !view()->part.y && !bars());
    frame(s, "files-page-turned", now);     // Its number, for a moment
    now = wait_ms(s, now, 1600);
    press(s, "u", now);
    now = come(s, now);
    CHECK(!view()->part.page && view()->part.y == end);
    CHECK(!os_key(s, HS_LEFT, now));
    press(s, "rr", now);
    now = come(s, now);
    CHECK(view()->part.page == 2);

    // A number goes to that page, and one that is too high to the last.
    press(s, "1", now);
    press(s, "1", now);
    frame(s, "files-number", now);
    now = wait_ms(s, now, 1300);
    now = come(s, now);
    CHECK(view()->part.page == 10);
    press(s, "99o", now);
    now = come(s, now);
    CHECK(view()->part.page == 11 && !os_key(s, HS_RIGHT, now));

    // Closer, Left and Right move across the page.
    press(s, "o", now);
    now = come(s, now);
    press(s, "r", now);
    now = come(s, now);
    frame(s, "files-closer", now);
    CHECK(view()->part.zoom == 2 && view()->part.x == 120 && view()->part.page == 11);
    press(s, "oo", now);
    now = come(s, now);
    CHECK(view()->part.zoom == 1);

    // The words alone, in the phone's letters.
    press(s, "<<", now);
    now = come(s, now);
    frame(s, "files-words", now);
    CHECK(view()->part.words && strstr(view()->text, "agreement"));
    press(s, "d", now);
    frame(s, "files-words-end", now);
    press(s, "l", now);
    now = come(s, now);
    CHECK(view()->part.page == 10);
    press(s, "<<", now);
    now = come(s, now);
    CHECK(!view()->part.words);
    press(s, "<<", now);
    now = come(s, now);
    press(s, "b", now);                    // Back from the words is the page they're from
    now = come(s, now);
    CHECK(view()->pixels && !view()->part.words && view()->part.page == 10);

    // It opens there again, also after the tool was closed.
    press(s, "be", now);
    CHECK(media_listed() == MEDIA_NONE);
    now = only(s, 4, now);
    press(s, "dddo", now);
    now = come(s, now);
    CHECK(view()->state == MEDIA_SHOWN && view()->part.page == 10);
    press(s, "b", now);

    // A book's page is a screen. Larger letters make more pages of it, and the words in view stay there.
    press(s, "do", now);
    now = come(s, now);
    CHECK(view()->form == MEDIA_AS_BOOK && view()->pages == 6);
    press(s, "ddd", now);
    now = come(s, now);
    frame(s, "files-book", now);
    CHECK(view()->part.page == 3);
    press(s, "o", now);
    now = come(s, now);
    now = come(s, now);
    frame(s, "files-book-larger", now);
    CHECK(view()->part.zoom == 2 && view()->pages == 12 && view()->part.page == 6 && !view()->busy && !view()->closer);
    press(s, "r", now);
    now = come(s, now);
    CHECK(view()->part.page == 7);
    press(s, "o", now);
    now = come(s, now);
    now = come(s, now);
    CHECK(view()->part.zoom == 1 && view()->part.page == 3);
    press(s, "b", now);
    CHECK(media_count() == 6);

    // A table is as wide as it is. Across it first, then to the next one.
    press(s, "uuuo", now);
    now = come(s, now);
    frame(s, "files-table", now);
    CHECK(view()->form == MEDIA_AS_TABLE && view()->width > 240 && view()->pages == 2);
    press(s, "r", now);
    now = come(s, now);
    frame(s, "files-table-right", now);
    CHECK(view()->part.x == view()->width - 240 && !os_key(s, HS_RIGHT, now));
    press(s, "d", now);
    now = come(s, now);
    CHECK(view()->part.page == 1 && !view()->part.x);
    frame(s, "files-table-next", now);
    press(s, "b", now);

    // A text
    press(s, "do", now);
    now = come(s, now);
    frame(s, "files-text", now);
    CHECK(view()->form == MEDIA_AS_TEXT && view()->text && !os_key(s, HS_OK, now));
    press(s, "b", now);

    // Deleting asks first.
    press(s, ">", now);
    frame(s, "files-options", now);
    press(s, "do", now);
    frame(s, "files-delete", now);
    press(s, "b", now);
    CHECK(media_count() == 6);
    press(s, ">", now);
    press(s, "do", now);
    press(s, "o", now);
    CHECK(media_count() == 5);

    // One with a password asks until it fits, and the pages after that don't ask again.
    fake_media_password = "a";
    press(s, "o", now);
    now = come(s, now);
    CHECK(!os_typing(s));
    frame(s, "files-password", now);
    CHECK(os_typing(s));
    press(s, "3o", now);
    now = come(s, now);
    frame(s, "files-password-wrong", now);
    press(s, "2", now);
    now = wait_ms(s, now, 600);
    press(s, "o", now);
    now = come(s, now);
    CHECK(view()->state == MEDIA_SHOWN && !os_typing(s));
    press(s, "b", now);
    fake_media_password = NULL;

    // A file goes along with a new mail, and this tool is there again after it.
    press(s, ">", now);
    press(s, "o", now);
    frame(s, "files-mail", now);
    CHECK(!strcmp(s->app[0]->name, "New mail"));
    press(s, "e", now);
    return now;
}

// The list in Trains has the documents with a code for a gate, and opens one as a pass: its code at full light, and
// then what else it says.
static int64_t tickets(struct phone *s, int64_t now)
{
    CHECK(os_open(s, tool_find("trains"), now));
    press(s, "do", now);
    CHECK(s->app[0] == &tickets_app);
    frame(s, "tickets-searching", now += 1000);
    for (int i = 0; i < 20; ++i) now = come(s, now);    // each page that it looks at is one more wait
    frame(s, "tickets", now);
    CHECK(!os_bright(s, now));
    press(s, "o", now);
    now = come(s, now);                     // what it says, and then its code
    now = come(s, now);
    frame(s, "ticket", now);
    CHECK(view()->coded && view()->part.code && !strcmp(view()->part.path, "/phone/Documents/Train ticket.pdf"));
    CHECK(os_bright(s, now) && !os_bright(s, now + 600000) && !os_key(s, HS_RIGHT, now) && !os_key(s, HS_LEFT, now));
    press(s, "d", now);
    frame(s, "ticket-details", now);
    CHECK(!os_bright(s, now));
    press(s, "ddddddd", now);
    frame(s, "ticket-details-end", now);
    CHECK(!os_key(s, HS_DOWN, now));
    press(s, "b", now);
    frame(s, "ticket-again", now);
    CHECK(s->app[0] == &tickets_app && os_bright(s, now));
    press(s, "<", now);                     // the PDF itself, and Back is the code again
    now = come(s, now);
    CHECK(s->app[1] == &tickets_app && !view()->part.code && !os_bright(s, now));
    press(s, "b", now);
    now = come(s, now);
    CHECK(s->app[0] == &tickets_app && view()->coded && os_bright(s, now));
    press(s, "b", now);
    now = come(s, now);
    press(s, ">", now);
    frame(s, "ticket-delete", now);
    press(s, "b", now);
    now = come(s, now);
    CHECK(media_listed() == MEDIA_DOCUMENT && !strcmp(media_file(0)->name, "Train ticket.pdf"));
    press(s, "e", now);

    // With more PDF files than it remembers it looks through the newest ones, and then it's done.
    fake_media_letters = 90;
    CHECK(os_open(s, tool_find("trains"), now));
    press(s, "do", now);
    char last[MEDIA_PATH] = "";
    int waits = 0, after = 0;
    for (; waits < 600 && after < 20; ++waits, now = come(s, now)) {
        os_draw(s, now);
        after = strcmp(last, view()->part.path) ? 0 : after + 1;
        COPY(last, view()->part.path);
    }
    CHECK(waits < 600);
    frame(s, "tickets-many", now);
    press(s, "o", now);
    now = come(s, come(s, now));
    frame(s, "ticket-of-many", now);
    CHECK(view()->coded && !strcmp(view()->part.path, "/phone/Documents/Train ticket.pdf"));
    press(s, "e", now);

    // There and back in one file, with a page in between that has no code: two journeys in the list, each with its own page.
    fake_media_letters = 1;
    fake_media_return = true;
    CHECK(os_open(s, tool_find("trains"), now));
    press(s, "do", now);
    for (int i = 0; i < 20; ++i) now = come(s, now);
    frame(s, "tickets-return", now);
    press(s, "ddo", now);
    for (int i = 0; i < 4; ++i) now = come(s, now);
    frame(s, "ticket-return", now);
    CHECK(view()->coded && view()->part.page == 2 && !strcmp(files_name(view()->part.path), "Return ticket.pdf"));
    press(s, "l", now);
    for (int i = 0; i < 4; ++i) now = come(s, now);
    CHECK(view()->coded && view()->part.page == 0);
    press(s, "b", now);
    now = come(s, now);
    press(s, "e", now);
    // The one that goes next, until it has arrived, also after midnight
    struct trip trip;
    int day = when_number(&(struct tm){ .tm_year = 127, .tm_mon = 0, .tm_mday = 12 });
    CHECK(tickets_next(&trip, when_moment(day, 9*60 + 39)) && trip.day == day && trip.legs == 1 && trip.leg[0].leave == 9*60 + 8);
    CHECK(!strcmp(trip.leg[0].from, "YRK") && !strcmp(trip.leg[0].to, "LDS"));
    CHECK(tickets_next(&trip, when_moment(day, 9*60 + 41)) && trip.day == day + 1 && trip.leg[0].arrive == 24*60 + 14);
    CHECK(tickets_next(&trip, when_moment(day + 2, 13)) && !tickets_next(&trip, when_moment(day + 2, 15)));
    fake_media_letters = 0;
    fake_media_return = false;
    return now;
}

// What is in an archive opens like everything else, also another archive.
static int64_t archive(struct phone *s, int64_t now)
{
    now = only(s, 5, now);
    CHECK(media_listed() == MEDIA_ARCHIVE && media_count() == 1);
    press(s, "o", now);
    now = come(s, now);
    frame(s, "files-archive", now);
    CHECK(view()->form == MEDIA_AS_LIST);
    press(s, "do", now);
    now = come(s, now);
    now = come(s, now);
    now = come(s, now);
    frame(s, "files-in-archive", now);
    CHECK(!strcmp(view()->part.path, "/opened/1/Train ticket.pdf") && view()->state == MEDIA_SHOWN && !media_ours(view()->part.path));
    press(s, "b", now);
    now = come(s, now);
    CHECK(view()->form == MEDIA_AS_LIST);
    press(s, "do", now);                   // The next one is a picture.
    now = come(s, now);
    now = come(s, now);
    now = come(s, now);
    CHECK(!s->app[1] && !strcmp(view()->part.path, "/opened/2/Top of the hill.jpg"));
    frame(s, "files-picture-in-archive", now);
    press(s, "b", now);
    now = come(s, now);
    CHECK(!s->app[1] && view()->form == MEDIA_AS_LIST);
    press(s, "ddo", now);                  // And the phone doesn't know the last.
    now = come(s, now);
    now = come(s, now);
    now = come(s, now);
    frame(s, "files-unknown", now);
    CHECK(view()->state == MEDIA_UNKNOWN && !strcmp(files_right(view()->part.path), "Save"));
    press(s, "b", now);
    now = come(s, now);
    fake_media_state = MEDIA_LARGE;
    press(s, "o", now);
    now = come(s, now);
    frame(s, "files-too-large", now);
    fake_media_state = MEDIA_SHOWN;
    press(s, "b", now);
    now = come(s, now);
    CHECK(view()->form == MEDIA_AS_LIST);
    press(s, "b", now);
    CHECK(media_count() == 1);
    press(s, "b", now);
    return now;
}

// --- Another tool ---

static const char *attachment;
static char got[MEDIA_PATH];
static void chosen(const char *path) { snprintf(got, sizeof got, "%s", path); }

static enum app_action mail_key(enum handset_key key, int64_t now)
{
    (void)now;
    if (key == HS_RIGHT_SOFT) media_pick_file(chosen);
    else if (key == HS_LEFT_SOFT) media_pick(chosen);
    else app_show("files", attachment);
    return APP_DRAW;
}
static void mail_draw(int64_t now) { (void)now; ui_empty(UI_ICON_MESSAGES, "Messages", NULL); }
static const struct app mail = { .name = "Mail", .key = mail_key, .draw = mail_draw };

static int64_t others(struct phone *s, int64_t now)
{
    char longest[MEDIA_PATH];
    s->page = APP;
    s->app_origin = HOME;
    s->app[0] = &mail;

    // Its picture has no neighbours and can be saved, but not deleted.
    attachment = "/var/lib/openflip-mail/files/12/Beach at the end of summer.jpg";
    press(s, "o", now);
    now = come(s, now);
    frame(s, "files-picture-attachment", now);
    CHECK(!strcmp(view()->part.path, attachment));
    press(s, "r", now);
    CHECK(!strcmp(view()->part.path, attachment));
    press(s, ">", now);
    frame(s, "files-picture-saving", now);
    CHECK(media_kept() == MEDIA_KEEPING && !files_right(attachment));
    now = wait_ms(s, now, 700);
    frame(s, "files-picture-saved", now);
    now = wait_ms(s, now, 4000);
    os_draw(s, now);
    CHECK(media_kept() == MEDIA_KEPT && !bars());
    press(s, "b", now);
    CHECK(s->app[0] == &mail && !s->app[1]);

    // Its sound stops with the page, since the mail may take the file away.
    attachment = "/var/lib/openflip-mail/files/12/Recording 12.m4a";
    press(s, "o", now);
    now = come(s, now);
    frame(s, "files-sound-attachment", now);
    CHECK(plays("Recording 12.m4a", PLAY_ON));
    press(s, "b", now);
    CHECK(s->app[0] == &mail && play_now()->state == PLAY_NOTHING);

    // No room: it says so and can be tried again.
    fake_media_keeps = MEDIA_NO_ROOM;
    attachment = "/var/lib/openflip-mail/files/12/Timetable.pdf";
    press(s, "o", now);
    now = come(s, now);
    press(s, ">>", now);
    os_draw(s, now);
    now = wait_ms(s, now, 700);
    frame(s, "files-no-room", now);
    CHECK(files_right(attachment) && !strcmp(files_right(attachment), "Save"));
    fake_media_keeps = MEDIA_KEPT;
    press(s, "b", now);
    CHECK(s->app[0] == &mail);

    // A path as long as they get arrives whole.
    memset(longest, 'x', sizeof longest);
    memcpy(longest, "/a/", 3);
    memcpy(longest + sizeof longest - 5, ".jpg", 5);
    attachment = longest;
    press(s, "o", now);
    now = come(s, now);
    CHECK(!strcmp(view()->part.path, longest));
    press(s, "b", now);

    // Choosing one. Back chooses nothing.
    press(s, "<", now);
    now = come(s, now);
    press(s, "b", now);
    CHECK(s->app[0] == &mail && !*got);
    press(s, "<", now);
    now = come(s, now);
    frame(s, "files-picture-choose", now);
    press(s, "ro", now);
    CHECK(s->app[0] == &mail && !strcmp(got, "/phone/Pictures/Hills.jpg"));

    // Any file
    press(s, ">", now);
    now = come(s, now);
    now = come(s, now);
    frame(s, "files-choose", now);
    press(s, "<b", now);
    press(s, "do", now);
    CHECK(s->app[0] == &mail && !strcmp(got, "/phone/Documents/Train ticket.pdf"));
    press(s, "e", now);
    return now;
}

// A film ends with its page. It waits while something lies over it, and in the dark.
static int64_t films(struct phone *s, int64_t now)
{
    now = only(s, 2, now);
    frame(s, "files-films", now);
    CHECK(media_listed() == MEDIA_FILM && media_count() == 1);
    press(s, "o", now);
    now = come(s, now);
    frame(s, "files-film", now);
    CHECK(plays("VID_0042.mp4", PLAY_ON) && play_now()->film && bars() && play_now()->w > play_now()->h);
    now = wait_ms(s, now, 4000);
    CHECK(bars() && play_position() > 3500 && play_position() < 4500);
    press(s, "<", now);                     // The whole screen, and the time for a moment
    now = come(s, now);
    frame(s, "files-film-whole", now);
    CHECK(!bars() && play_now()->w < play_now()->h);
    now = wait_ms(s, now, 3000);
    frame(s, "files-film-whole-alone", now);
    press(s, "r", now);
    now = wait_ms(s, now, 100);
    frame(s, "files-film-whole-jump", now);
    CHECK(!bars() && play_position() > 16500 && play_position() < 18500);
    press(s, "b", now);
    os_draw(s, now);
    CHECK(files_playing() && bars());
    press(s, "<<", now);
    os_draw(s, now);
    CHECK(bars());
    press(s, "ll", now);
    CHECK(!play_position());
    press(s, "5", now);
    CHECK(play_position() == 24000);
    press(s, "o", now);
    now = wait_ms(s, now, 5000);
    frame(s, "files-film-paused", now);
    CHECK(plays("VID_0042.mp4", PLAY_PAUSED) && play_position() == 24000 && bars());
    press(s, "o", now);
    now = wait_ms(s, now, 500);
    os_key(s, HS_CLOSED, now);
    now = wait_ms(s, now, 2000);
    CHECK(play_now()->state == PLAY_PAUSED && play_position() < 25000);
    os_key(s, HS_OPENED, now);
    now = wait_ms(s, now, 300);
    CHECK(play_now()->state == PLAY_PAUSED);
    press(s, "o>", now);
    CHECK(play_now()->state == PLAY_PAUSED); // Behind the options
    press(s, "bo9", now);
    now = wait_ms(s, now, 100);
    press(s, "<", now);
    now = come(s, wait_ms(s, now, 6000));
    frame(s, "files-film-over", now);       // Back to its page, and ready to begin again
    CHECK(play_now()->state == PLAY_PAUSED && !play_position() && bars());
    press(s, "o", now);
    now = wait_ms(s, now, 1000);
    CHECK(play_now()->state == PLAY_ON && play_position() < 1500);
    press(s, "b", now);
    CHECK(play_now()->state == PLAY_NOTHING && media_listed() == MEDIA_FILM);
    press(s, "o", now);
    now = come(s, now);
    press(s, "e", now);
    CHECK(play_now()->state == PLAY_NOTHING);
    return now;
}

// Sound goes on without its page, and makes room like all music does.
static int64_t sounds(struct phone *s, int64_t now)
{
    int volume = setting(SET_media_volume), rings = setting(SET_ring_volume);
    now = only(s, 3, now);
    CHECK(media_listed() == MEDIA_SOUND && media_count() == 4);
    press(s, "o", now);
    now = come(s, now);
    frame(s, "files-recording", now);
    CHECK(plays("Recording 12.m4a", PLAY_ON) && !play_now()->song);
    now = wait_ms(s, now, 3000);
    press(s, "r", now);                     // A long one has no next
    CHECK(play_position() > 12000 && play_position() < 14000);
    now = hold_ms(s, HS_RIGHT, 17000, now); // Held it goes through all of it, and stops before the end
    CHECK(plays("Recording 12.m4a", PLAY_ON) && play_position() > play_now()->length - 5500);
    now = hold_ms(s, HS_LEFT, 17000, now);
    CHECK(play_position() < 1000);
    press(s, "b", now);
    now = come(s, now);
    frame(s, "files-sounds", now);
    CHECK(plays("Recording 12.m4a", PLAY_ON));
    now = hold_ms(s, HS_RIGHT, 700, now);   // This opened the player, and isn't meant for it
    CHECK(plays("Recording 12.m4a", PLAY_ON) && play_position() < 4000);
    press(s, "b", now);
    now = come(s, now);
    press(s, "do", now);
    now = come(s, now);
    now = wait_ms(s, now, 2000);
    frame(s, "files-song", now);
    CHECK(plays("01 First light.mp3", PLAY_ON) && play_now()->song && play_now()->count == 3);
    now = hold_ms(s, HS_RIGHT, 2000, now);  // Held it's the time, pressed it's the next song
    CHECK(plays("01 First light.mp3", PLAY_ON) && play_position() > 12000 && play_position() < 60000);
    press(s, "r", now);
    now = come(s, wait_ms(s, now, 400));
    now = wait_ms(s, now, 4000);
    CHECK(plays("02 Salt and rope.mp3", PLAY_ON));
    press(s, "l", now);                     // First to its beginning
    now = come(s, wait_ms(s, now, 400));
    now = wait_ms(s, now, 1000);
    CHECK(plays("02 Salt and rope.mp3", PLAY_ON) && play_position() < 1500);
    press(s, "9", now);
    now = wait_ms(s, now, 20000);
    CHECK(plays("03 Home before the rain.mp3", PLAY_ON));
    setting_set(SET_media_volume, 50);
    os_key(s, HS_UP, now);
    CHECK(setting(SET_media_volume) == 50);
    CHECK(os_key(s, HS_VOLUME_UP, now) && os_key(s, HS_VOLUME_UP, now));
    frame(s, "files-song-volume", now);
    CHECK(setting(SET_media_volume) == 60 && setting(SET_ring_volume) == rings);
    now = wait_ms(s, now, 3000);

    // On Home, outside, and back in Files
    press(s, "e", now);
    now = wait_ms(s, now, 300);
    frame(s, "files-on-home", now);
    CHECK(s->page == HOME && plays("03 Home before the rain.mp3", PLAY_ON));
    press(s, ">", now); // Home's right softkey goes back to what plays
    CHECK(s->app[0] == &files_app);
    press(s, "e", now);
    now = wait_ms(s, now, 300);
    os_key(s, HS_CLOSED, now);
    now = wait_ms(s, now, 300);
    frame(s, "cover-playing", now);
    CHECK(os_key(s, HS_MEDIA, now) && plays("03 Home before the rain.mp3", PLAY_PAUSED));
    CHECK(!os_key(s, HS_VOLUME_UP, now));
    CHECK(os_key(s, HS_MEDIA, now) && os_key(s, HS_VOLUME_UP, now) && plays("03 Home before the rain.mp3", PLAY_ON));
    os_key(s, HS_OPENED, now);
    fake_phone_ring("555 0142");
    now = wait_ms(s, now, 700);
    CHECK(s->call && play_now()->state == PLAY_PAUSED);
    press(s, "<", now);
    end_calls(s, now);
    now = wait_ms(s, now + 9000, 1000);
    CHECK(play_now()->state == PLAY_ON);
    CHECK(os_open(s, tool_find("files"), now));
    now = come(s, now);
    frame(s, "files-song-again", now);

    // What begins last is heard. The other waits, also for the button on the cable.
    fake_spotify_start();
    spotify_play(SPOTIFY_LIKED, NULL, 0);
    now = wait_ms(s, now, 1500);
    CHECK(spotify_now()->state == SPOTIFY_PLAYS && play_now()->state == PLAY_PAUSED);
    press(s, "o", now);
    now = wait_ms(s, now, 1500);
    CHECK(spotify_now()->state == SPOTIFY_PAUSED && play_now()->state == PLAY_ON);
    CHECK(os_key(s, HS_TAP, now) && play_now()->state == PLAY_PAUSED && os_key(s, HS_TAP, now) && play_now()->state == PLAY_ON);
    CHECK(os_key(s, HS_MEDIA, now) && play_now()->state == PLAY_PAUSED && spotify_now()->state == SPOTIFY_PAUSED);
    fake_spotify_empty();

    // Once the last one is over, it's quiet.
    press(s, "o9", now);
    now = wait_ms(s, now, 26000);
    frame(s, "files-song-over", now);
    CHECK(plays("03 Home before the rain.mp3", PLAY_OVER));
    press(s, "b", now);
    now = come(s, now);
    CHECK(play_now()->state == PLAY_NOTHING);

    // The one that is deleted stops.
    press(s, "o", now);
    now = come(s, now);
    int count = media_count();
    CHECK(play_now()->state == PLAY_ON);
    press(s, ">", now);
    press(s, "do", now);
    os_draw(s, now);
    press(s, "o", now);
    now = come(s, now);
    CHECK(media_count() == count - 1 && play_now()->state == PLAY_NOTHING);

    // A damaged one says so, and the next one can still be heard.
    fake_media_state = MEDIA_UNREADABLE;
    press(s, "o", now);
    now = come(s, now);
    frame(s, "files-sound-damaged", now);
    CHECK(play_now()->state == PLAY_FAILED);
    fake_media_state = MEDIA_SHOWN;
    press(s, "be", now);
    setting_set(SET_media_volume, volume);
    return now;
}

static void kinds(void)
{
    CHECK(media_kind("a.JPG", NULL) == MEDIA_PICTURE && media_kind("b.jpeg", NULL) == MEDIA_PICTURE);
    CHECK(media_kind("c.pdf", NULL) == MEDIA_DOCUMENT && media_kind("attachment", "application/pdf") == MEDIA_DOCUMENT);
    CHECK(media_kind("Plan.DOCX", "application/octet-stream") == MEDIA_DOCUMENT && media_kind("notes.txt", "text/plain; charset=utf-8") == MEDIA_DOCUMENT);
    CHECK(media_kind("all.zip", NULL) == MEDIA_ARCHIVE && media_kind("a.exe", NULL) == MEDIA_NONE);
    CHECK(media_kind("d.pdf.exe", NULL) == MEDIA_NONE && media_kind("jpg", NULL) == MEDIA_NONE && media_kind(NULL, NULL) == MEDIA_NONE);
    CHECK(media_kind("e", "image/webp; name=\"e\"") == MEDIA_PICTURE);
    static const struct { const char *name, *mime, *out; } names[] = {
        { "Timetable.pdf", "application/pdf", "Timetable.pdf" }, { "../../etc/Time\x01table", "application/pdf", "Timetable.pdf" },
        { "C:\\Temp\\a.b", "text/plain; charset=utf-8", "a.b.txt" }, { "report.aspx", "application/PDF", "report.aspx.pdf" },
        { "photo\u202egpj.exe", "application/octet-stream", "photogpj.exe" }, { "...", NULL, "file" }, { "", "image/png", "file.png" },
        { "  .hidden. ", "", "hidden" }, { "Gr\u00fc\u00dfe.JPG", "image/jpeg", "Gr\u00fc\u00dfe.JPG" },
        { "one that is much too long for its room.docx", NULL, "one that is much.docx" },
        { "\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9.pdf", NULL, "\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9.pdf" }
    };
    for (size_t i = 0; i < sizeof names / sizeof *names; ++i) {
        char out[22];
        media_name(out, sizeof out, names[i].name, names[i].mime);
        if (strcmp(out, names[i].out)) printf("%s: %s\n", names[i].name, out);
        CHECK(!strcmp(out, names[i].out));
    }
    CHECK(media_kind("IMG_1.HEIC", NULL) == MEDIA_PICTURE && media_kind("film.mkv", NULL) == MEDIA_FILM && media_kind("x", "audio/mpeg") == MEDIA_SOUND);
    CHECK(media_stem("01 First light.mp3") == 14 && media_stem("Ch. 2 of it") == 11 && media_stem(".ogg") == 4);
}

void media_test(void)
{
    struct phone s = { .page = HOME };
    int64_t now = 90000000;
    kinds();
    now = others(&s, now);
    now = mixed(&s, now);
    now = archive(&s, now);
    now = pictures(&s, now);
    now = films(&s, now);
    now = sounds(&s, now);
    now = documents(&s, now);
    tickets(&s, now);
}
