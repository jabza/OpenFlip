// Tables: the cells of one, how they are drawn, and how a number is written. A table
// isn't squeezed into the screen. It's as wide as it is, and the screen moves over it.
#include "read.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// At zoom 1, in pixels
static const float HIGH = 20, LETTERS = 13, GAP = 5, NARROW = 24, WIDE = 200;

struct table *table_new(fz_context *ctx)
{
    struct table *t = fz_malloc_struct(ctx, struct table);
    fz_try(ctx) t->text = fz_new_buffer(ctx, 4096);
    fz_catch(ctx) {
        fz_free(ctx, t);
        fz_rethrow(ctx);
    }
    return t;
}

void table_drop(fz_context *ctx, struct table *t)
{
    if (!t) return;
    fz_drop_buffer(ctx, t->text);
    fz_free(ctx, t->cells);
    fz_free(ctx, t->first);
    fz_free(ctx, t->at);
    fz_free(ctx, t->left);
    fz_free(ctx, t);
}

bool table_cell(fz_context *ctx, struct table *t, int row, int column, const char *text, size_t size, int how)
{
    if (row < 0 || column < 0 || column >= TABLE_COLUMNS || t->count == TABLE_CELLS || t->text->len > PAGE_MOST) return !(t->cut = true);
    while (size && (unsigned char)text[size - 1] <= ' ') --size;
    if (!size) return true;
    if (size > 500) size = 500;           // No screen shows that much of one
    if (t->count == t->room) {
        int room = t->room ? t->room * 2 : 256;
        t->cells = fz_realloc_array(ctx, t->cells, (size_t)room, struct cell);
        t->room = room;
    }
    t->cells[t->count++] = (struct cell){ row, column, (uint32_t)t->text->len, (uint8_t)how };
    bool gap = false;
    for (const char *end = text + size; text < end;) {
        int rune, n = fz_chartorunen(&rune, text, (size_t)(end - text));
        text += n > 0 ? n : 1;
        if (rune <= ' ') gap = true;
        else {
            if (gap) fz_append_byte(ctx, t->text, ' ');
            gap = false;
            fz_append_rune(ctx, t->text, rune);
        }
    }
    fz_append_byte(ctx, t->text, 0);
    return true;
}

static const char *words(const struct table *t, int i) { return (const char *)t->text->data + t->cells[i].text; }

static int order(const void *a, const void *b)
{
    const struct cell *x = a, *y = b;
    return x->row != y->row ? (x->row < y->row ? -1 : 1) : x->column != y->column ? (x->column < y->column ? -1 : 1) : x->text < y->text ? -1 : x->text > y->text;
}

static fz_font *font_of(fz_context *ctx, bool bold) { return fz_new_base14_font(ctx, bold ? "Helvetica-Bold" : "Helvetica"); }

static float long_is(fz_context *ctx, fz_font *font, const char *text)
{
    fz_matrix end = fz_measure_string(ctx, font, fz_scale(LETTERS, -LETTERS), text, 0, 0, FZ_BIDI_LTR, FZ_LANG_UNSET);
    return end.e;
}

