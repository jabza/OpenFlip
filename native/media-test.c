// Gallery and PDF over the made-up files of media/fake.c, and how another tool
// shows, keeps and chooses one.
#include "test.h"
#include "app.h"
#include "media/fake.h"
#include "tools/viewer.h"
#include <string.h>

// What a screen asked for while it was drawn comes a moment later.
static int64_t come(struct phone *s, int64_t now)
{
    os_draw(s, now);
    return wait_ms(s, now, 100);
}

static const struct media_view *view(void) { return media_view(); }
static bool bars(void) { return ui_page_end() == UI_BOTTOM; }

static int64_t gallery(struct phone *s, int64_t now)
{
    char second[MEDIA_PATH];
    CHECK(os_open(s, tool_find("gallery"), now));
    now = come(s, now);
    int count = media_count();
    CHECK(count == 13);
    frame(s, "gallery", now);

    // Left and Right go through all of them, Up and Down stay in the column. Both ends wrap.
    press(s, "ldo", now);
    now = come(s, now);
    CHECK(!strcmp(view()->part.path, media_file(0)->path));
    press(s, "b", now);
    press(s, "ruo", now); // From the second one up to the last row, which has only one
    now = come(s, now);
    CHECK(!strcmp(view()->part.path, media_file(count - 1)->path));
    frame(s, "gallery-last", now);
    press(s, "b", now);
    frame(s, "gallery-end", now);
    press(s, "rro", now);
    now = come(s, now);
    snprintf(second, sizeof second, "%s", media_file(1)->path);
    CHECK(!strcmp(view()->part.path, second) && view()->width == 240 && view()->height == 320);

    // The bars go by themselves, and come back before a softkey does anything.
    frame(s, "gallery-picture", now);
    CHECK(bars() && os_next(s, now) < now + 4000);
    now = wait_ms(s, now, 4000);
    frame(s, "gallery-bare", now);
    CHECK(!bars());
    press(s, ">", now);
    frame(s, "gallery-picture-again", now);
    CHECK(bars() && !strcmp(view()->part.path, second));

    // Closer, across, and back to the whole picture before Back leaves it.
    press(s, "o", now);
    now = come(s, now);
    CHECK(view()->part.zoom == 2 && view()->part.x == 120 && view()->part.y == 160);
    frame(s, "gallery-closer", now);
    press(s, "rrrd", now);
    now = come(s, now);
    frame(s, "gallery-corner", now);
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
    frame(s, "gallery-turned", now);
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
    frame(s, "gallery-delete", now);
    press(s, "b", now);
    CHECK(media_count() == count);
    press(s, ">", now);
    press(s, "o", now);
    now = come(s, now);
    CHECK(media_count() == count - 1 && !strcmp(view()->part.path, media_file(1)->path) && strcmp(view()->part.path, second));
    press(s, "b", now);

    // One that can't be shown says so, and doesn't stop the others.
    fake_media_state = MEDIA_UNREADABLE;
    now = come(s, now);
    press(s, "o", now);
    now = come(s, now);
    frame(s, "gallery-damaged", now);
    CHECK(view()->state == MEDIA_UNREADABLE);
    fake_media_state = MEDIA_SHOWN;
    press(s, "r", now);
    now = come(s, now);
    CHECK(view()->state == MEDIA_SHOWN);
    fake_media_state = MEDIA_UNAVAILABLE;
    press(s, "r", now);
    now = come(s, now);
    frame(s, "gallery-unavailable", now);
    fake_media_state = MEDIA_SHOWN;
    press(s, "b", now);

    // All gone
    for (now = come(s, now); media_count();) press(s, ">o", now);
    frame(s, "gallery-empty", now);
    press(s, "b", now);
    CHECK(s->page != APP && media_listed() == MEDIA_NONE);
    return now;
}

static int64_t pdf(struct phone *s, int64_t now)
{
    CHECK(os_open(s, tool_find("pdf"), now));
    now = come(s, now);
    frame(s, "pdf", now);
    CHECK(media_count() == 3);

    // Down reads on, over the end of a page to the next one, and Up goes back to that end.
    press(s, "do", now);
    now = come(s, now);
    frame(s, "pdf-page", now);
    CHECK(view()->pages == 12 && view()->width == 240 && view()->part.h == UI_BOTTOM - UI_TOP);
    press(s, "d", now);
    now = come(s, now);
    int end = view()->part.y;
    CHECK(end == view()->height - view()->part.h && !view()->part.page);
    press(s, "d", now);
    now = come(s, now);
    CHECK(view()->part.page == 1 && !view()->part.y);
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
    frame(s, "pdf-number", now);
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
    frame(s, "pdf-closer", now);
    CHECK(view()->part.zoom == 2 && view()->part.x == 120 && view()->part.page == 11);
    press(s, "oo", now);
    now = come(s, now);
    CHECK(view()->part.zoom == 1);

    // The words alone, in the phone's letters.
    press(s, "<", now);
    now = come(s, now);
    frame(s, "pdf-words", now);
    CHECK(view()->part.words && strstr(view()->text, "agreement"));
    press(s, "d", now);
    frame(s, "pdf-words-end", now);
    press(s, "l", now);
    now = come(s, now);
    CHECK(view()->part.page == 10);
    press(s, "<", now);
    now = come(s, now);
    CHECK(!view()->part.words);
    press(s, "<", now);
    now = come(s, now);
    press(s, "b", now);                    // Back from the words is the page they're from
    now = come(s, now);
    CHECK(view()->pixels && !view()->part.words && view()->part.page == 10);
    press(s, "b>", now);
    frame(s, "pdf-delete", now);
    press(s, "o", now);
    CHECK(media_count() == 2);

    // One with a password asks until it fits, and the pages after that don't ask again.
    fake_media_password = "a";
    press(s, "uo", now);
    now = come(s, now);
    CHECK(!os_typing(s));
    frame(s, "pdf-password", now);
    CHECK(os_typing(s));
    press(s, "3o", now);
    now = come(s, now);
    frame(s, "pdf-password-wrong", now);
    press(s, "2", now);
    now = wait_ms(s, now, 600);
    press(s, "o", now);
    now = come(s, now);
    CHECK(view()->state == MEDIA_SHOWN && !os_typing(s));
    press(s, "b", now);
    fake_media_password = NULL;
    press(s, "e", now);
    return now;
}

