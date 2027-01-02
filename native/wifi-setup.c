// First run and standalone Wi-Fi setup share the same keypad and network UI.
#define _POSIX_C_SOURCE 200809L
#include "wifi-setup.h"
#include "handset.h"
#include "lang.h"
#include "mark.h"
#include "qr/scan.h"
#include <errno.h>
#include <fcntl.h>
#include <lvgl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

LV_FONT_DECLARE(ui_ink_16)

enum { BLACK = 0x000000, INK = 0xbcffba, GREEN = 0x31ff48, DIM = 0x83bb8a,
       RULE = 0x206930, FIELD = 0x081f0c, ALERT = 0xff8375 };
enum { VISIBLE_ROWS = 6, COLS = 8, SYMBOLS = 32 };
enum screen { WELCOME, SCANNING, NETWORKS, NAME, PASSWORD, JOINING, READY, UNAVAILABLE, QR_SCAN };
enum mode { LOWER, UPPER };
static const char *const modes[] = { "abc", "ABC" };
static const char *const groups[] = {
    " ", ".,!?-1", "abc2", "def3", "ghi4", "jkl5", "mno6", "pqrs7", "tuv8", "wxyz9"
};
static const char symbols[] = "!@#$%&*?-_+=.,:;/\\'\"()[]{}<>^~|\x60";
_Static_assert(sizeof symbols == SYMBOLS + 1, "punctuation grid");

struct setup {
    enum screen page;
    bool first_run, offline, radio_ready;
    int64_t entered;
    int count, selected;
    char names[12][33], name[33], password[64];
    enum mode mode;
    int symbol; // -1 outside the punctuation grid
    enum handset_key pending;
    unsigned choice;
    int64_t due;
    const char *error;
    const char *radio_error;
    struct scanner scanner;
};

static void erase(void *ptr, size_t size)
{
    volatile unsigned char *p = ptr;
    while (size--) *p++ = 0;
}

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static char *entry(struct setup *s) { return s->page == NAME ? s->name : s->password; }
static int capacity(const struct setup *s) { return s->page == NAME ? 32 : 63; }

static char candidate(const struct setup *s)
{
    char c = groups[s->pending - HS_DIGIT_0][s->choice];
    return s->mode == UPPER && c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
}

static void append(struct setup *s, char c)
{
    char *text = entry(s);
    int n = (int)strlen(text);
    if (n < capacity(s)) {
        text[n] = c;
        text[n + 1] = 0;
    } else s->error = "Character limit reached";
}

static void commit(struct setup *s)
{
    if (s->pending) append(s, candidate(s));
    s->pending = HS_NONE;
}

static void change_page(struct setup *s, enum screen page)
{
    s->page = page;
    s->entered = now_ms();
    s->error = NULL;
    s->pending = HS_NONE;
    s->symbol = -1;
    s->mode = LOWER;
}

static void edit(struct setup *s, enum handset_key key, int64_t now)
{
    s->error = NULL;
    if (s->symbol >= 0) {
        int delta = 0;
        if (key == HS_UP) delta = -COLS;
        if (key == HS_DOWN) delta = COLS;
        if (key == HS_LEFT) delta = -1;
        if (key == HS_RIGHT) delta = 1;
        if (key == HS_OK) append(s, symbols[s->symbol]);
        if (key == HS_LEFT_SOFT || key == HS_BACK || key == HS_STAR || key == HS_OK)
            s->symbol = -1;
        else s->symbol = (s->symbol + delta + SYMBOLS) % SYMBOLS;
        return;
    }
    if (key == HS_LEFT_SOFT) {
        erase(s->password, sizeof s->password);
        change_page(s, s->page == PASSWORD && s->selected == s->count ? NAME : NETWORKS);
        return;
    }
    if (key == HS_BACK || key == HS_RIGHT_SOFT || key == HS_LEFT) {
        char *text = entry(s);
        if (s->pending) s->pending = HS_NONE;
        else if (*text) text[strlen(text) - 1] = 0;
        else if (key == HS_BACK) change_page(s, NETWORKS);
        return;
    }
    if (s->pending && key == s->pending && now < s->due) {
        if (!groups[key - HS_DIGIT_0][++s->choice]) s->choice = 0;
        s->due = now + KEY_TAP_MS;
        return;
    }
    // The digit takes the place of what the press wrote.
    if (s->pending && key == s->pending - HS_DIGIT_0 + HS_HOLD_0) {
        if (s->choice) --s->choice; // That one was settled before the press
        else s->pending = HS_NONE;
    }
    commit(s);
    if (key == HS_HASH) s->mode = !s->mode;
    else if (key == HS_STAR) s->symbol = 0;
    else if (key >= HS_HOLD_0 && key <= HS_HOLD_9) append(s, '0' + key - HS_HOLD_0);
    else if (key >= HS_DIGIT_0 && key <= HS_DIGIT_9) {
        if ((int)strlen(entry(s)) < capacity(s)) {
            s->pending = key;
            s->choice = 0;
            s->due = now + KEY_TAP_MS;
        } else s->error = "Character limit reached";
    } else if (key == HS_OK) {
        if (s->page == NAME && !*s->name) s->error = "Enter a network name";
        else if (s->page == NAME) change_page(s, PASSWORD);
        else if (strlen(s->password) < 8) s->error = "Use at least 8 characters";
        else change_page(s, JOINING);
    }
}