void table_done(fz_context *ctx, struct table *t)
{
    if (t->count) qsort(t->cells, (size_t)t->count, sizeof *t->cells, order);
    // Of two for one place the last counts, and of several empty rows one stays.
    int kept = 0, empty = 0, last = -1;
    for (int i = 0; i < t->count; ++i) {
        if (i + 1 < t->count && t->cells[i].row == t->cells[i + 1].row && t->cells[i].column == t->cells[i + 1].column) continue;
        struct cell c = t->cells[i];
        if (c.row != last) {
            if (last >= 0 && c.row > last + 1) ++empty;
            last = c.row;
            ++t->rows;
        }
        if (c.column >= t->columns) t->columns = c.column + 1;
        t->cells[kept++] = c;
    }
    t->count = kept;
    t->rows += empty;
    t->first = fz_malloc_array(ctx, (size_t)t->rows + 1, int);
    t->left = fz_malloc_array(ctx, (size_t)t->columns + 1, float);
    int row = -1;
    last = -1;
    for (int i = 0; i < t->count; ++i) {
        if (t->cells[i].row != last) {
            if (last >= 0 && t->cells[i].row > last + 1) t->first[++row] = i;
            last = t->cells[i].row;
            t->first[++row] = i;
        }
        t->cells[i].row = row;
    }
    t->first[t->rows] = t->count;
    // The longest text of a column makes it wide. Measuring all of them would take long.
    size_t *most = fz_malloc_array(ctx, (size_t)t->columns + 1, size_t);
    int *which = NULL;
    fz_font *font = NULL;
    fz_var(font);
    fz_var(which);
    fz_try(ctx) {
        which = fz_malloc_array(ctx, (size_t)t->columns + 1, int);
        memset(most, 0, ((size_t)t->columns + 1) * sizeof *most);
        for (int i = 0; i < t->count; ++i) {
            size_t n = (size_t)fz_utflen(words(t, i));
            if (n > most[t->cells[i].column]) most[t->cells[i].column] = n, which[t->cells[i].column] = i;
        }
        font = font_of(ctx, true);
        float x = 0;
        for (int i = 0; i < t->columns; ++i) {
            t->left[i] = x;
            x += fz_clamp((most[i] ? long_is(ctx, font, words(t, which[i])) : 0) + 2 * GAP, NARROW, WIDE);
        }
        t->left[t->columns] = x;
    }
    fz_always(ctx) {
        fz_drop_font(ctx, font);
        fz_free(ctx, most);
        fz_free(ctx, which);
    }
    fz_catch(ctx) fz_rethrow(ctx);
    // A first row of names stays in view.
    int names = t->rows > 1 ? t->first[1] : 0;
    bool numbers = false;
    for (int i = 0; i < names; ++i) numbers |= t->cells[i].how & CELL_RIGHT;
    if (names > 1 && !numbers) t->head = true;
}

fz_rect table_size(const struct table *t)
{
    return fz_make_rect(0, 0, t->columns ? t->left[t->columns] : 1, t->rows ? (float)t->rows * HIGH : 1);
}

static void line(fz_context *ctx, fz_device *device, fz_matrix to, fz_rect r, float grey)
{
    fz_path *path = fz_new_path(ctx);
    fz_try(ctx) {
        fz_rectto(ctx, path, r.x0, r.y0, r.x1, r.y1);
        fz_fill_path(ctx, device, path, 0, to, fz_device_gray(ctx), &grey, 1, fz_default_color_params);
    }
    fz_always(ctx) fz_drop_path(ctx, path);
    fz_catch(ctx) fz_rethrow(ctx);
}

static void cell_draw(fz_context *ctx, fz_device *device, fz_matrix to, fz_rect r, fz_font *font, const char *words, bool right)
{
    const float black = 0;
    float length = long_is(ctx, font, words), x = right ? fz_max(r.x1 - GAP - length, r.x0 + GAP) : r.x0 + GAP;
    bool clipped = length > r.x1 - r.x0 - 2 * GAP;
    fz_text *text = fz_new_text(ctx);
    fz_path *edge = NULL;
    fz_var(edge);
    fz_try(ctx) {
        fz_show_string(ctx, text, font, fz_make_matrix(LETTERS, 0, 0, -LETTERS, x, r.y0 + HIGH * 0.7f), words, 0, 0, FZ_BIDI_LTR, FZ_LANG_UNSET);
        if (clipped) {
            edge = fz_new_path(ctx);
            fz_rectto(ctx, edge, r.x0, r.y0, r.x1 - 1, r.y1);
            fz_clip_path(ctx, device, edge, 0, to, fz_infinite_rect);
        }
        fz_fill_text(ctx, device, text, to, fz_device_gray(ctx), &black, 1, fz_default_color_params);
        if (clipped) fz_pop_clip(ctx, device);
    }
    fz_always(ctx) {
        fz_drop_path(ctx, edge);
        fz_drop_text(ctx, text);
    }
    fz_catch(ctx) fz_rethrow(ctx);
}

static void row_draw(fz_context *ctx, const struct table *t, fz_device *device, fz_matrix to, int row, float y, fz_rect part, fz_font *const fonts[2])
{
    for (int i = t->first[row]; i < t->first[row + 1]; ++i) {
        const struct cell *c = &t->cells[i];
        bool right = c->how & CELL_RIGHT;
        // A long text goes on over the empty cells beside it.
        int next = right ? c->column + 1 : i + 1 < t->first[row + 1] ? t->cells[i + 1].column : t->columns;
        fz_rect r = fz_make_rect(t->left[c->column], y, t->left[next], y + HIGH);
        if (r.x0 < part.x1 && r.x1 > part.x0) cell_draw(ctx, device, to, r, fonts[(c->how & CELL_BOLD) || (t->head && !row)], words(t, i), right);
    }
}