// Trainline's list has the documents with a code for a gate, and opens one as its code alone, at full light.
static int64_t tickets(struct phone *s, int64_t now)
{
    CHECK(os_open(s, tool_find("trainline"), now));
    press(s, "do", now);
    CHECK(s->app[0] == &tickets_app);
    frame(s, "tickets-searching", now += 1000);
    for (int i = 0; i < 20; ++i) now = come(s, now);    // each page that it looks at is one more wait
    frame(s, "tickets", now);
    CHECK(!os_bright(s, now));
    press(s, "o", now);
    now = come(s, now);
    frame(s, "ticket", now);
    CHECK(view()->coded && view()->part.code && !strcmp(view()->part.path, "/phone/Documents/Train ticket.pdf"));
    CHECK(os_bright(s, now) && !os_bright(s, now + 600000) && !os_key(s, HS_RIGHT, now) && !os_key(s, HS_LEFT, now));
    press(s, "<", now);                     // the whole page, and Back is the code again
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
    CHECK(media_count() == 3);
    press(s, "e", now);
    return now;
}

// --- Another tool ---

static const char *attachment;
static char got[MEDIA_PATH];
static void chosen(const char *path) { snprintf(got, sizeof got, "%s", path); }

static enum app_action mail_key(enum handset_key key, int64_t now)
{
    (void)now;
    if (key == HS_LEFT_SOFT) media_pick(chosen);
    else app_show(media_kind(attachment, NULL) == MEDIA_PDF ? "pdf" : "gallery", attachment);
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
    frame(s, "gallery-attachment", now);
    CHECK(!strcmp(view()->part.path, attachment));
    press(s, "r", now);
    CHECK(!strcmp(view()->part.path, attachment));
    press(s, ">", now);
    frame(s, "gallery-saving", now);
    CHECK(media_kept() == MEDIA_KEEPING && !viewer_save_label(attachment));
    now = wait_ms(s, now, 700);
    frame(s, "gallery-saved", now);
    now = wait_ms(s, now, 4000);
    os_draw(s, now);
    CHECK(media_kept() == MEDIA_KEPT && !bars());
    press(s, "b", now);
    CHECK(s->app[0] == &mail && !s->app[1]);

    // No room: it says so and can be tried again.
    fake_media_keeps = MEDIA_NO_ROOM;
    attachment = "/var/lib/openflip-mail/files/12/Timetable.pdf";
    press(s, "o", now);
    now = come(s, now);
    press(s, ">", now);
    os_draw(s, now);
    now = wait_ms(s, now, 700);
    frame(s, "pdf-no-room", now);
    CHECK(viewer_save_label(attachment) && !strcmp(viewer_save_label(attachment), "Save"));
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
    frame(s, "gallery-choose", now);
    press(s, "ro", now);
    CHECK(s->app[0] == &mail && !strcmp(got, "/phone/Pictures/Hills.jpg"));
    press(s, "e", now);
    return now;
}

static void kinds(void)
{
    CHECK(media_kind("a.JPG", NULL) == MEDIA_PICTURE && media_kind("b.jpeg", NULL) == MEDIA_PICTURE);
    CHECK(media_kind("c.pdf", NULL) == MEDIA_PDF && media_kind("attachment", "application/pdf") == MEDIA_PDF);
    CHECK(media_kind("d.pdf.exe", NULL) == MEDIA_NONE && media_kind("jpg", NULL) == MEDIA_NONE && media_kind(NULL, NULL) == MEDIA_NONE);
    CHECK(media_kind("e", "image/webp; name=\"e\"") == MEDIA_PICTURE);
}

void media_test(void)
{
    struct phone s = { .page = HOME };
    int64_t now = 90000000;
    kinds();
    now = others(&s, now);
    now = gallery(&s, now);
    now = tickets(&s, now);
    pdf(&s, now);
}