static int draw_result;
static const struct scanner *viewfinder;
static enum screen drawing;
static int offset;
enum { TITLE_Y = 125, ENTER_MS = 140 };

// Enlarge the centered Ink title at integer scale on the full RGB565 buffer.
// Work upwards so each source row is consumed before it gets overwritten.
static void title_art(uint16_t *frame)
{
    uint16_t accent = lv_color_to_u16(lv_color_hex(GREEN));
    for (int y = 15; y >= 0; --y) {
        uint16_t row[120];
        memcpy(row, frame + (TITLE_Y + offset + y) * 240 + 60, sizeof row);
        uint16_t *dst = frame + (TITLE_Y + offset + y * 2) * 240;
        for (int x = 0; x < 120; ++x) dst[x*2] = dst[x*2 + 1] = row[x];
        memcpy(dst + 240, dst, 240 * sizeof *dst);
    }
    if (drawing == WELCOME) {
        openflip_mark(frame, 240, 65 + offset, 4, accent);
    } else {
        for (int y = -24; y <= 24; ++y) {
            for (int x = -24; x <= 24; ++x) {
                if (x*x + y*y > 24*24) continue;
                bool check = (x >= -12 && x <= -4 && abs(y - x - 11) <= 2) ||
                             (x >= -4 && x <= 12 && abs(y + x - 3) <= 2);
                frame[(65 + offset + y)*240 + 120 + x] = check ? 0 : accent;
            }
        }
    }
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    if (area->x1 == 0 && area->y1 == 0 && area->x2 == 239 && area->y2 == 319) {
        if (drawing == WELCOME || drawing == READY) title_art((uint16_t *)pixels);
        if (viewfinder) scan_preview(viewfinder, (uint16_t *)pixels);
        draw_result = handset_draw((const uint16_t *)pixels);
    }
    lv_display_flush_ready(display);
}

