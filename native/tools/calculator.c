// A calculator for the keypad. What is typed is large, with what it comes to so far
// below it. After = the answer is the large one. Earlier sums stand above, as on paper.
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

// Earlier sums, the newest last
static struct past { char line[LINE + 1], answer[20]; struct number last; int carried; } past[30];
static int pasts;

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
    bool other = sign(end()); // The last one counts
    if (other) drop();
    return ((*line || c == '-') && put(c)) || other;
}

static bool put_percent(void)
{
    if (done && !carry()) return false;
    if (end() == '.') drop();
    return isdigit((unsigned char)end()) && put('%');
}

// A sign or a % after the first number. Without one there is nothing to work out.
static const char *work(void) { return *line ? strpbrk(line + 1, "+-*/%") : NULL; }

static void remember(void)
{
    struct past now = { .last = last, .carried = carried };
    struct number v = answer();
    number_text(v, now.answer);
    if (wrong || !work()) return;
    strcpy(now.line, line);
    if (pasts && !strcmp(past[pasts - 1].line, line) && !strcmp(past[pasts - 1].answer, now.answer)) return;
    if (pasts == (int)(sizeof past / sizeof *past)) memmove(past, past + 1, sizeof *past * (size_t)--pasts);
    past[pasts++] = now;
}

static bool equals(void)
{
    if (!*line) return false;
    if (!done) {
        if (end() == '.' || sign(end())) drop();
        done = *line;
    } else {
        // Once more with the last sign and number.
        char again[LINE + 1] = "";
        for (const char *c = line + 1; *c; ++c) if (sign(*c)) strcpy(again, c);
        if (!*again || !carry()) return false;
        strcat(line, again);
        done = true;
    }
    remember();
    return true;
}

// --- the screen ---
static bool looking;        // At the earlier sums
static struct ui_list list; // Of them

static void open(int64_t now)
{
    (void)now;
    looking = false;
}

static bool look_back(void)
{
    list = (struct ui_list){ .count = pasts, .selected = pasts - 1 };
    return looking = pasts;
}

// Below the newest is the page with the new sum again.
static enum app_action look_key(enum handset_key k)
{
    const struct past *p = &past[list.selected];
    if (k == HS_OK || k == HS_RIGHT) { // As it was after its =
        strcpy(line, p->line);
        last = p->last;
        carried = p->carried;
        done = true;
    } else if (k != HS_BACK && k != HS_LEFT && k != HS_LEFT_SOFT && (k != HS_DOWN || list.selected < pasts - 1))
        return ui_list_key(&list, k) ? APP_DRAW : APP_IGNORED;
    looking = false;
    return APP_DRAW;
}

static enum app_action key(enum handset_key k, int64_t now)
{
    (void)now;
    bool changed = false, digit = k >= HS_DIGIT_0 && k <= HS_DIGIT_9;
    if (looking && !digit && k != HS_STAR) return look_key(k);
    looking = false; // Typing goes on with the new sum
    switch (k) {
    case HS_LEFT_SOFT: return APP_BACK;
    case HS_BACK:
        if (!*line) return APP_BACK;
        done = false;
        drop();
        changed = true;
        break;
    case HS_RIGHT_SOFT:
        changed = *line;
        if (done) clear();
        else if (*line) drop();
        break;
    case HS_UP: changed = *line ? put_sign('+') : look_back(); break; // Nothing to add to
    case HS_DOWN: changed = put_sign('-'); break;
    case HS_LEFT: changed = put_sign('/'); break;
    case HS_RIGHT: changed = put_sign('*'); break;
    case HS_STAR: changed = put_point(); break;
    case HS_HASH: changed = put_percent(); break;
    case HS_OK: changed = equals(); break;
    default: if (digit) changed = put_digit((char)('0' + k - HS_DIGIT_0));
    }
    return changed ? APP_DRAW : APP_IGNORED;
}