void table_draw(fz_context *ctx, const struct table *t, fz_device *device, fz_matrix to, fz_rect part)
{
    fz_font *fonts[2] = { NULL, NULL };
    fz_var(fonts[0]);
    fz_var(fonts[1]);
    fz_rect all = table_size(t);
    part = fz_intersect_rect(part, all);
    if (fz_is_empty_rect(part) || !t->count) return;
    float head = t->head && part.y0 > 0 ? HIGH : 0, top = part.y0 + head;
    fz_try(ctx) {
        fonts[0] = font_of(ctx, false);
        fonts[1] = font_of(ctx, true);
        int from = (int)(top / HIGH), until = (int)ceilf(part.y1 / HIGH);
        for (int row = from; row < until && row < t->rows; ++row) {
            line(ctx, device, to, fz_make_rect(part.x0, (float)(row + 1) * HIGH - 1, part.x1, (float)(row + 1) * HIGH), 0.87f);
            row_draw(ctx, t, device, to, row, (float)row * HIGH, part, fonts);
        }
        if (t->head && (head || part.y0 < HIGH)) {
            float y = head ? part.y0 : 0;
            line(ctx, device, to, fz_make_rect(part.x0, y, part.x1, y + HIGH), 0.9f);
            line(ctx, device, to, fz_make_rect(part.x0, y + HIGH - 1, part.x1, y + HIGH), 0.6f);
            row_draw(ctx, t, device, to, 0, y, part, fonts);
        }
    }
    fz_always(ctx) {
        fz_drop_font(ctx, fonts[0]);
        fz_drop_font(ctx, fonts[1]);
    }
    fz_catch(ctx) fz_rethrow(ctx);
}

// --- numbers ---

const char *number_format(int id)
{
    switch (id) {
    case 1: return "0";
    case 2: return "0.00";
    case 3: case 37: case 38: return "#,##0";
    case 4: case 39: case 40: return "#,##0.00";
    case 9: return "0%";
    case 10: return "0.00%";
    case 11: case 48: return "0.00E+00";
    case 14: return "yyyy-mm-dd";         // How the PC writes dates isn't in the file
    case 15: return "d-mmm-yy";
    case 16: return "d-mmm";
    case 17: return "mmm-yy";
    case 18: return "h:mm AM/PM";
    case 19: return "h:mm:ss AM/PM";
    case 20: return "h:mm";
    case 21: return "h:mm:ss";
    case 22: return "yyyy-mm-dd h:mm";
    case 45: return "mm:ss";
    case 46: return "[h]:mm:ss";
    case 47: return "mm:ss.0";
    default: return NULL;
    }
}

struct line { char *out; size_t size, used; };
static void add(struct line *l, const char *text, size_t n)
{
    if (l->used + n >= l->size) n = l->size - 1 - l->used;
    memcpy(l->out + l->used, text, n);
    l->used += n;
    l->out[l->used] = 0;
}
static void add_text(struct line *l, const char *text) { add(l, text, strlen(text)); }

static void plain(struct line *l, double value, bool comma)
{
    char text[40];
    snprintf(text, sizeof text, fabs(value) >= 1e15 || (value && fabs(value) < 1e-6) ? "%.6g" : "%.11g", value);
    char *dot = strchr(text, '.');
    if (dot && comma) *dot = ',';
    add_text(l, text);
}

// What a date begins with in a format. Letters in quotes don't count.
static bool is_date(const char *f, const char *end)
{
    for (; f < end; ++f) {
        if (*f == '"') { for (++f; f < end && *f != '"'; ++f) {} continue; }
        if (*f == '\\' || *f == '_' || *f == '*') { ++f; continue; }
        if (*f == '[') {
            if (f + 2 < end && strchr("hmsHMS", f[1]) && (f[2] == ']' || f[2] == f[1])) return true;
            while (f < end && *f != ']') ++f;
            continue;
        }
        if (strchr("ymdhsYMDHS", *f)) return true;
    }
    return false;
}

