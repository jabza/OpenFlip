// The Camera page in the real shell, with a made-up camera, keypad and screen. It
// must show every new picture once, also while there's a code in it, without
// drawing the page around it again, and sleep in between.
#define _GNU_SOURCE
#include "../native/os.h"
static bool tick(struct phone *s, int64_t now);
#define os_tick tick // to get at the phone that the shell keeps to itself
#define main shell_main
#include "../native/shell.c"
#undef main
#undef os_tick
#include <assert.h>
#include <sys/eventfd.h>

enum { EVERY_MS = 46 }; // the phone's sensor in good light

struct qr_camera { int event; int64_t opened; int number, seen; };
static struct qr_camera only;
static int opened, closed_again;
static bool code; // There is one in front of the camera
static uint16_t view[320 * 240];

struct qr_camera *qr_camera_open(void)
{
    assert(opened == closed_again);
    ++opened;
    only = (struct qr_camera){ .event = eventfd(0, EFD_NONBLOCK), .opened = monotonic_ms() };
    return &only;
}
void qr_camera_close(struct qr_camera *c) { assert(c == &only); close(c->event); ++closed_again; c->event = -1; }
static void film(void) // called often enough, by everything that waits
{
    if (opened == closed_again) return;
    int number = (int)((monotonic_ms() - only.opened) / EVERY_MS);
    if (number > only.number) {
        only.number = number;
        eventfd_write(only.event, 1);
    }
}
int qr_camera_fd(const struct qr_camera *c) { return c ? c->event : -1; }
int qr_camera_step(struct qr_camera *c, int timeout_ms, struct qr_result *out)
{
    eventfd_t count;
    assert(c == &only && !timeout_ms);
    eventfd_read(c->event, &count);
    if (c->number != c->seen) {
        c->seen = c->number;
        for (int i = 0; i < 320 * 240; ++i) view[i] = (uint16_t)c->number;
    }
    assert(out);
    if (!code || c->number % 5) return 0; // Four looks a second
    memcpy(out->data, "A code", 6);
    out->length = 6;
    return 1;
}
bool qr_camera_color(const struct qr_camera *c, uint16_t *to, unsigned w, unsigned h)
{
    if (!c || !c->seen) return false;
    memcpy(to, view, w * h * 2);
    return true;
}

int wifi_scan(char names[12][33]) { (void)names; return 0; }
int wifi_join(const char *name, const char *password) { (void)name, (void)password; return 1; }

// The screen: what it showed, and when something changed on it.
static uint16_t shown[320 * 240];
static int draws, whole, filled, above, waits;
int handset_open(void) { return 0; }
void handset_close(void) {}
int handset_self_test(void) { return 0; }
void handset_digit_holds(bool on) { (void)on; }
int64_t handset_key_ms(void) { return monotonic_ms(); }
bool handset_key_again(void) { return false; }
unsigned handset_presses(void) { return 1; }
int handset_draw(const uint16_t *frame)
{
    if (!frame) return 0;
    ++draws;
    if (memcmp(frame, shown, 28 * 480) || memcmp(frame + 290 * 240, shown + 290 * 240, 30 * 480)) ++whole;
    const uint16_t *body = frame + 28 * 240; // all one colour where the picture is, edge to edge
    if (*body && !memcmp(body, body + 1, 260 * 480 - 2)) ++filled;
    else if (*body && !memcmp(body, body + 1, 224 * 480 - 2)) ++above; // and here down to the line about a code
    memcpy(shown, frame, sizeof shown);
    return 0;
}
int handset_off(void) { return handset_draw(NULL); }

// What the owner does, one step after the other.
static struct phone *phone;
static bool moved;
static bool tick(struct phone *s, int64_t now)
{
    bool changed = moved;
    phone = s;
    moved = false;
    return os_tick(s, now) || changed;
}
static const struct step { const char *name; enum page page; enum handset_key key; bool code; int ms; } steps[] = {
    { "Home", HOME, HS_NONE, false, 600 },
    { "camera", CAMERA, HS_NONE, false, 2000 },
    { "kept picture", CAMERA, HS_OK, false, 1000 },
    { "camera again", CAMERA, HS_OK, false, 700 },
    { "camera with a code", CAMERA, HS_NONE, true, 1500 },
    { "its text", QR_TEXT, HS_RIGHT_SOFT, true, 500 },
    { "back from that", CAMERA, HS_BACK, false, 700 },
    { "Home again", HOME, HS_NONE, false, 300 },
};
static unsigned at;
static int64_t until;
static struct { int draws, whole, filled, above, waits; } after[sizeof steps / sizeof *steps];

static void check(void)
{
    for (unsigned i = 0; i < at; ++i)
        printf("%s %d ms: %d drawn, %d with the page around it, %d filled by the picture, %d above a line, %d waits\n", steps[i].name,
               steps[i].ms, after[i].draws, after[i].whole, after[i].filled, after[i].above, after[i].waits);
    // Each new picture once, and the page around it only when it comes up
    int films[] = { 1, 3, 4, 6 };
    for (int i = 0; i < 4; ++i) {
        int pictures = steps[films[i]].ms / EVERY_MS;
        assert(after[films[i]].draws >= pictures * 3 / 4 && after[films[i]].draws <= pictures + 3);
        assert(after[films[i]].whole <= 2);
    }
    // Nothing lies on or around the picture but the line about a code, which comes with the first look
    assert(after[1].filled >= after[1].draws - 2 && !after[1].above && after[6].filled >= after[6].draws - 2 && !after[6].above);
    assert(after[4].above + after[4].filled == after[4].draws && after[4].filled <= 6);
    // A kept picture and the text of a code cost nothing
    for (int i = 2; i < 6; i += 3) assert(after[i].draws <= 2 && after[i].waits <= 4);
    for (unsigned i = 0; i < at; ++i) assert(after[i].waits <= after[i].draws + 6);
    assert(opened == 3 && closed_again == 3);
    puts("OPENFLIP_CAMERA_PAGES_OK");
    exit(0);
}

enum handset_key handset_poll(int ms) { (void)ms; return HS_NONE; }
enum handset_key handset_poll_with_fd(int ms, int fd) { (void)ms, (void)fd; return HS_NONE; }
enum handset_key handset_poll_with_peers(int ms, int web, const struct pollfd *services, int count)
{
    (void)web;
    int64_t now = monotonic_ms();
    ++waits;
    if (now >= until) {
        if (until) {
            after[at].draws = draws;
            after[at].whole = whole;
            after[at].filled = filled;
            after[at].above = above;
            assert(phone->page == steps[at].page);
            after[at].waits = waits;
            ++at;
        }
        if (at == sizeof steps / sizeof *steps) check();
        draws = whole = filled = above = waits = 0;
        until = now + steps[at].ms;
        code = steps[at].code;
        if (steps[at].key != HS_NONE) return steps[at].key;
        phone->page = steps[at].page;
        moved = true;
        return HS_NONE;
    }
    struct pollfd all[HANDSET_SERVICES];
    assert(count <= HANDSET_SERVICES);
    memcpy(all, services, (size_t)count * sizeof *all);
    int64_t end = ms < 0 || now + ms > until ? until : now + ms;
    while (monotonic_ms() < end) { // the camera thread runs meanwhile
        film();
        if (poll(all, (nfds_t)count, 1) > 0) return HS_NONE;
    }
    return HS_NONE;
}

int main(void)
{
    char root[] = "/tmp/openflip-camera-pages-XXXXXX";
    assert(mkdtemp(root) && !chdir(root));
    ui_init();
    pixels = ui_frame();
    return session(true, false, false, NULL);
}
