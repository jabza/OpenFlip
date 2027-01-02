// Actual LVGL rendering, with a synthetic keypad, scanner and join service.
#include "../native/wifi-setup.c"
#include <assert.h>

static uint16_t pixels[240 * 320] __attribute__((aligned(8)));
static const enum handset_key *sequence;
static size_t remaining;
static int scan_result, scans, joins;
static bool fail_once, draw_failure, closed;
static bool holds;
static bool camera_ready;
static int camera_count;
struct qr_camera { int active; };
static struct qr_camera camera;
struct qr_camera *qr_camera_open(void)
{
    camera_count++;
    return camera_ready ? &camera : NULL;
}
int qr_camera_step(struct qr_camera *c, int ms, struct qr_result *result)
{
    assert(c == &camera && ms == 0);
    const char payload[] = "WIFI:T:WPA;S:Test network 11;P:12345678;;";
    memcpy(result->data, payload, sizeof payload);
    result->length = sizeof payload - 1;
    return 1;
}
void qr_camera_close(struct qr_camera *c) { assert(c == &camera); }
const uint8_t *qr_camera_preview(const struct qr_camera *c, unsigned *w, unsigned *h)
{
    (void)c; (void)w; (void)h;
    return NULL;
}
const uint16_t *qr_camera_view(const struct qr_camera *c, unsigned *w, unsigned *h)
{
    (void)c; (void)w; (void)h;
    return NULL;
}
int qr_camera_fd(const struct qr_camera *c) { (void)c; return -1; }
void handset_digit_holds(bool enabled) { holds = enabled; }

static bool has_label(const char *text)
{
    lv_obj_t *root = lv_screen_active();
    for (unsigned i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *o = lv_obj_get_child(root, i);
        if (lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), text)) return true;
    }
    return false;
}

int handset_open(void) { closed = false; return 0; }
void handset_close(void) { closed = true; }
int handset_draw(const uint16_t *frame)
{
    if (!frame) return 0;
    if (draw_failure) return -1;
    assert(frame == pixels && !frame[319 * 240]);
    if (drawing != WELCOME && drawing != READY && drawing != JOINING && drawing != SCANNING)
        assert(frame[283 * 240 + 8]);
    if (drawing == WELCOME) {
        assert(has_label("OpenFlip") && has_label("Set up Wi-Fi") && has_label("Start offline"));
        assert(!has_label("Scan QR code") && !has_label("OK") && !has_label("Select"));
        for (int y = 0; y < 56; ++y)
            for (int x = 0; x < 8; ++x)
                assert(frame[(37 + offset + y)*240 + 78 + (y < 28 ? y : 55-y) + x]);
    } else if (drawing == READY) {
        assert(has_label("Connected"));
        assert(has_label("Go to Home"));
    } else {
        assert(frame[30 * 240 + 8]);
        if (drawing == NETWORKS || drawing == NAME || drawing == PASSWORD)
            assert(has_label("BACK"));
    }
    assert(!has_label("12345678"));
    return 0;
}

enum handset_key handset_poll(int timeout)
{
    assert(remaining && timeout >= -1 && timeout <= KEY_TAP_MS);
    if (*sequence >= HS_HOLD_0 && *sequence <= HS_HOLD_9) assert(holds);
    remaining--;
    return *sequence++;
}

enum handset_key handset_poll_with_fd(int timeout, int fd)
{
    assert(fd == -1);
    return handset_poll(timeout);
}

int wifi_scan(char names[12][33])
{
    assert(has_label("Scanning..."));
    scans++;
    for (int i = 0; i < scan_result; ++i) snprintf(names[i], 33, "Test network %d", i);
    return scan_result;
}

int wifi_join(const char *name, const char *password)
{
    assert(has_label("Connecting..."));
    assert(!strcmp(name, scan_result > 0 ? "Test network 11" : "aB!"));
    assert(!strcmp(password, "12345678"));
    joins++;
    return fail_once && joins == 1;
}

static void play(const enum handset_key *keys, size_t length, int status)
{
    sequence = keys;
    remaining = length;
    scans = joins = 0;
    assert(wifi_setup() == status);
    assert(closed && remaining == 0);
}