static lv_obj_t *rect(int x, int y, int w, int h, unsigned color)
{
    lv_obj_t *o = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

static void label(int x, int y, int width, lv_text_align_t align, unsigned color, const char *text)
{
    lv_obj_t *o = lv_label_create(lv_screen_active());
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, width, 16);
    lv_label_set_long_mode(o, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(o, &ui_ink_16, 0);
    lv_obj_set_style_text_align(o, align, 0);
    lv_obj_set_style_text_color(o, lv_color_hex(color), 0);
    lv_label_set_text(o, text);
}

static void line(int y, unsigned color, const char *text)
{
    label(8, y, 224, LV_TEXT_ALIGN_LEFT, color, text);
}

static void actions(const char *left, const char *center, const char *right)
{
    rect(8, 283, 224, 1, RULE);
    label(8, 294, 68, LV_TEXT_ALIGN_LEFT, GREEN, left);
    label(76, 294, 88, LV_TEXT_ALIGN_CENTER, INK, center);
    label(164, 294, 68, LV_TEXT_ALIGN_RIGHT, GREEN, right);
}

static void choice(int y, bool focused, const char *text)
{
    lv_obj_set_style_radius(rect(20, y, 200, 32, focused ? GREEN : FIELD), 6, 0);
    label(20, y + 8, 200, LV_TEXT_ALIGN_CENTER, focused ? BLACK : INK, text);
}

void scan_content(const struct scanner *s, bool setup)
{
    static const char *const refused[] = {
        [QR_WIFI_OTHER] = N_("This isn't a Wi-Fi code"), [QR_WIFI_TYPE] = N_("OpenFlip needs WPA2 Wi-Fi"),
        [QR_WIFI_HIDDEN] = N_("Hidden Wi-Fi isn't supported"), [QR_WIFI_NAME] = N_("Can't read the network name"),
        [QR_WIFI_PASSWORD] = N_("Can't read the password"),
    };
    const char *title = s->status == SCAN_UNAVAILABLE ? N_("Camera unavailable") :
                        s->status == SCAN_INVALID ? (setup || s->reason != QR_WIFI_OTHER ? refused[s->reason] : N_("Unsupported QR code")) :
                        s->status == SCAN_NETWORK ? (setup ? "Join this network?" : N_("Wi-Fi network")) : NULL;
    if (title) label(8, 107, 224, LV_TEXT_ALIGN_CENTER, INK, T(title));
    if (s->status == SCAN_NETWORK) {
        char first[29];
        snprintf(first, sizeof first, "%.28s", s->name);
        label(8, 141, 224, LV_TEXT_ALIGN_CENTER, GREEN, first);
        if (strlen(s->name) > 28) label(8, 160, 224, LV_TEXT_ALIGN_CENTER, GREEN, s->name + 28);
    } else if (s->status == SCAN_TEXT) {
        for (unsigned i = 0; i < strlen(s->text); i += 28) {
            char row[29];
            snprintf(row, sizeof row, "%.28s", s->text + i);
            line(62 + i / 28 * 23, INK, row);
        }
    }
    if (setup) {
        if (s->status == SCAN_UNAVAILABLE) choice(190, true, "Choose a network");
        actions("BACK", s->status == SCAN_NETWORK ? "JOIN" : "",
                s->status == SCAN_LIVE || s->status == SCAN_UNAVAILABLE ? "" : "RESCAN");
    }
}

static void introduction(const struct setup *s)
{
    bool welcome = s->page == WELCOME;
    int64_t age = now_ms() - s->entered;
    int left = age >= ENTER_MS ? 0 : ENTER_MS - (int)age;
    offset = (8 * left * left + ENTER_MS * ENTER_MS - 1) / (ENTER_MS * ENTER_MS);
    label(8, TITLE_Y + offset, 224, LV_TEXT_ALIGN_CENTER, 0xe5ffe4, welcome ? "OpenFlip" : "Connected");
    if (welcome) {
        label(8, 103 + offset, 224, LV_TEXT_ALIGN_CENTER, DIM, "Welcome to");
        choice(185, !s->offline, "Set up Wi-Fi");
        choice(225, s->offline, "Start offline");
    } else {
        char name[29];
        snprintf(name, sizeof name, "%.28s", s->name);
        label(8, 175, 224, LV_TEXT_ALIGN_CENTER, DIM, name);
        if (strlen(s->name) > 28) label(8, 192, 224, LV_TEXT_ALIGN_CENTER, DIM, s->name + 28);
        choice(225, true, "Go to Home");
    }
}

static void networks(const struct setup *s)
{
    line(40, INK, s->count ? "Choose a network" : s->error ? s->error : "No networks found");
    if (s->count) {
        char position[24];
        snprintf(position, sizeof position, "%u/%u", (unsigned)(s->selected + 2), (unsigned)(s->count + 2));
        label(164, 40, 68, LV_TEXT_ALIGN_RIGHT, DIM, position);
    }
    // -1 is the QR action. Preserve the network and manual-entry indices.
    int first = s->selected >= VISIBLE_ROWS - 1 ? s->selected - VISIBLE_ROWS + 1 : -1;
    for (int i = first; i <= s->count && i < first + VISIBLE_ROWS; ++i) {
        int y = 66 + (i - first) * 28;
        bool focus = i == s->selected;
        if (focus) lv_obj_set_style_radius(rect(6, y, 228, 26, GREEN), 5, 0);
        const char *name = i < 0 ? "Scan QR code" : i == s->count ? "+ Enter network name" : s->names[i];
        char short_name[28];
        if (strlen(name) > 27) {
            snprintf(short_name, sizeof short_name, "%.18s...%s", name, name + strlen(name) - 6);
            name = short_name;
        }
        label(12, y + 5, 216, LV_TEXT_ALIGN_LEFT, focus ? BLACK : INK, name);
    }
    if (s->selected >= 0 && s->selected < s->count && strlen(s->names[s->selected]) > 27) {
        const char *name = s->names[s->selected];
        char first_line[29];
        snprintf(first_line, sizeof first_line, "%.28s", name);
        line(244, DIM, first_line);
        if (strlen(name) > 28) line(261, DIM, name + 28);
    }
    actions("BACK", "SELECT", "RESCAN");
}

static void editor(struct setup *s)
{
    bool secret = s->page == PASSWORD;
    const char *text = entry(s);
    int n = (int)strlen(text);
    char counter[16];
    snprintf(counter, sizeof counter, "%u/%u", (unsigned)n + !!s->pending, (unsigned)capacity(s));
    line(41, INK, secret ? "Password" : "Network name");
    label(164, 41, 68, LV_TEXT_ALIGN_RIGHT, DIM, counter);
    if (secret) {
        char first[29];
        snprintf(first, sizeof first, "%.28s", s->name);
        line(66, DIM, first);
        if (strlen(s->name) > 28) line(82, DIM, s->name + 28);
    } else line(66, DIM, "Match upper and lower case");

    // Only the uncommitted letter can appear on the panel. Never send
    // committed password characters to LVGL, even when the field scrolls.
    int start = n > 24 ? n - 24 : 0;
    char visible[25] = {0};
    if (secret) memset(visible, '*', n - start);
    else memcpy(visible, text + start, n - start);
    rect(8, 105, 224, 34, FIELD);
    rect(8, 138, 224, 1, GREEN);
    if (start) label(9, 114, 8, LV_TEXT_ALIGN_LEFT, DIM, "<");
    label(18, 114, 192, LV_TEXT_ALIGN_LEFT, INK, visible);
    int x = 18 + (n - start) * 8;
    if (s->pending) {
        char c[2] = {candidate(s), 0};
        rect(x, 112, 9, 20, GREEN);
        label(x, 114, 9, LV_TEXT_ALIGN_LEFT, BLACK, c[0] == ' ' ? "_" : c);
    } else rect(x, 114, 2, 16, GREEN);
    if (s->symbol >= 0) {
        for (int i = 0; i < SYMBOLS; ++i) {
            int sx = 8 + i % COLS * 28, sy = 151 + i / COLS * 30;
            char symbol[2] = {symbols[i], 0};
            if (i == s->symbol) rect(sx, sy, 26, 28, GREEN);
            label(sx, sy + 6, 26, LV_TEXT_ALIGN_CENTER, i == s->symbol ? BLACK : INK, symbol);
        }
        actions("BACK", "INSERT", "");
        return;
    }
    line(155, s->error ? ALERT : DIM, s->error ? s->error :
         secret ? "8-63 characters" : "Up to 32 characters");
    rect(8, 191, 36, 22, GREEN);
    label(8, 194, 36, LV_TEXT_ALIGN_CENTER, BLACK, modes[s->mode]);
    label(53, 194, 178, LV_TEXT_ALIGN_LEFT, INK, "# Change case");
    line(225, INK, "* Symbols     0 Space");
    line(250, DIM, "Hold a key for a digit");
    actions("BACK", secret ? "JOIN" : "NEXT", "DELETE");
}

static bool draw(struct setup *s)
{
    lv_obj_t *root = lv_screen_active();
    lv_obj_clean(root);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root, lv_color_hex(BLACK), 0);
    drawing = s->page;
    if (s->page != WELCOME && s->page != READY) {
        line(8, GREEN, "Wi-Fi setup");
        label(105, 8, 127, LV_TEXT_ALIGN_RIGHT, DIM, s->page == QR_SCAN ? "Scan QR" : "WPA2");
        rect(8, 30, 224, 1, RULE);
    }
    if (s->page == WELCOME || s->page == READY) introduction(s);
    else if (s->page == UNAVAILABLE) {
        label(8, 107, 224, LV_TEXT_ALIGN_CENTER, INK, "Wi-Fi unavailable");
        label(8, 136, 224, LV_TEXT_ALIGN_CENTER, DIM, s->radio_error);
        choice(185, true, "Start offline");
        actions("BACK", "SELECT", "");
    }
    else if (s->page == NETWORKS) networks(s);
    else if (s->page == QR_SCAN) scan_content(&s->scanner, true);
    else if (s->page == SCANNING || s->page == JOINING) {
        label(8, 135, 224, LV_TEXT_ALIGN_CENTER, GREEN,
              s->page == SCANNING ? s->radio_ready ? "Scanning..." : "Starting Wi-Fi..." : "Connecting...");
        label(8, 164, 224, LV_TEXT_ALIGN_CENTER, DIM,
              s->page == SCANNING ? "Looking for Wi-Fi" : "Checking the connection");
    } else editor(s);
    draw_result = -1;
    viewfinder = s->page == QR_SCAN ? &s->scanner : NULL;
    lv_obj_invalidate(root);
    lv_refr_now(lv_display_get_default());
    viewfinder = NULL;
    return draw_result == 0;
}

