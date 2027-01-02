// Excel files from before 2007: one stream of records, first those for the whole file,
// and then each table's.
#include "book.h"
#include "bytes.h"
#include <string.h>

struct record { uint32_t type; struct bytes data; size_t next; };
static struct record record_at(struct bytes all, size_t at)
{
    struct record r = { .type = at + 4 <= all.size ? get(all, at, 2) : 0x0A, .data = part(all, at + 4, get(all, at + 2, 2)) };
    r.next = at + 4 + r.data.size;
    return r;
}

static struct bytes stream(const struct book *b) { return (struct bytes){ b->data->data, b->data->len }; }

// Since Excel 97 a text says itself if its letters take one byte or two.
static size_t text_at(struct bytes b, size_t at, int count, bool flagged, const unsigned short *old, char *out, size_t size)
{
    size_t length = get(b, at, count), n = 0;
    bool wide = flagged && get(b, at + (size_t)count, 1) & 1;
    at += (size_t)count + flagged;
    for (size_t i = 0; i < length && n + 5 < size; ++i) {
        uint32_t c = get(b, at + i * (wide ? 2 : 1), wide ? 2 : 1);
        if (!c) break;
        if (!wide && !flagged && c >= 0x80) c = old[c];
        if (c < 0xD800 || c >= 0xE000) n += (size_t)fz_runetochar(out + n, (int)c);
    }
    out[n] = 0;
    return n;
}

// The texts of all cells go on over several records, and each of those begins with
// how wide the rest of its first text is.
struct reader { struct bytes all; struct record now; size_t at; bool done; };
static uint32_t next(struct reader *r, int count)
{
    uint32_t value = 0;
    for (int i = 0; i < count; ++i) {
        while (!r->done && r->at >= r->now.data.size) {
            r->now = record_at(r->all, r->now.next);
            r->at = 0;
            r->done = r->now.type != 0x3C;
        }
        if (r->done) return 0;
        value |= (uint32_t)r->now.data.at[r->at++] << (8 * i);
    }
    return value;
}

static void read_words(fz_context *ctx, struct book *b, struct reader r)
{
    char some[512];
    next(&r, 4);
    for (uint32_t left = next(&r, 4); left && !r.done; --left) {
        uint32_t length = next(&r, 2), how = next(&r, 1), runs = how & 8 ? next(&r, 2) : 0, more = how & 4 ? next(&r, 4) : 0;
        size_t used = 0;
        for (uint32_t i = 0; i < length && !r.done; ++i) {
            if (r.at >= r.now.data.size) how = next(&r, 1);
            uint32_t c = next(&r, how & 1 ? 2 : 1);
            if (c < 0xD800 || c >= 0xE000) used += (size_t)fz_runetochar(some + used, (int)c);
            if (used > sizeof some - 8) book_word(ctx, b, some, used, false), used = 0;
        }
        book_word(ctx, b, some, used, true);
        for (size_t skip = (size_t)runs * 4 + more; skip && !r.done;) {
            if (r.at >= r.now.data.size) next(&r, 1), --skip;
            else {
                size_t here = r.now.data.size - r.at;
                if (here > skip) here = skip;
                r.at += here;
                skip -= here;
            }
        }
    }
}

static double small_number(uint32_t rk)
{
    double value;
    if (rk & 2) value = (double)((int32_t)rk >> 2);
    else {
        uint64_t bits = (uint64_t)(rk & 0xFFFFFFFC) << 32;
        memcpy(&value, &bits, sizeof value);
    }
    return rk & 1 ? value / 100 : value;
}