static void test_editor(void)
{
    struct setup s = {0};
    bool covered[128] = {false};
    for (int mode = LOWER; mode <= UPPER; ++mode) {
        for (int digit = 0; digit < 10; ++digit) {
            change_page(&s, NAME);
            s.mode = mode;
            s.name[0] = 0;
            for (int i = 0; groups[digit][i]; ++i) {
                edit(&s, HS_DIGIT_0 + digit, i);
                covered[(unsigned char)(s.pending ? candidate(&s) : s.name[0])] = true;
            }
        }
    }
    // Held, a key gives its digit in place of the letter from the press.
    for (int digit = 0; digit < 10; ++digit) {
        change_page(&s, NAME);
        s.name[0] = 0;
        edit(&s, HS_DIGIT_0 + digit, 0);
        edit(&s, HS_HOLD_0 + digit, KEY_HOLD_MS);
        assert(!s.pending && strlen(s.name) == 1);
        covered[(unsigned char)s.name[0]] = true;
    }
    for (int i = 0; i < SYMBOLS; ++i) {
        change_page(&s, NAME);
        s.name[0] = 0;
        edit(&s, HS_STAR, 0);
        for (int j = 0; j < i; ++j) edit(&s, HS_RIGHT, j);
        edit(&s, HS_OK, 0);
        covered[(unsigned char)s.name[0]] = true;
    }
    for (int c = 32; c < 127; ++c) assert(covered[c]);

    s.name[0] = 0;
    edit(&s, HS_OK, 0);
    assert(s.page == NAME && s.error);
    edit(&s, HS_DIGIT_2, 0);
    edit(&s, HS_DIGIT_2, 100);
    edit(&s, HS_DIGIT_2, 100 + KEY_TAP_MS);
    assert(!strcmp(s.name, "b") && candidate(&s) == 'a');
    edit(&s, HS_BACK, 1000);
    assert(!s.pending && !strcmp(s.name, "b"));
    edit(&s, HS_RIGHT_SOFT, 1100);
    assert(!*s.name);
    edit(&s, HS_DIGIT_2, 1150);
    for (int n = 0; n < 10; ++n) edit(&s, HS_HOLD_0 + n, 1650 + n*501);
    assert(!strcmp(s.name, "a0123456789") && !s.pending && s.mode == LOWER);
    s.name[0] = 0;
    for (int i = 0; i < 33; ++i) append(&s, 'x');
    assert(strlen(s.name) == 32 && s.error);
    edit(&s, HS_OK, 1200);
    for (int i = 0; i < 7; ++i) append(&s, 'x');
    edit(&s, HS_OK, 1300);
    assert(s.page == PASSWORD && s.error);
    edit(&s, HS_DIGIT_2, 1400);
    assert(draw(&s) && has_label("*******") && has_label("a") && !has_label("xxxxxxx"));
    commit(&s);
    assert(draw(&s) && has_label("********") && !has_label("a"));
    for (int i = 0; i < 56; ++i) append(&s, 'x');
    assert(strlen(s.password) == 63 && s.error);
    assert(draw(&s) && has_label("63/63") && has_label("************************"));
    edit(&s, HS_LEFT_SOFT, 1600);
    for (unsigned i = 0; i < sizeof s.password; ++i) assert(!s.password[i]);
}

static char radio_error;
static void first(const enum handset_key *keys, size_t length, int status)
{
    sequence = keys;
    remaining = length;
    scans = joins = 0;
#ifdef OPENFLIP_WEB_RAM
    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair));
    assert(dup2(pair[0], STDIN_FILENO) == STDIN_FILENO);
    close(pair[0]);
    char reply = radio_error ? radio_error : 'Y';
    assert(send(pair[1], &reply, 1, 0) == 1);
#endif
    assert(wifi_first_run() == status);
    assert(!remaining && !holds);
#ifdef OPENFLIP_WEB_RAM
    char request;
    if (scans || radio_error)
        assert(recv(pair[1], &request, 1, MSG_DONTWAIT | MSG_TRUNC) == 1 && request == 'W');
    assert(recv(pair[1], &request, 1, MSG_DONTWAIT) == -1 && errno == EAGAIN);
    close(pair[1]);
#endif
}

static void test_first_run(void)
{
    scan_result = 12;
    assert(mkdir("state", 0700) == 0);
    assert(setenv("STATE_DIRECTORY", "relative", 1) == 0);
#ifndef OPENFLIP_WEB_RAM
    first(NULL, 0, 11);
#endif
    char path[1024];
    assert(getcwd(path, sizeof path) && strlen(path) + 7 < sizeof path);
    assert(setenv("STATE_DIRECTORY", strcat(path, "/state"), 1) == 0);
    first((enum handset_key[]){HS_END}, 1, 12);
    assert(access("state/setup-complete", F_OK));
#ifdef OPENFLIP_WEB_RAM
    const int status_offline = 10;
#else
    const int status_offline = 0;
#endif
    first((enum handset_key[]){HS_DOWN, HS_OK}, 2, status_offline);
    assert(!scans && !joins && !radio_error);
#ifndef OPENFLIP_WEB_RAM
    assert(!unlink("state/setup-complete"));
#else
    radio_error = '4';
    first((enum handset_key[]){HS_OK, HS_OK}, 2, 10);
    assert(!scans && !joins && has_label("Wi-Fi unavailable") && has_label("Radio did not start"));
    radio_error = '7';
    first((enum handset_key[]){HS_OK, HS_LEFT_SOFT, HS_UP, HS_OK, HS_OK}, 5, 10);
    assert(!scans && !joins && has_label("Clock not set"));
    radio_error = 0;
#endif
    enum handset_key skip[] = {
        HS_OK, HS_DOWN, HS_OK, HS_HOLD_6, HS_STAR, HS_LEFT_SOFT, HS_LEFT_SOFT, HS_LEFT_SOFT,
        HS_CLOSED, HS_OK, HS_OPENED, HS_DOWN, HS_OK
    };
    first(skip, sizeof skip / sizeof *skip, status_offline);
    assert(scans == 1 && joins == 0);
#ifdef OPENFLIP_WEB_RAM
    assert(access("state/setup-complete", F_OK));
    first((enum handset_key[]){HS_RIGHT_SOFT}, 1, 10);
#else
    struct stat st;
    assert(!stat("state/setup-complete", &st) && !st.st_size && (st.st_mode & 0777) == 0600);
    first(NULL, 0, 0); // second launch bypasses LVGL completely
    assert(!unlink("state/setup-complete"));
    assert(!symlink("missing", "state/setup-complete"));
    first(NULL, 0, 11);
    assert(!unlink("state/setup-complete"));
#endif
    enum handset_key join[] = {
        HS_OK, HS_UP, HS_UP, HS_OK, HS_HOLD_1, HS_HOLD_2, HS_HOLD_3, HS_HOLD_4,
        HS_HOLD_5, HS_HOLD_6, HS_HOLD_7, HS_HOLD_8, HS_OK, HS_OK
    };
    first(join, sizeof join / sizeof *join, 0);
    assert(scans == 1 && joins == 1);
#ifdef OPENFLIP_WEB_RAM
    assert(access("state/setup-complete", F_OK) && has_label("Go to Home"));
#else
    assert(!access("state/setup-complete", F_OK) && has_label("Go to Home"));
    first(NULL, 0, 0);
#endif
}

