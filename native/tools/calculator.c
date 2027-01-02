// A calculator for the keypad. What was typed stays on one line, and the large
// number below is what it comes to so far.
#include "app.h"
#include "lang.h"
#include "ui.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- numbers ---
// Decimal, so that 0.1 + 0.2 is 0.3. Two more digits are kept than are shown,
// so that 1 / 3 * 3 is 1.
struct number { int64_t digits; int places; }; // digits / 10^places
enum { KEPT = 14, SHOWN = 12, FINEST = 18, LINE = 40 };
static const char *wrong; // Why there is no answer

static int64_t ten(int n) { int64_t v = 1; while (n-- > 0) v *= 10; return v; }
static int length(int64_t v) { int n = 0; for (; v; v /= 10) ++n; return n; }

// Without its last n digits, rounded.
static struct number shorter(struct number v, int n)
{
    if (n <= 0) return v;
    if (n > 18) return (struct number){0};
    int64_t unit = ten(n), half = v.digits < 0 ? -unit/2 : unit/2;
    return (struct number){ (v.digits + half) / unit, v.places - n };
}

static struct number fit(struct number v, int digits, int places)
{
    int long_by = length(v.digits) - digits, fine_by = v.places - places;
    v = shorter(v, long_by > fine_by ? long_by : fine_by);
    for (; v.places > 0 && v.digits % 10 == 0; --v.places) v.digits /= 10;
    if (v.digits && (v.places < 0 || length(v.digits) - v.places > SHOWN)) wrong = N_("Too large");
    return v;
}

static struct number add(struct number a, struct number b)
{
    if (a.places > b.places) { struct number swap = a; a = b; b = swap; }
    // 18 digits always fit. What is finer doesn't change the sum.
    int step = b.places - a.places, room = 18 - length(a.digits);
    if (step > room) {
        b = shorter(b, step - room);
        step = room;
    }
    return fit((struct number){ a.digits * ten(step) + b.digits, b.places }, KEPT, FINEST);
}

static struct number multiply(struct number a, struct number b)
{
    // As on paper, with seven digits at a time: high * 10^14 + low.
    const int64_t part = ten(7), whole = ten(14);
    int64_t x = llabs(a.digits), y = llabs(b.digits);
    int64_t middle = x / part * (y % part) + x % part * (y / part);
    int64_t low = middle % part * part + x % part * (y % part);
    int64_t high = x / part * (y / part) + middle / part + low / whole;
    low %= whole;
    int cut = length(high) > 3 ? length(high) - 3 : 0; // Leaves 17 digits
    int64_t digits = high * ten(14 - cut) + low / ten(cut);
    if ((a.digits < 0) != (b.digits < 0)) digits = -digits;
    return fit((struct number){ digits, a.places + b.places - cut }, KEPT, FINEST);
}

static struct number divide(struct number a, struct number b)
{
    if (!b.digits) {
        wrong = N_("Can't divide by 0");
        return a;
    }
    int64_t x = llabs(a.digits), y = llabs(b.digits), digits = x / y, rest = x % y;
    int places = a.places - b.places;
    // One digit more than is kept, for rounding.
    for (; (rest || places < 0) && length(digits) <= KEPT; ++places) {
        digits = digits*10 + rest*10 / y;
        rest = rest*10 % y;
    }
    if ((a.digits < 0) != (b.digits < 0)) digits = -digits;
    return fit((struct number){ digits, places }, KEPT, FINEST);
}

static void number_text(struct number v, char out[20])
{
    v = fit(v, SHOWN, SHOWN);
    int64_t digits = llabs(v.digits), unit = ten(v.places);
    int n = snprintf(out, 20, "%s%lld", v.digits < 0 ? "-" : "", (long long)(digits / unit));
    if (unit > 1) out[n++] = '.';
    while (unit /= 10) out[n++] = (char)('0' + digits / unit % 10);
    out[n] = 0;
}

// --- the line ---
static char line[LINE + 1];  // With + - * / and a % after a number
static struct number last;   // The answer that the line starts with, in full
static int carried;          // How many characters stand for it, or 0
static bool done;            // = was pressed