enum { PRINTED = 3*LINE + 32, ROWS = 8, GAP = 4 };
enum { LEFT = 4, WIDE = UI_W - LEFT - UI_PAD }; // All ends at the right, so a long one may begin nearer to the edge
enum { KEY_W = 32, KEY_H = 20, KEYS_Y = UI_BOTTOM - 3*KEY_H - 8, ANSWER_Y = KEYS_Y - 10 }; // The last is its foot

// A sum or an answer as people write it, with the long numbers in groups of three.
// A row may end at each \n, which is before a sign, if rows is true.
static void print(char out[PRINTED], const char *sum, bool rows)
{
    int n = 0, left = 0; // Digits that are left before the point
    for (const char *c = sum; *c; ++c) {
        if (isdigit((unsigned char)*c)) {
            bool first = c == sum || sign(c[-1]);
            if (first) left = (int)strspn(c, "0123456789");
            if (!first && left > 0 && left % 3 == 0) out[n++] = T("1,234|a long number")[1];
            --left;
            out[n++] = *c;
        } else if (*c == '.') {
            left = 0;
            out[n++] = *T(".|decimal point");
        } else {
            if (rows && c > sum && sign(*c)) out[n++] = '\n';
            n += sprintf(out + n, "%s", *c == '*' ? "\u00d7" : *c == '/' ? "\u00f7" : *c == '-' ? "\u2212" : *c == '+' ? "+" : "%");
        }
    }
    out[n] = 0;
}

// The number of rows, or more than there can be if a number is wider than one.
static int wrap(enum ui_font font, const char *text, char rows[ROWS][PRINTED])
{
    int n = 0;
    bool wide = false;
    **rows = 0;
    while (*text) {
        char longer[PRINTED];
        int part = (int)strcspn(text, "\n"), had = (int)strlen(rows[n]);
        snprintf(longer, sizeof longer, "%.*s%.*s", had, rows[n], part, text);
        bool next = had && ui_width(font, longer) > WIDE && n < ROWS - 1;
        strcpy(rows[next ? ++n : n], next ? longer + had : longer);
        wide |= ui_width(font, rows[n]) > WIDE;
        text += part + (text[part] == '\n');
    }
    return wide ? ROWS + 1 : n + 1;
}

// Ends at y. Returns where it begins.
static int draw_sum(int y)
{
    char text[PRINTED], rows[ROWS][PRINTED] = {0};
    print(text, *line ? line : "0", true);
    if (done) strcat(text, " =");
    // The largest that has room for it: two rows, and then as many as fit.
    enum ui_font font = done ? UI_BODY : UI_SUM;
    int n = wrap(font, text, rows), room = y - UI_TOP - GAP;
    if (font == UI_SUM && n > 2) n = wrap(font = UI_BOLD, text, rows);
    if (n * ui_height(font) > room) n = wrap(font = UI_SMALL, text, rows);
    if (n > ROWS) n = ROWS;
    int high = ui_height(font);
    int top = y - n*high;
    for (int i = 0; i < n; ++i) ui_text(LEFT, top + i*high, WIDE, UI_RIGHT, font, done || !*line ? UI_MUTED : UI_INK, rows[i]);
    return top;
}

// As many as there is room for, up to three. Too long a one loses its start.
static void draw_past(int y)
{
    int high = ui_height(UI_SMALL) + GAP, newest = pasts - 1;
    if (done && pasts && !strcmp(past[newest].line, line)) --newest; // That is the one below
    for (int i = newest; i >= 0 && i > newest - 3 && (y -= high) >= UI_TOP + GAP; --i) {
        char sum[PRINTED], result[PRINTED], text[2*PRINTED + 4], shown[sizeof text + 4];
        print(sum, past[i].line, false);
        print(result, past[i].answer, false);
        snprintf(text, sizeof text, "%s = %s", sum, result);
        strcpy(shown, text);
        for (const char *from = text; ui_width(UI_SMALL, shown) > UI_W - 2*UI_PAD;) {
            do ++from; while ((*from & 0xc0) == 0x80);
            snprintf(shown, sizeof shown, "...%s", from);
        }
        ui_text(UI_PAD, y, UI_W - 2*UI_PAD, UI_RIGHT, UI_SMALL, UI_MUTED, shown);
    }
}

