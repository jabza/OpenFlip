// The shell's side of files, with real ones and the real process. Nobody hears the sound.
// tests/media.py builds and runs it: media-link FIXTURES, with an empty home and card.
#define _GNU_SOURCE
#include "lang.h"
#include "media/play.h"
#include "media/sound.h"
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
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
        play_update(clock_ms(), dark);
        if (done()) return true;
        struct pollfd peers[MEDIA_PEERS + 1];
        int wait = play_wait(&peers[MEDIA_PEERS], media_wait(peers, 1000, clock_ms()), clock_ms());
        CHECK(wait >= 0);
        poll(peers, MEDIA_PEERS + 1, wait < 20 ? wait : 20); // Often enough to see each state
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
    static const char *const others[][2] = { { "silent.webm", "Videos" }, { "song.ogg", "Music" } };
    for (int i = 0; i < 2; ++i) {
        snprintf(path, sizeof path, "%s/%s", fixtures, others[i][0]);
        CHECK(media_keep(path) && until(saved, 3000));
        snprintf(expected, sizeof expected, "%s/%s/%s", home, others[i][1], others[i][0]);
        CHECK(!access(expected, R_OK) && media_ours(expected));
        media_list(media_kind(expected, NULL));
        CHECK(until(listed, 3000) && media_count() && !strcmp(media_file(0)->path, expected));
    }
    media_list(MEDIA_NONE);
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