static double number_at(struct bytes b, size_t at)
{
    uint64_t bits = (uint64_t)get(b, at + 4, 4) << 32 | get(b, at, 4);
    double value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

static void old_table(fz_context *ctx, struct book *b, int number, struct table *t)
{
    struct bytes all = stream(b);
    char text[2048];
    int row = 0, column = 0, style = 0, deep = 0;
    bool waits = false, flagged = true;
    for (size_t at = (size_t)book_sheet(b, number)->at; !t->cut;) {
        struct record r = record_at(all, at);
        struct bytes d = r.data;
        if (r.type == 0x0809) flagged = get(d, 0, 2) >= 0x0600, ++deep;
        if (r.type == 0x0A && --deep <= 0) return;
        if (r.type == 0x0207) {           // What the formula before came to
            if (waits) table_cell(ctx, t, row, column, text, text_at(d, 0, 2, flagged, b->old, text, sizeof text), 0);
            waits = false;
        }
        if (r.type == 0xFD || r.type == 0x0204 || r.type == 0xD6 || r.type == 0x0203 || r.type == 0x027E || r.type == 0xBD || r.type == 0x06 || r.type == 0x0205) {
            row = (int)get(d, 0, 2);
            column = (int)get(d, 2, 2);
            style = (int)get(d, 4, 2);
        }
        int bold = style < b->style_count && b->styles[style].bold ? CELL_BOLD : 0;
        switch (deep == 1 ? r.type : 0) {
        case 0xFD: {
            const char *words = book_say(b, (long)get(d, 6, 4));
            table_cell(ctx, t, row, column, words, strlen(words), bold);
            break;
        }
        case 0x0204: case 0xD6: table_cell(ctx, t, row, column, text, text_at(d, 6, 2, flagged, b->old, text, sizeof text), bold); break;
        case 0x0203: book_number(ctx, b, t, row, column, number_at(d, 6), style); break;
        case 0x027E: book_number(ctx, b, t, row, column, small_number(get(d, 6, 4)), style); break;
        case 0xBD:
            for (size_t i = 4; i + 8 <= d.size; i += 6, ++column) book_number(ctx, b, t, row, column, small_number(get(d, i + 2, 4)), (int)get(d, i, 2));
            break;
        case 0x0205: table_cell(ctx, t, row, column, get(d, 7, 1) ? "#" : get(d, 6, 1) ? "\xE2\x9C\x93" : "\xE2\x80\x93", get(d, 7, 1) ? 1 : 3, bold); break;
        case 0x06:
            waits = get(d, 12, 2) == 0xFFFF && !get(d, 6, 1);
            if (get(d, 12, 2) != 0xFFFF) book_number(ctx, b, t, row, column, number_at(d, 6), style);
            else if (get(d, 6, 1) == 1) table_cell(ctx, t, row, column, get(d, 8, 1) ? "\xE2\x9C\x93" : "\xE2\x80\x93", 3, bold);
            break;
        default: break;
        }
        at = r.next;
    }
}

struct book *book_old(fz_context *ctx, fz_archive *parts, bool comma)
{
    char text[300];
    struct book *b = book_new(ctx, NULL, old_table);
    b->comma = comma;
    b->old = charset_page(1252);
    fz_try(ctx) {
        b->data = fz_read_archive_entry(ctx, parts, fz_has_archive_entry(ctx, parts, "Workbook") ? "Workbook" : "Book");
        struct bytes all = stream(b);
        bool flagged = get(all, 4, 2) >= 0x0600, bold[200] = {0};
        int fonts = 0;
        for (size_t at = 0;;) {
            struct record r = record_at(all, at);
            struct bytes d = r.data;
            if (r.type == 0x0A) break;
            if (r.type == 0x2F) fz_throw(ctx, FZ_ERROR_FORMAT, "encrypted");
            if (r.type == 0x42) b->old = charset_page((int)get(d, 0, 2));
            else if (r.type == 0x22) b->from_1904 = get(d, 0, 2) == 1;
            else if (r.type == 0x31) {
                if (fonts == 4) ++fonts;  // No file has a fourth one
                if (fonts < 200) bold[fonts] = get(d, 6, 2) >= 600;
                ++fonts;
            } else if (r.type == 0x041E) {
                text_at(d, 2, flagged ? 2 : 1, flagged, b->old, text, sizeof text);
                book_format(b, (int)get(d, 0, 2), text);
            } else if (r.type == 0xE0) {
                uint32_t font = get(d, 0, 2);
                book_style(b, (int)get(d, 2, 2), font < 200 && bold[font]);
            } else if (r.type == 0x85 && !(get(d, 4, 1) & 3) && !get(d, 5, 1)) {
                text_at(d, 6, 1, flagged, b->old, text, sizeof text);
                book_add(b, text, NULL, get(d, 0, 4));
            } else if (r.type == 0xFC) read_words(ctx, b, (struct reader){ .all = all, .now = r });
            at = r.next;
        }
        if (!b->count) fz_throw(ctx, FZ_ERROR_FORMAT, "no tables");
    }
    fz_catch(ctx) {
        book_drop(ctx, b);
        fz_rethrow(ctx);
    }
    return b;
}