// What the arrows type, where they are. The centre key has its = right below.
static void draw_arrows(void)
{
    static const struct { int x, y; const char *text; } arrows[] = { { 1, 0, "+" }, { 0, 1, "\u00f7" }, { 2, 1, "\u00d7" }, { 1, 2, "\u2212" } };
    int left = (UI_W - 3*KEY_W) / 2, down = (KEY_H - ui_height(UI_SUM)) / 2;
    for (int i = 0; i < 4; ++i) {
        int x = left + arrows[i].x * KEY_W, y = KEYS_Y + arrows[i].y * KEY_H;
        if (!i && !*line && pasts) ui_icon(x + (KEY_W - 16)/2, y + 2, UI_S, UI_ICON_RECENTS, UI_ACCENT);
        else ui_text(x, y + down, KEY_W, UI_CENTRE, UI_SUM, UI_ACCENT, arrows[i].text);
    }
    ui_box(left + KEY_W + 8, KEYS_Y + KEY_H + 2, KEY_W - 16, KEY_H - 4, UI_LINE);
    // Beside its lower arm, where the keypad has them too.
    int w = left + KEY_W/2, words = KEYS_Y + 3*KEY_H - ui_height(UI_SMALL), signs = words - ui_height(UI_BOLD);
    ui_text(0, signs, w, UI_CENTRE, UI_BOLD, UI_ACCENT, "*");
    ui_text(0, words, w, UI_CENTRE, UI_SMALL, UI_MUTED, T("point"));
    ui_text(UI_W - w, signs, w, UI_CENTRE, UI_BOLD, UI_ACCENT, "#");
    ui_text(UI_W - w, words, w, UI_CENTRE, UI_SMALL, UI_MUTED, T("percent"));
}

static void past_row(int i, struct ui_row *out, void *ctx)
{
    static char texts[2][PRINTED]; // The kit copies them
    (void)ctx;
    print(texts[0], past[i].answer, false);
    print(texts[1], past[i].line, false);
    out->text = texts[0];
    out->detail = texts[1];
}

static void draw(int64_t now)
{
    (void)now;
    if (looking) {
        ui_title(T("History"));
        ui_list_draw(&list, 2, past_row, NULL);
        ui_keys("Back", "Open", NULL);
        return;
    }
    char text[20], shown[PRINTED], equal[PRINTED + 2];
    number_text(answer(), text);
    print(shown, text, false);
    const char *sum = work();
    int y = ANSWER_Y;
    if (done) {
        enum ui_font font = wrong ? UI_BOLD : ui_width(UI_DIGITS, shown) <= WIDE ? UI_DIGITS : ui_width(UI_SUM, shown) <= WIDE ? UI_SUM : UI_BOLD;
        y -= ui_height(font);
        ui_text(LEFT, y, WIDE, UI_RIGHT, font, wrong ? UI_ALERT : UI_INK, wrong ? T(wrong) : shown);
    } else {
        y -= ui_height(UI_BOLD);
        snprintf(equal, sizeof equal, "= %s", shown);
        // Not before there are two numbers
        if (!wrong && sum && (sum[1] || *sum == '%')) ui_text(LEFT, y, WIDE, UI_RIGHT, UI_BOLD, UI_MUTED, equal);
    }
    draw_past(draw_sum(y - GAP) - 2*GAP);
    draw_arrows();
    ui_keys("Back", "=", !*line ? NULL : done ? "Clear" : "Delete");
}

// The sums stay for the next visit, until the phone is turned off.
const struct app calculator_app = { .name = N_("Calculator"), .open = open, .key = key, .draw = draw };