static void date_of(long day, int *y, int *m, int *d)
{
    // From days since 1970, after Howard Hinnant's days_from_civil
    long z = day + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)((long)yoe + era * 400) + (*m <= 2);
}

static void date_text(struct line *l, double value, const char *f, const char *end, bool from_1904)
{
    static const char *const months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    static const char *const days[] = { "Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed" };
    if (!(value >= 0 && value < 3000000)) {
        plain(l, value, false);
        return;
    }
    double whole = floor(value);
    long seconds = lround((value - whole) * 86400), day = (long)whole;
    if (seconds >= 86400) seconds -= 86400, ++day;
    long hours = day * 24 + seconds / 3600, since = day - (from_1904 ? 24107 : day < 60 ? 25568 : 25569);
    int y, m, d;
    date_of(since, &y, &m, &d);
    bool half = false, hour = false;
    for (const char *c = f; c < end; ++c) half |= (*c == 'A' || *c == 'a') && c + 4 < end && (c[1] == 'M' || c[1] == 'm' || c[1] == '/');
    int h = (int)(seconds / 3600);
    while (f < end) {
        char text[24] = "", c = *f | 0x20;
        int n = 1;
        if (*f == '"') {
            for (++f; f < end && *f != '"'; ++f) add(l, f, 1);
            ++f;
            continue;
        }
        if (*f == '\\') { if (f + 1 < end) add(l, f + 1, 1); f += 2; continue; }
        if (*f == '_') { add(l, " ", 1); f += 2; continue; }
        if (*f == '*') { f += 2; continue; }
        if (*f == '[') {
            if (f + 1 < end && (f[1] | 0x20) == 'h') snprintf(text, sizeof text, "%ld", hours), hour = true;
            else if (f + 1 < end && (f[1] | 0x20) == 'm') snprintf(text, sizeof text, "%ld", day * 1440 + seconds / 60);
            else if (f + 1 < end && (f[1] | 0x20) == 's') snprintf(text, sizeof text, "%ld", day * 86400 + seconds);
            add_text(l, text);
            while (f < end && *f != ']') ++f;
            ++f;
            continue;
        }
        while (f + n < end && (f[n] | 0x20) == c && c >= 'a') ++n;
        const char *more = f + n;
        while (more < end && (*more == ':' || *more == '.' || *more == ' ')) ++more;
        if (c == 'y') snprintf(text, sizeof text, n > 2 ? "%04d" : "%02d", n > 2 ? y : y % 100);
        else if (c == 'm' && (hour || (more < end && (*more | 0x20) == 's' && more > f + n))) snprintf(text, sizeof text, "%02ld", seconds / 60 % 60), hour = false;
        else if (c == 'm') {
            if (n > 2) snprintf(text, sizeof text, "%s", months[(m - 1) % 12]);
            else snprintf(text, sizeof text, n > 1 ? "%02d" : "%d", m);
        } else if (c == 'd') {
            if (n > 2) snprintf(text, sizeof text, "%s", days[((since % 7) + 7) % 7]);
            else snprintf(text, sizeof text, n > 1 ? "%02d" : "%d", d);
        } else if (c == 'h') {
            int shown = half ? (h + 11) % 12 + 1 : h;
            snprintf(text, sizeof text, n > 1 ? "%02d" : "%d", shown);
            hour = true;
        } else if (c == 's') {
            snprintf(text, sizeof text, "%02ld", seconds % 60);
            if (f + n < end && f[n] == '.') for (++n; f + n < end && f[n] == '0'; ++n) {}
        } else if (c == 'a' && half) {
            snprintf(text, sizeof text, "%s", h < 12 ? "AM" : "PM");
            n = f + 1 < end && f[1] == '/' ? 3 : 5;
        } else {
            n = 1;
            if (*f != '@' && *f != ';') add(l, f, 1);
            f += n;
            continue;
        }
        add_text(l, text);
        f += n;
    }
}