static bool sign(char c) { return c && strchr("+-*/", c); }

static struct number factor(const char **at)
{
    struct number v = {0};
    if (*at == line && carried) {
        v = last;
        *at += carried;
    } else {
        bool minus = **at == '-', point = false;
        if (minus) ++*at;
        for (; isdigit((unsigned char)**at) || **at == '.'; ++*at) {
            if (**at == '.') { point = true; continue; }
            v.digits = v.digits*10 + **at - '0';
            v.places += point;
        }
        if (minus) v.digits = -v.digits;
    }
    if (**at != '%') return v;
    ++*at;
    v.places += 2;
    return fit(v, KEPT, FINEST);
}

static struct number answer(void)
{
    const char *at = line;
    wrong = NULL;
    struct number sum = {0}, term = factor(&at);
    while (*at && at[1]) { // A sign at the end waits for its number
        char c = *at++;
        struct number v = factor(&at);
        if (c == '*') term = multiply(term, v);
        else if (c == '/') term = divide(term, v);
        else {
            sum = add(sum, term);
            // 80 + 15% adds 15% of the 80.
            if (at[-1] == '%' && *at != '*' && *at != '/') v = multiply(sum, v);
            if (c == '-') v.digits = -v.digits;
            term = v;
        }
    }
    return add(sum, term);
}

static void clear(void)
{
    *line = 0;
    carried = 0;
    done = false;
}

// Goes on with the answer. False if there is none.
static bool carry(void)
{
    char text[20];
    struct number v = answer();
    number_text(v, text);
    if (wrong) return false;
    clear();
    last = v;
    strcpy(line, text);
    carried = (int)strlen(line);
    return true;
}

static bool put(char c)
{
    size_t n = strlen(line);
    if (n == LINE) return false;
    line[n] = c;
    line[n + 1] = 0;
    return true;
}

static void drop(void)
{
    size_t n = strlen(line);
    line[n - 1] = 0;
    if ((int)n <= carried) carried = 0; // What is left of it is a plain number
}

static char end(void) { return *line ? line[strlen(line) - 1] : 0; }

// The number being typed, and how many digits it has.
static const char *number(int *digits)
{
    const char *from = line + strlen(line);
    if (from == line + carried) carried = 0; // Typing on makes it a plain number
    for (*digits = 0; from > line && (isdigit((unsigned char)from[-1]) || from[-1] == '.'); --from) *digits += from[-1] != '.';
    return from;
}

static bool put_digit(char c)
{
    int digits;
    if (done) clear();
    const char *from = number(&digits);
    if (end() == '%' || digits >= SHOWN) return false;
    if (!strcmp(from, "0")) drop();
    return put(c);
}

static bool put_point(void)
{
    int digits;
    if (done) clear();
    const char *from = number(&digits);
    if (end() == '%' || strchr(from, '.') || digits >= SHOWN) return false;
    return (digits || put('0')) && put('.');
}

static bool put_sign(char c)
{
    if (done && !carry()) return false;
    if (end() == '.') drop();
    if (sign(end())) drop(); // The last one counts
    return (*line || c == '-') && put(c);
}

static bool put_percent(void)
{
    if (done && !carry()) return false;
    if (end() == '.') drop();
    return isdigit((unsigned char)end()) && put('%');
}

static bool equals(void)
{
    if (!*line) return false;
    if (!done) {
        if (end() == '.' || sign(end())) drop();
        done = *line;
        return true;
    }
    // Once more with the last sign and number.
    char again[LINE + 1] = "";
    for (const char *c = line + 1; *c; ++c) if (sign(*c)) strcpy(again, c);
    if (!*again || !carry()) return false;
    strcat(line, again);
    return done = true;
}