#ifdef OPENFLIP_WEB_RAM
static const char *start_radio(void)
{
    char reply = 0;
    struct pollfd p = { .fd = STDIN_FILENO, .events = POLLIN };
    // Only the first-run worker inherits this endpoint, never the scanner,
    // DHCP client or join helper. Keep fd 0 reserved for subsequent pipes.
    if (fcntl(STDIN_FILENO, F_SETFD, FD_CLOEXEC) ||
        send(STDIN_FILENO, "W", 1, MSG_NOSIGNAL) != 1 || poll(&p, 1, 42000) <= 0 ||
        recv(STDIN_FILENO, &reply, 1, MSG_TRUNC) != 1) return "Radio did not respond";
    while (waitpid(-1, NULL, WNOHANG) > 0) {}
    switch (reply) {
    case 'Y': return NULL;
    case '1': return "Storage check failed";
    case '2': return "Firmware unavailable";
    case '3': return "Driver failed to load";
    case '4': return "Radio did not start";
    case '5': return "Interface failed to start";
    case '7': return "Clock not set";
    default: return "Radio did not respond";
    }
}
#endif

static int run(struct setup *s)
{
    for (;;) {
        if (s->page == QR_SCAN) scan_step(&s->scanner, true);
        if (!draw(s)) return 11;
        if (s->page == SCANNING) {
#ifdef OPENFLIP_WEB_RAM
            if (!s->radio_ready) {
                if (!s->radio_error) s->radio_error = start_radio();
                s->radio_ready = !s->radio_error;
                if (!s->radio_ready) change_page(s, UNAVAILABLE);
                continue;
            }
#endif
            int count = wifi_scan(s->names);
            if (count > 12) return 11;
            change_page(s, NETWORKS);
            s->count = count < 0 ? 0 : count;
            s->selected = -1;
            if (count < 0) s->error = "Scan unavailable";
            continue;
        }
        if (s->page == JOINING) {
            int status = wifi_join(s->name, s->password);
            if (!status) {
                erase(s->password, sizeof s->password);
                if (!s->first_run) return 0;
                change_page(s, READY);
                continue;
            }
            change_page(s, PASSWORD);
            s->error = status == 4 ? "Check password or signal" :
                       status == 5 || status == 6 ? "No network address. Retry." :
                       status == 7 ? "No DNS response. Retry." :
                       status == 8 ? "Timed out. Try again." : "Could not join. Try again.";
            continue;
        }
        int64_t now = now_ms();
        int wait = s->pending ? (s->due > now ? (int)(s->due - now) : 0) : -1;
        if ((s->page == WELCOME || s->page == READY) && offset) wait = 25;
        // The camera says when there's a new picture. Else look by the clock.
        int camera = qr_camera_fd(s->scanner.camera);
        if (s->scanner.camera) wait = camera < 0 ? 80 : 1000;
        handset_digit_holds((s->page == NAME || s->page == PASSWORD) &&
                            s->symbol < 0);
        enum handset_key key = handset_poll_with_fd(wait, camera);
        now = now_ms();
        if (s->pending && now >= s->due) commit(s);
        if (key == HS_CLOSED && s->first_run) {
            if (s->page == QR_SCAN) {
                scan_end(&s->scanner);
                change_page(s, NETWORKS);
            }
            commit(s);
            if (handset_draw(NULL)) return 11;
            do key = handset_poll(-1);
            while (key != HS_OPENED && key != HS_END && key != HS_POWER);
        }
        if (key == HS_END || key == HS_CLOSED || key == HS_POWER) return s->first_run ? 12 : 10;
        if (s->page == WELCOME) {
            if (key == HS_RIGHT_SOFT || (key == HS_OK && s->offline)) return 10;
            if (key == HS_UP || key == HS_DOWN) s->offline = !s->offline;
            if (key == HS_OK) change_page(s, SCANNING);
        } else if (s->page == READY) {
            if (key == HS_OK) return 0;
        } else if (s->page == UNAVAILABLE) {
            if (key == HS_OK) return 10;
            if (key == HS_LEFT_SOFT || key == HS_BACK) {
                s->offline = true;
                change_page(s, WELCOME);
            }
        } else if (s->page == QR_SCAN) {
            if (key == HS_LEFT_SOFT || key == HS_BACK ||
                (key == HS_OK && s->scanner.status == SCAN_UNAVAILABLE)) {
                scan_end(&s->scanner);
                s->selected = 0;
                change_page(s, NETWORKS);
            } else if (key == HS_OK && s->scanner.status == SCAN_NETWORK) {
                memcpy(s->name, s->scanner.name, sizeof s->name);
                memcpy(s->password, s->scanner.password, sizeof s->password);
                scan_end(&s->scanner);
                change_page(s, JOINING);
            } else if (key == HS_RIGHT_SOFT && !s->scanner.camera) scan_start(&s->scanner);
        } else if (s->page == NETWORKS) {
            if ((key == HS_BACK || key == HS_LEFT_SOFT) && s->first_run) {
                change_page(s, WELCOME);
                continue;
            }
            if (key == HS_LEFT_SOFT || key == HS_BACK) return 10;
            if (key == HS_RIGHT_SOFT) change_page(s, SCANNING);
            if (key == HS_UP) s->selected = s->selected < 0 ? s->count : s->selected - 1;
            if (key == HS_DOWN) s->selected = s->selected == s->count ? -1 : s->selected + 1;
            if (key == HS_OK) {
                if (s->selected < 0) {
                    change_page(s, QR_SCAN);
                    scan_start(&s->scanner);
                    continue;
                }
                bool manual = s->selected == s->count;
                if (manual) s->name[0] = 0;
                else memcpy(s->name, s->names[s->selected], sizeof s->name);
                change_page(s, manual ? NAME : PASSWORD);
            }
        } else if (key != HS_NONE && key != HS_OPENED) edit(s, key, now);
    }
}