void number_text(char *out, size_t size, double value, const char *format, bool from_1904, bool comma)
{
    struct line l = { .out = out, .size = size };
    *out = 0;
    if (!format || !*format || !strcasecmp(format, "general") || !strcmp(format, "@") || !isfinite(value)) {
        plain(&l, value, comma);
        return;
    }
    // Up to three parts: above zero, below, and zero itself
    const char *parts[4] = { format }, *ends[4] = {0};
    int count = 1;
    bool quoted = false;
    const char *f = format;
    for (; *f; ++f) {
        if (*f == '"') quoted = !quoted;
        else if (*f == '\\' && f[1]) ++f;
        else if (*f == ';' && !quoted && count < 4) ends[count - 1] = f, parts[count++] = f + 1;
    }
    ends[count - 1] = f;
    int which = value < 0 && count > 1 ? 1 : value == 0 && count > 2 ? 2 : 0;
    const char *from = parts[which], *end = ends[which];
    if (is_date(from, end)) {
        date_text(&l, value, from, end, from_1904);
        return;
    }
    if (which == 1) value = -value;
    int whole = 0, decimals = 0, fixed = 0, scale = 0;
    bool dot = false, grouped = false, science = false, found = false, percent = false, fraction = false;
    for (f = from; f < end; ++f) {
        if (*f == '"') { for (++f; f < end && *f != '"'; ++f) {} continue; }
        if (*f == '\\' || *f == '_' || *f == '*') { ++f; continue; }
        if (*f == '[') { while (f < end && *f != ']') ++f; continue; }
        if (*f == '0' || *f == '#' || *f == '?') {
            grouped |= scale && !dot;
            found = true;
            scale = 0;
            if (dot) ++decimals;
            else if (*f == '0') ++whole;
            if (dot && *f == '0') fixed = decimals;
        } else if (*f == '.') dot = true;
        else if (*f == ',' && found) ++scale;
        else if (*f == '%') percent = true;
        else if (*f == '/' && found) fraction = true;
        else if ((*f == 'E' || *f == 'e') && found) { science = true; break; }
    }
    // Commas at the end divide by a thousand each.
    for (int i = 0; i < scale; ++i) value /= 1000;
    if (percent) value *= 100;
    if (decimals > 10) decimals = 10;
    char digits[420];
    if (fraction) snprintf(digits, sizeof digits, "%.5g", value);
    else if (science) snprintf(digits, sizeof digits, "%.*E", decimals, value);
    else {
        char raw[400];
        snprintf(raw, sizeof raw, "%.*f", decimals, fabs(value));
        char *point = strchr(raw, '.');
        // Digits marked with # are only there if they aren't zero.
        for (char *last = raw + strlen(raw); point && decimals > fixed && last[-1] == '0'; --decimals) *--last = 0;
        if (point && !point[1]) *point = 0;
        point = strchr(raw, '.');
        int before = point ? (int)(point - raw) : (int)strlen(raw), at = 0;
        if (value < 0 && strpbrk(raw, "123456789")) digits[at++] = '-';
        for (int i = before; i < whole && at < 20; ++i) digits[at++] = '0';
        for (int i = 0; raw[i] && at < (int)sizeof digits - 3; ++i) {
            if (!whole && before == 1 && !i && *raw == '0' && point) continue; // .5 with a format of #.0
            digits[at++] = i == before ? (comma ? ',' : '.') : raw[i];
            if (grouped && i < before - 1 && (before - 1 - i) % 3 == 0) digits[at++] = comma ? '.' : ',';
        }
        digits[at] = 0;
    }
    bool put = false;
    for (f = from; f < end; ++f) {
        if (*f == '"') {
            for (++f; f < end && *f != '"'; ++f) add(&l, f, 1);
        } else if (*f == '\\') {
            if (++f < end) add(&l, f, 1);
        } else if (*f == '_') add(&l, " ", 1), ++f;
        else if (*f == '*') ++f;
        else if (*f == '[') {
            // [$€-407] is a currency
            if (f + 1 < end && f[1] == '$') for (f += 2; f < end && *f != '-' && *f != ']'; ++f) add(&l, f, 1);
            while (f < end && *f != ']') ++f;
        } else if (strchr("0#?.,", *f)) {
            if (put || (*f == ',' && !found)) continue;
            add_text(&l, digits);
            put = true;
        } else if ((*f == 'E' || *f == 'e' || *f == '/') && put) {
            while (f + 1 < end && strchr("+-0123456789#?", f[1])) ++f;
        } else if (*f != '@') add(&l, f, 1);
    }
    if (found && !put) add_text(&l, digits);
}