// --- the screen ---
static enum app_action key(enum handset_key k, int64_t now)
{
    (void)now;
    bool changed = false;
    switch (k) {
    case HS_LEFT_SOFT: return APP_BACK;
    case HS_BACK:
        if (!*line) return APP_BACK;
        done = false;
        drop();
        changed = true;
        break;
    case HS_RIGHT_SOFT: changed = *line; clear(); break;
    case HS_UP: changed = put_sign('+'); break;
    case HS_DOWN: changed = put_sign('-'); break;
    case HS_LEFT: changed = put_sign('/'); break;
    case HS_RIGHT: changed = put_sign('*'); break;
    case HS_STAR: changed = put_point(); break;
    case HS_HASH: changed = put_percent(); break;
    case HS_OK: changed = equals(); break;
    default: if (k >= HS_DIGIT_0 && k <= HS_DIGIT_9) changed = put_digit((char)('0' + k - HS_DIGIT_0));
    }
    return changed ? APP_DRAW : APP_IGNORED;
}

static const char *printed(char c)
{
    return c == '*' ? "\u00d7" : c == '/' ? "\u00f7" : c == '-' ? "\u2013" : c == '+' ? "+" : c == '.' ? T(".|decimal point") : NULL;
}

// Too long a line loses its start, since the typing goes on at the end.
static void draw_line(int y)
{
    char all[3*LINE + 4] = "", shown[sizeof all + 3];
    int n = 0, w = UI_W - 2*UI_PAD;
    for (const char *c = line; *c; ++c) n += snprintf(all + n, sizeof all - n, printed(*c) ? "%s" : "%.1s", printed(*c) ? printed(*c) : c);
    if (done) snprintf(all + n, sizeof all - n, " =");
    strcpy(shown, all);
    for (const char *from = all; ui_width(UI_BOLD, shown) > w;) {
        do ++from; while ((*from & 0xc0) == 0x80);
        snprintf(shown, sizeof shown, "...%s", from);
    }
    ui_text(UI_PAD, y, w, UI_RIGHT, UI_BOLD, UI_MUTED, shown);
}

// The cross of keys, with what each one types.
static void draw_cross(int y)
{
    enum { CELL = 32 };
    static const struct { int x, y; const char *text; } cells[] = {
        { 1, 0, "+" }, { 0, 1, "\u00f7" }, { 2, 1, "\u00d7" }, { 1, 2, "\u2013" }, { 1, 1, "=" }
    };
    int left = (UI_W - 3*CELL) / 2, down = (CELL - ui_height(UI_BOLD)) / 2;
    for (int i = 0; i < 5; ++i) {
        int cx = left + cells[i].x * CELL, cy = y + cells[i].y * CELL;
        ui_box(cx, cy, CELL, CELL, UI_LINE);
        ui_text(cx, cy + down, CELL, UI_CENTRE, UI_BOLD, UI_ACCENT, cells[i].text);
    }
    // Beside its lower arm, where the keypad has them too.
    int w = left + CELL/2, words = y + 3*CELL - ui_height(UI_SMALL), signs = words - ui_height(UI_BOLD);
    ui_text(0, signs, w, UI_CENTRE, UI_BOLD, UI_ACCENT, "*");
    ui_text(0, words, w, UI_CENTRE, UI_SMALL, UI_MUTED, T("point"));
    ui_text(UI_W - w, signs, w, UI_CENTRE, UI_BOLD, UI_ACCENT, "#");
    ui_text(UI_W - w, words, w, UI_CENTRE, UI_SMALL, UI_MUTED, T("percent"));
}

static void draw(int64_t now)
{
    (void)now;
    char text[20];
    number_text(answer(), text);
    for (char *c = text; *c; ++c) if (*c == '.') *c = *T(".|decimal point");
    draw_line(UI_TOP + 12);
    int y = UI_TOP + 50, h = ui_height(UI_DIGITS), w = UI_W - 2*UI_PAD;
    enum ui_font font = ui_width(UI_DIGITS, text) <= w ? UI_DIGITS : UI_BOLD;
    if (!wrong) ui_text(UI_PAD, y + h - ui_height(font), w, UI_RIGHT, font, UI_INK, text);
    else if (done) ui_text(UI_PAD, y + h - ui_height(UI_BOLD), w, UI_RIGHT, UI_BOLD, UI_ALERT, T(wrong));
    draw_cross(UI_BOTTOM - 104);
    ui_keys("Back", "=", *line ? "Clear" : NULL);
}

// The line and its answer stay for the next visit.
const struct app calculator_app = { .name = N_("Calculator"), .key = key, .draw = draw };