static int show_setup(bool first_run, bool starts_radio)
{
    lv_display_t *display = lv_display_get_default();
    if (!display || handset_open()) return 11;
    lv_display_set_flush_cb(display, flush);
    struct setup s = { .page = first_run ? WELCOME : SCANNING, .symbol = -1,
                       .first_run = first_run, .radio_ready = !starts_radio,
                       .entered = now_ms() };
    int status = run(&s);
    handset_digit_holds(false);
    scan_end(&s.scanner);
    erase(&s, sizeof s);
    handset_draw(NULL);
    handset_close();
    return status;
}

int wifi_setup(void) { return show_setup(false, false); }

int wifi_first_run(void)
{
#ifdef OPENFLIP_WEB_RAM
    // Each boot is disposable. No installed state path is present in the binary.
    return show_setup(true, true);
#else
    // The installed launcher supplies a private directory on its writable
    // state partition. An empty file records completion, never the network.
    const char *path = getenv("STATE_DIRECTORY");
    if (!path || *path != '/' || strchr(path, ':')) return 11;
    int dir = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dir < 0) return 11;
    const char *marker = "setup-complete";
    struct stat st;
    int result = 11;
    if (fstat(dir, &st) || st.st_uid != geteuid() || (st.st_mode & 0077)) goto out;
    if (!fstatat(dir, marker, &st, AT_SYMLINK_NOFOLLOW)) {
        if (S_ISREG(st.st_mode) && !st.st_size && st.st_uid == geteuid() &&
            st.st_nlink == 1 && (st.st_mode & 0777) == 0600) result = 0;
        goto out;
    }
    if (errno != ENOENT) goto out;
    result = show_setup(true, false);
    if (!result || result == 10) {
        int fd = openat(dir, marker, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
        result = fd < 0 || close(fd) || fsync(dir) ? 11 : 0;
    }
out:
    close(dir);
    return result;
#endif
}
