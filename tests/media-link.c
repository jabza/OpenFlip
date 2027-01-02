// The shell's side of pictures and PDF pages with real files and the real process.
// tests/media.py builds and runs it: media-link FIXTURES, with an empty home and card.
#define _GNU_SOURCE
#include "lang.h"
#include "media.h"
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #expr); exit(1); } } while (0)

// The phone is Polish here, which polish.txt needs to be read right.
const char *lang_code(void) { return "pl"; }
const char *T(const char *text) { (void)text; return ","; }

static const char *fixtures, *home, *card;
static bool dark;

static int64_t clock_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

// As the shell's loop, until it's true. What a screen asks for, it asks at each draw.
static bool until(bool (*done)(void), int ms)
{
    for (int64_t end = clock_ms() + ms; clock_ms() < end;) {
        media_update(clock_ms(), dark);
        if (done()) return true;
        struct pollfd peers[MEDIA_PEERS];
        int wait = media_wait(peers, 1000, clock_ms());
        CHECK(wait >= 0);
        poll(peers, MEDIA_PEERS, wait);
    }
    return false;
}

static bool listed(void) { return !media_listing(); }
static bool looked(void) { return !media_view()->busy; }
static bool saved(void) { return media_kept() != MEDIA_KEEPING; }

static void copy(const char *name, const char *folder, const char *as, int age)
{
    char from[600], to[600], bytes[40000];
    snprintf(from, sizeof from, "%s/%s", fixtures, name);
    snprintf(to, sizeof to, "%s/%s", folder, as);
    int in = open(from, O_RDONLY), out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    ssize_t n = read(in, bytes, sizeof bytes);
    CHECK(in >= 0 && out >= 0 && n > 0 && n < (ssize_t)sizeof bytes && write(out, bytes, (size_t)n) == n);
    struct timespec times[2] = { { .tv_sec = 1700000000 - age }, { .tv_sec = 1700000000 - age } };
    futimens(out, times);
    close(in);
    close(out);
}

static const struct media_view *look(struct media_part part, const char *folder, const char *name)
{
    if (!part.zoom) part.zoom = 1;
    part.w = 240;
    part.h = 320;
    snprintf(part.path, sizeof part.path, "%s/%s", folder, name);
    media_show(&part);
    CHECK(until(looked, 15000));
    return media_view();
}

static void lists(void)
{
    char path[600];
    media_list(MEDIA_PICTURE);
    CHECK(media_listed() == MEDIA_PICTURE && until(listed, 3000) && !media_count());
    snprintf(path, sizeof path, "%s/DCIM", card);
    mkdir(path, 0700);
    copy("photo.jpg", path, "new.JPG", 10);
    copy("still.png", path, "old.png", 1000);
    copy("pages.pdf", path, "pages.pdf", 50);
    copy("club.zip", path, "club.zip", 60);
    copy("make.py", path, "nothing for Files", 5);
    snprintf(path, sizeof path, "%s/Android", card);
    mkdir(path, 0700);
    copy("still.png", path, "cache.png", 1);
    snprintf(path, sizeof path, "%s/.thumb.jpg", card);
    copy("photo.jpg", card, ".thumb.jpg", 1);
    snprintf(path, sizeof path, "%s/link.jpg", card);
    CHECK(!symlink("/etc/passwd", path));
    close(open("/dev/null", O_RDONLY));
    media_list(MEDIA_PICTURE);
    CHECK(until(listed, 3000) && media_count() == 2);
    CHECK(!strcmp(media_file(0)->name, "new.JPG") && !strcmp(media_file(1)->name, "old.png") && !media_file(2));
    CHECK(media_file(0)->when == (1700000000LL - 10) * 1000 && media_ours(media_file(0)->path));
    // The newest wish counts, whichever list is ready first.
    media_list(MEDIA_PICTURE);
    media_list(MEDIA_DOCUMENT);
    CHECK(!media_count() && until(listed, 3000) && media_count() == 1 && !strcmp(media_file(0)->name, "pages.pdf"));
    // All of them, also one of a kind that the phone doesn't know
    media_list(MEDIA_ALL);
    CHECK(until(listed, 3000) && media_count() == 5 && !strcmp(media_file(0)->name, "nothing for Files"));
    CHECK(media_file(0)->kind == MEDIA_NONE && media_file(1)->kind == MEDIA_PICTURE && media_file(3)->kind == MEDIA_ARCHIVE);
    media_list(MEDIA_NONE);
    CHECK(!media_count() && !media_listing());
}