// Only the test binary can export the synthetic setup screens.
static void snapshot(struct setup *s, const char *name)
{
    s->entered = now_ms() - ENTER_MS;
    assert(draw(s));
    FILE *file = fopen(name, "wb");
    assert(file && fwrite(pixels, sizeof pixels, 1, file) == 1 && !fclose(file));
}

static void preview(void)
{
    struct setup s = { .first_run = true, .symbol = -1, .page = WELCOME, .radio_ready = true,
                       .names = {"Studio", "Workshop", "Garden"}, .count = 3, .name = "Studio" };
#ifdef OPENFLIP_WEB_RAM
#endif
    snapshot(&s, "welcome.rgb565");
    change_page(&s, NETWORKS);
    snapshot(&s, "networks.rgb565");
    change_page(&s, PASSWORD);
    for (int i = 0; i < 8; ++i) edit(&s, HS_HOLD_2, 500 * i);
    snapshot(&s, "password.rgb565");
    change_page(&s, READY);
    snapshot(&s, "connected.rgb565");
}

int main(void)
{
    lv_init();
    lv_display_t *display = lv_display_create(240, 320);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, pixels, NULL, sizeof pixels, LV_DISPLAY_RENDER_MODE_FULL);
    enum handset_key manual[] = {
        HS_DOWN, HS_OK, HS_DIGIT_2, HS_HASH, HS_DIGIT_2, HS_DIGIT_2, HS_STAR, HS_OK, HS_OK,
        HS_HOLD_1, HS_HOLD_2, HS_HOLD_3, HS_HOLD_4,
        HS_HOLD_5, HS_HOLD_6, HS_HOLD_7, HS_HOLD_8, HS_OK, HS_OK
    };
    scan_result = -1;
    fail_once = true;
    play(manual, sizeof manual / sizeof *manual, 0);
    assert(scans == 1 && joins == 2);
    scan_result = 12;
    fail_once = false;
    enum handset_key listed[] = {
        HS_RIGHT_SOFT, HS_UP, HS_UP, HS_OK, HS_HOLD_1,
        HS_HOLD_2, HS_HOLD_3, HS_HOLD_4, HS_HOLD_5, HS_HOLD_6, HS_HOLD_7, HS_HOLD_8, HS_OK
    };
    play(listed, sizeof listed / sizeof *listed, 0);
    assert(scans == 2 && joins == 1);
    assert(!camera_count);
    play((enum handset_key[]){HS_OK, HS_OK, HS_BACK}, 3, 10);
    assert(!joins && camera_count == 1);
    camera_ready = true;
    play((enum handset_key[]){HS_OK, HS_LEFT_SOFT, HS_BACK}, 3, 10);
    assert(!joins && camera_count == 2);
    play((enum handset_key[]){HS_OK, HS_OK}, 2, 0);
    assert(joins == 1 && camera_count == 3);
    camera_ready = false;
    play((enum handset_key[]){HS_DOWN, HS_OK, HS_DIGIT_1, HS_CLOSED}, 4, 10);
    assert(!joins);
    play((enum handset_key[]){HS_OK, HS_END}, 2, 10);
    play((enum handset_key[]){HS_BACK}, 1, 10);
    scan_result = 0;
    play((enum handset_key[]){HS_LEFT_SOFT}, 1, 10);
    test_editor();
    test_first_run();
    if (getenv("OPENFLIP_TEST_FRAMES")) preview();
    draw_failure = true;
    play(NULL, 0, 11);
    assert(!scans && !joins);
    puts("OPENFLIP_WIFI_SETUP_OK");
    return 0;
}