// What another program downloaded comes as an open file. It may still hold that one.
static bool there(void) { const char *path; return media_adopted(&path) != MEDIA_WAITING; }
static void adopts(void)
{
    char path[600];
    const char *out;
    struct stat info, had;
    snprintf(path, sizeof path, "%s/budget.xlsx", fixtures);
    int file = open(path, O_RDONLY), folder = open(fixtures, O_RDONLY | O_DIRECTORY), many[2];
    CHECK(file >= 0 && !fstat(file, &had) && lseek(file, 100, SEEK_SET) == 100 && !pipe(many));
    media_adopt(file, "../Budget.xlsx");
    close(file);
    CHECK(until(there, 5000) && media_adopted(&out) == MEDIA_SHOWN && !stat(out, &info) && info.st_size == had.st_size);
    CHECK((info.st_mode & 0777) == 0600 && info.st_ino != had.st_ino && strstr(out, "/Budget.xlsx") && !strstr(out, "..") && !media_ours(out));
    snprintf(path, sizeof path, "%s", out);
    CHECK(look((struct media_part){ .zoom = 1, .w = 240, .h = 264 }, "", path)->form == MEDIA_AS_TABLE);
    // Only a file, and not one that is larger than the room
    media_adopt(folder, "a");
    CHECK(until(there, 5000) && media_adopted(&out) == MEDIA_UNREADABLE);
    media_adopt(many[0], "a");
    CHECK(until(there, 5000) && media_adopted(&out) == MEDIA_UNREADABLE);
    file = memfd_create("huge", 0);
    CHECK(file >= 0 && !ftruncate(file, (off_t)1 << 50));
    media_adopt(file, "a");
    CHECK(until(there, 5000) && media_adopted(&out) == MEDIA_LARGE);
    close(file), close(folder), close(many[0]), close(many[1]);
    media_untake();
    for (int i = 0; i < 100 && !access(path, F_OK); ++i) usleep(20000);
    CHECK(access(path, F_OK));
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
    adopts();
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

// --- What plays ---

static enum playing wanted;
static int64_t place;
static bool reached(void) { return play_now()->state == wanted && play_position() >= place; }
static bool comes(enum playing state, int64_t at)
{
    wanted = state;
    place = at;
    bool so = until(reached, 8000);
    if (!so) fprintf(stderr, "%s: state %d at %lld\n", play_now()->path, (int)play_now()->state, (long long)play_position());
    return so;
}
static bool never(void) { return false; }
static int above(void)                    // The colour in the middle above: 1 blue, 2 green, 4 red
{
    const struct play_now *p = play_now();
    uint16_t c = p->pixels[10 * p->w + p->w / 2];
    return (c & 31) > 16 ? 1 : (c >> 5 & 63) > 32 ? 2 : c >> 11 > 16 ? 4 : 0;
}
static bool green(void) { return above() == 2; }
static bool song(const char *name) { return !strcmp(strrchr(play_now()->path, '/') + 1, name); }

static void open_one(const char *folder, const char *name, bool others)
{
    char path[600];
    snprintf(path, sizeof path, "%s/%s", folder, name);
    play_open(path, others, 50);
}

static void films(void)
{
    const struct play_now *p = play_now();
    open_one(fixtures, "film.mp4", false);
    CHECK(comes(PLAY_ON, 0) && p->film && p->sound && !p->song && p->w == 240 && p->h == 180 && above() == 1);
    CHECK(llabs(p->length - 2000) < 200 && !strcmp(p->title, "film") && play_busy());
    CHECK(comes(PLAY_ON, 700) && above() == 1 && until(green, 800) && play_position() >= 950);
    // Something else can be looked at meanwhile.
    CHECK(look((struct media_part){0}, fixtures, "photo.jpg")->state == MEDIA_SHOWN && play_now()->state == PLAY_ON);
    play_go(0);
    play_pause(true);
    until(never, 300);
    CHECK(p->state == PLAY_PAUSED && play_position() < 100 && above() == 1 && !play_busy());
    play_go(1500);                        // It shows that place, and stays there
    CHECK(until(green, 2000));
    play_fit(320, true);
    until(never, 300);
    CHECK(p->w == 240 && p->h == 320 && p->pixels[160 * 240 + 230] >> 5 & 32 && p->wide && play_position() < 1700);
    play_fit(320, false);
    play_pause(false);
    play_hush(true);                      // Somebody calls
    until(never, 300);
    CHECK(p->state == PLAY_PAUSED);
    play_hush(false);
    CHECK(comes(PLAY_OVER, p->length));
    play_pause(false);                    // Again, from the beginning
    CHECK(comes(PLAY_ON, 100) && play_position() < 1000);
    dark = true;
    CHECK(comes(PLAY_PAUSED, 100));
    dark = false;
    until(never, 100);
    CHECK(p->state == PLAY_PAUSED);
    // Without a loudspeaker a film goes on.
    extern bool sound_fake_missing;
    sound_fake_missing = true;
    play_go(0);
    play_pause(false);
    CHECK(comes(PLAY_ON, 600) && p->silent && comes(PLAY_OVER, p->length));
    sound_fake_missing = false;
    play_fit(320, true);                  // One that is upright stays so, and has 230 rows
    open_one(fixtures, "turned.mp4", false);
    CHECK(comes(PLAY_ON, 100) && !p->wide && p->w == 240 && p->h == 320);
    play_fit(230, false);
    until(never, 300);
    CHECK(p->h == 230 && p->w < 180);
    play_fit(320, false);
    open_one(fixtures, "silent.webm", false);
    CHECK(comes(PLAY_ON, 1200) && !p->sound && green() && comes(PLAY_OVER, p->length));
    play_close();
    CHECK(p->state == PLAY_NOTHING && !play_busy());
}

static void songs(void)
{
    const struct play_now *p = play_now();
    char folder[600], path[640];
    snprintf(folder, sizeof folder, "%s/Album", home);
    mkdir(folder, 0700);
    copy("song.mp3", folder, "1 First.mp3", 1);
    copy("song.ogg", folder, "2 Second.ogg", 3);
    copy("budget.xls", folder, "3 Damaged.mp3", 2);
    copy("song.m4a", folder, "10 Last.m4a", 2);
    copy("photo.jpg", folder, "cover.jpg", 2);
    open_one(folder, "1 First.mp3", true);
    CHECK(comes(PLAY_ON, 0) && p->song && !p->film && p->place == 0 && p->count == 4 && p->w == 50 && above() == 2);
    CHECK(!strcmp(p->title, "Evening") && !strcmp(p->by, "Ann"));
    play_go(1700);
    CHECK(comes(PLAY_ON, 1900) && comes(PLAY_OPENING, 0) && song("2 Second.ogg") && comes(PLAY_ON, 0) && !p->w);
    play_go(1700);                        // The next one is damaged, so it's left out.
    CHECK(comes(PLAY_ON, 1900) && comes(PLAY_OPENING, 0) && comes(PLAY_ON, 0) && song("10 Last.m4a") && p->place == 3);
    CHECK(!play_next(1) && play_next(-1) && comes(PLAY_FAILED, 0) && play_next(-1) && comes(PLAY_ON, 0) && song("2 Second.ogg"));
    // After a long pause the process is gone, and it still goes on from there.
    play_go(1200);
    play_pause(true);
    until(never, 200);
    play_update(clock_ms() + 11 * 60 * 1000, true);
    struct pollfd peer;
    CHECK(play_wait(&peer, 77, clock_ms()) == 77 && peer.fd < 0 && p->state == PLAY_PAUSED && llabs(play_position() - 1200) < 100);
    play_pause(false);
    CHECK(comes(PLAY_ON, 1200) && play_position() < 1700 && song("2 Second.ogg"));
    // Without a loudspeaker a song's clock stands still. It pauses by itself, so that the phone can sleep.
    extern bool sound_fake_missing;
    sound_fake_missing = true;
    until(never, 300);
    CHECK(p->state == PLAY_ON && p->silent && play_busy() && play_wait(&peer, 5000, clock_ms()) > 500);
    play_update(clock_ms() + 29 * 1000, true);
    CHECK(play_busy());
    play_update(clock_ms() + 31 * 1000, true);
    CHECK(p->state == PLAY_PAUSED && !play_busy());
    sound_fake_missing = false;
    play_pause(false);
    CHECK(comes(PLAY_ON, 1200) && !p->silent && song("2 Second.ogg"));
    open_one(folder, "10 Last.m4a", true);
    CHECK(comes(PLAY_ON, 0));
    play_go(1700);
    CHECK(comes(PLAY_OVER, 1900));

    // What isn't one
    open_one(folder, "cover.jpg", false);
    CHECK(comes(PLAY_FAILED, 0) && p->trouble == MEDIA_SHOWN);
    open_one(folder, "nothing.mp3", false);
    CHECK(comes(PLAY_FAILED, 0) && p->trouble == MEDIA_MISSING);
    snprintf(path, sizeof path, "%s/all damaged", home);
    mkdir(path, 0700);
    copy("locked.pdf", path, "a.mp3", 1);
    open_one(path, "a.mp3", true);
    CHECK(comes(PLAY_FAILED, 0));
    play_close();
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    fixtures = argv[1];
    home = getenv("STATE_DIRECTORY");
    card = getenv("OPENFLIP_CARD");
    // Nothing to do, so no waking up
    CHECK(media_wait((struct pollfd[MEDIA_PEERS]){0}, 77, clock_ms()) == 77 && play_wait(&(struct pollfd){0}, 77, clock_ms()) == 77);
    lists();
    keeps();
    films();
    songs();
    looks();
    puts("OPENFLIP_MEDIA_LINK_OK");
}