static void keeps(void)
{
    char path[600], expected[600];
    struct stat info;
    snprintf(path, sizeof path, "%s/photo.jpg", fixtures);
    CHECK(!media_ours(path));
    for (int i = 1; i <= 3; ++i) {
        CHECK(media_keep(path) && until(saved, 3000) && media_kept() == MEDIA_KEPT);
        if (i == 1) snprintf(expected, sizeof expected, "%s/Pictures/photo.jpg", home);
        else snprintf(expected, sizeof expected, "%s/Pictures/photo %d.jpg", home, i);
        CHECK(!stat(expected, &info) && (info.st_mode & 0777) == 0600 && info.st_size == 21253);
    }
    snprintf(path, sizeof path, "%s/pages.pdf", fixtures);
    CHECK(media_keep(path) && until(saved, 3000));
    snprintf(expected, sizeof expected, "%s/Documents/pages.pdf", home);
    CHECK(!access(expected, R_OK) && media_ours(expected));
    // No link, no folder, nothing that isn't there, and no rest of it afterwards
    snprintf(path, sizeof path, "%s/link.jpg", card);
    CHECK(media_keep(path) && until(saved, 3000) && media_kept() == MEDIA_NOT_KEPT);
    CHECK(media_keep("/nowhere/a.jpg") && until(saved, 3000) && media_kept() == MEDIA_NOT_KEPT);
    CHECK(media_keep("/etc") && until(saved, 3000) && media_kept() == MEDIA_NOT_KEPT);
    snprintf(expected, sizeof expected, "%s/Pictures/.part", home);
    CHECK(access(expected, F_OK));
    // Only the phone's own are deleted.
    media_list(MEDIA_PICTURE);
    CHECK(until(listed, 3000) && media_count() == 5);
    snprintf(path, sizeof path, "%s/photo.jpg", fixtures);
    media_delete(path);
    snprintf(path, sizeof path, "%s/Pictures/../../keep.jpg", home);
    media_delete(path);
    snprintf(path, sizeof path, "%s", media_file(0)->path);
    media_delete(path);
    CHECK(media_count() == 4);
    media_list(MEDIA_PICTURE);
    CHECK(until(listed, 3000) && media_count() == 4 && access(path, F_OK));
    snprintf(path, sizeof path, "%s/photo.jpg", fixtures);
    CHECK(!access(path, R_OK));
}

static const char *const small[] = { "photo.jpg", "make.py", "still.webp", "nothing.png" };
static bool thumbs_done(void)
{
    bool all = true, bad;
    for (int i = 0; i < 4; ++i) {
        char path[600];
        snprintf(path, sizeof path, "%s/%s", fixtures, small[i]);
        const uint16_t *pixels = media_thumb(path, &bad);
        all &= pixels || bad;
        if (pixels || bad) CHECK(bad == (i == 1 || i == 3));
        if (pixels && i == 0) CHECK((pixels[38] >> 5 & 63) > 32 && !(pixels[38] >> 15)); // Green
    }
    return all;
}

static bool taken(void) { const char *path; return media_taken(&path) != MEDIA_WAITING; }

static void takes(void)
{
    char path[600];
    const char *first, *out;
    struct stat info;
    const struct media_view *v = look((struct media_part){0}, fixtures, "club.zip");
    CHECK(v->form == MEDIA_AS_LIST && strstr(v->text, "1\tPhotos/Hill.png\n"));
    media_take(1, "Hill.png");
    CHECK(until(taken, 5000) && media_taken(&first) == MEDIA_SHOWN && !stat(first, &info) && info.st_size == 221 && (info.st_mode & 0777) == 0600);
    snprintf(path, sizeof path, "%s", first);
    CHECK(strstr(path, "/Hill.png") && !media_ours(path) && media_view()->form == MEDIA_AS_LIST);
    // A name can't lead out of its folder.
    media_take(2, "../../evil.txt");
    CHECK(until(taken, 5000) && media_taken(&out) == MEDIA_SHOWN && strstr(out, "/evil.txt") && !strstr(out, ".."));
    media_take(77, "a");
    CHECK(until(taken, 5000) && media_taken(&out) == MEDIA_UNREADABLE);
    // It opens like any other, can be kept, and goes away with the archive.
    media_keep(path);
    CHECK(until(saved, 3000) && media_kept() == MEDIA_KEPT);
    media_untake();
    for (int i = 0; i < 100 && !access(path, F_OK); ++i) usleep(20000);
    CHECK(access(path, F_OK));
    snprintf(path, sizeof path, "%s/Pictures/Hill.png", home);
    CHECK(!access(path, R_OK));
}

static void looks(void)
{
    const struct media_view *v = look((struct media_part){0}, fixtures, "photo.jpg");
    CHECK(v->state == MEDIA_SHOWN && v->pages == 1 && v->part.w == 240 && v->part.h == 320 && v->closer);
    CHECK((v->pixels[120] & 31) > 20);
    // The last picture stays while the next one is drawn, in other memory.
    const uint16_t *last = v->pixels;
    v = look((struct media_part){ .zoom = 2, .x = 5000 }, fixtures, "photo.jpg");
    CHECK(v->pixels != last && v->part.x == 240 && v->width == 480 && (last[120] & 31) > 20);
    CHECK(until(thumbs_done, 10000));
    v = look((struct media_part){ .zoom = 4 }, fixtures, "photo.jpg"); // Thumbnails took its place in the process
    CHECK(v->state == MEDIA_SHOWN && v->width == 960);

    v = look((struct media_part){ .page = 1 }, fixtures, "pages.pdf");
    CHECK(v->state == MEDIA_SHOWN && v->pages == 3);
    v = look((struct media_part){ .page = 1, .words = true }, fixtures, "pages.pdf");
    CHECK(v->text && !strcmp(v->text, "Page 2 of the test\nIt goes on here."));
    v = look((struct media_part){ .password = "no" }, fixtures, "locked.pdf");
    CHECK(v->state == MEDIA_PASSWORD_NEEDED);
    v = look((struct media_part){ .password = "open it" }, fixtures, "locked.pdf");
    CHECK(v->state == MEDIA_SHOWN);
    // Each in the form that suits it
    v = look((struct media_part){0}, fixtures, "report.docx");
    CHECK(v->state == MEDIA_SHOWN && v->form == MEDIA_AS_BOOK && v->part.h == 320 && v->pages >= 1 && !*v->title);
    v = look((struct media_part){ .page = 9 }, fixtures, "story.epub");
    CHECK(v->form == MEDIA_AS_BOOK && v->part.page == 9 && v->asked == 9);
    v = look((struct media_part){ .page = 9, .zoom = 2 }, fixtures, "story.epub");
    CHECK(v->part.page > 9 && v->asked == 9 && v->part.zoom == 2); // Where the same words are now
    v = look((struct media_part){ .page = 1 }, fixtures, "budget.xlsx");
    CHECK(v->form == MEDIA_AS_TABLE && v->pages == 2 && !strcmp(v->title, "Hours"));
    v = look((struct media_part){0}, fixtures, "polish.txt");
    CHECK(v->form == MEDIA_AS_TEXT && v->text && strstr(v->text, "\305\274\303\263\305\202\304\207"));
    v = look((struct media_part){0}, fixtures, "make.py");
    CHECK(v->form == MEDIA_AS_TEXT && !strncmp(v->text, "\"\"\"Makes", 8));
    // The confined program may do all that these need, on the processor it runs on.
    static const struct { const char *name; enum media_form form; } others[] = {
        { "report.odt", MEDIA_AS_BOOK }, { "report.doc", MEDIA_AS_BOOK }, { "report.rtf", MEDIA_AS_BOOK }, { "talk.pptx", MEDIA_AS_BOOK },
        { "talk.odp", MEDIA_AS_BOOK }, { "talk.ppt.gz", MEDIA_AS_BOOK }, { "story.fb2", MEDIA_AS_BOOK }, { "page.html", MEDIA_AS_BOOK },
        { "notes.md", MEDIA_AS_BOOK }, { "ann.vcf", MEDIA_AS_TEXT }, { "meeting.ics", MEDIA_AS_TEXT }, { "budget.ods", MEDIA_AS_TABLE },
        { "budget.xls", MEDIA_AS_TABLE }, { "data.csv", MEDIA_AS_TABLE }, { "utf16.txt", MEDIA_AS_TEXT }, { "note.txt.gz", MEDIA_AS_TEXT },
    };
    for (size_t i = 0; i < sizeof others / sizeof *others; ++i) {
        v = look((struct media_part){0}, fixtures, others[i].name);
        if (v->state != MEDIA_SHOWN || v->form != others[i].form) printf("%s: %d as %d\n", others[i].name, (int)v->state, (int)v->form);
        CHECK(v->state == MEDIA_SHOWN && v->form == others[i].form);
    }
    takes();
    CHECK(look((struct media_part){0}, fixtures, "nothing.jpg")->state == MEDIA_MISSING);
    CHECK(look((struct media_part){0}, card, "link.jpg")->state == MEDIA_MISSING);
    CHECK(look((struct media_part){0}, "", "dev/null")->state == MEDIA_MISSING);

    // After a while in the dark the process ends. What was shown is still there, and more comes when asked.
    v = look((struct media_part){0}, fixtures, "photo.jpg");
    last = v->pixels;
    dark = true;
    for (int i = 0; i < 2; ++i) media_update(clock_ms() + i * 6000, dark);
    struct pollfd peers[MEDIA_PEERS];
    media_wait(peers, -1, clock_ms());
    CHECK(peers[0].fd < 0 && media_view()->pixels == last && media_view()->state == MEDIA_SHOWN && !media_view()->busy);
    dark = false;
    CHECK(look((struct media_part){ .zoom = 2 }, fixtures, "photo.jpg")->width == 480);

    // None at all
    media_close();
    CHECK(media_view()->state == MEDIA_WAITING);
    setenv("OPENFLIP_MEDIA", "/bin/false", 1);
    v = look((struct media_part){0}, fixtures, "photo.jpg");
    CHECK(v->state == MEDIA_UNREADABLE || v->state == MEDIA_UNAVAILABLE);
    unsetenv("OPENFLIP_MEDIA");
    media_close();
    CHECK(look((struct media_part){0}, fixtures, "photo.jpg")->state == MEDIA_UNAVAILABLE);
    media_close();
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    fixtures = argv[1];
    home = getenv("STATE_DIRECTORY");
    card = getenv("OPENFLIP_CARD");
    CHECK(media_wait((struct pollfd[MEDIA_PEERS]){0}, 77, clock_ms()) == 77); // Nothing to do, so no waking up
    lists();
    keeps();
    looks();
    puts("OPENFLIP_MEDIA_LINK_OK");
}
