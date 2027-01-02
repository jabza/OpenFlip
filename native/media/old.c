// Word and PowerPoint files from before 2007, as a page. Each is a small file system
// of its own, with the words in one stream and how they look in another.
#include "bytes.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct bytes stream(struct work *w, const char *name)
{
    const fz_buffer *b = work_part(w, name);
    return b ? (struct bytes){ b->data, b->len } : (struct bytes){0};
}

// --- .doc ---

enum { LEVELS = 9, NOT_YET = -1000000, RUNS_MOST = 400000, LISTS_MOST = 2000 };
struct run { uint32_t from, until; uint16_t style, list; uint8_t level; char align; bool table, end, bold, italic, under, struck, hidden, above, below; int32_t picture; };
struct runs { struct run *all; int count, room, last; };
struct level { uint8_t how; int start; char text[24]; };
struct doc {
    struct work *w;
    struct bytes main, table, data;
    struct runs paragraphs, letters;
    struct { uint32_t id; struct level levels[LEVELS]; int at[LEVELS]; } *lists;
    int list_count, title, pictures;
};

static void read_signs(struct bytes b, struct run *r)
{
    for (size_t at = 0; at + 2 < b.size;) {
        uint32_t sign = get(b, at, 2), value = get(b, at + 2, 1);
        static const uint8_t sizes[8] = { 1, 1, 2, 4, 2, 2, 0, 3 };
        size_t size = sizes[sign >> 13];
        if (sign == 0xD608) size = get(b, at + 2, 2) + 1;
        else if (!size) size = value + 1;
        switch (sign) {
        case 0x2416: r->table = value; break;
        case 0x2417: r->end = value; break;
        case 0x460B: r->list = (uint16_t)get(b, at + 2, 2); break;
        case 0x260A: r->level = (uint8_t)(value < LEVELS ? value : LEVELS - 1); break;
        case 0x2403: case 0x2461: r->align = value == 1 ? 'm' : value == 2 ? 'e' : 0; break;
        case 0x0835: r->bold = value & 1; break;
        case 0x0836: r->italic = value & 1; break;
        case 0x0837: r->struck = value & 1; break;
        case 0x083C: r->hidden = value & 1; break;
        case 0x2A3E: r->under = value; break;
        case 0x2A48: r->above = value == 1, r->below = value == 2; break;
        case 0x6A03: r->picture = (int32_t)get(b, at + 2, 4); break;
        default: break;
        }
        at += 2 + size;
    }
}

// How the words look is in pages of 512 bytes, and a list says where those are.
static void read_runs(struct doc *d, struct runs *to, size_t where, bool paragraphs)
{
    struct bytes list = part(d->table, get(d->main, where, 4), get(d->main, where + 4, 4));
    size_t pages = list.size >= 12 ? (list.size - 4) / 8 : 0;
    for (size_t i = 0; i < pages; ++i) {
        struct bytes page = part(d->main, (size_t)(get(list, (pages + 1) * 4 + i * 4, 4) & 0x3FFFFF) * 512, 512);
        uint32_t count = get(page, 511, 1);
        for (uint32_t k = 0; k < count && to->count < RUNS_MOST; ++k) {
            struct run r = { .from = get(page, k * 4, 4), .until = get(page, k * 4 + 4, 4), .picture = -1 };
            size_t at = (size_t)get(page, (count + 1) * 4 + k * (paragraphs ? 13 : 1), 1) * 2, size = get(page, at, 1);
            if (at && paragraphs) {
                if (size) size = size * 2 - 1, at += 1;
                else size = get(page, at + 1, 1) * 2, at += 2;
                r.style = (uint16_t)get(page, at, 2);
                if (size >= 2) read_signs(part(page, at + 2, size - 2), &r);
            } else if (at) read_signs(part(page, at + 1, size), &r);
            if (to->count == to->room) {
                int room = to->room ? to->room * 2 : 256;
                to->all = fz_realloc_array(d->w->ctx, to->all, (size_t)room, struct run);
                to->room = room;
            }
            to->all[to->count++] = r;
        }
    }
}

static const struct run *run_at(struct runs *runs, uint32_t place)
{
    static const struct run none = { .picture = -1 };
    // Nearly always it's the same one as for the last letter, or the next.
    for (int i = 0; i < 2 && runs->last + i < runs->count; ++i) {
        const struct run *r = &runs->all[runs->last + i];
        if (place >= r->from && place < r->until) {
            runs->last += i;
            return r;
        }
    }
    for (int i = 0; i < runs->count; ++i)
        if (place >= runs->all[i].from && place < runs->all[i].until) return &runs->all[runs->last = i];
    return &none;
}

static void read_lists(struct doc *d)
{
    struct bytes lists = part(d->table, get(d->main, 0x2E2, 4), d->table.size);
    int count = (int)get(lists, 0, 2);
    if (!get(d->main, 0x2E6, 4) || count > LISTS_MOST) return;
    d->lists = fz_pool_alloc(d->w->ctx, d->w->pool, (size_t)(count + 1) * sizeof *d->lists);
    memset(d->lists, 0, (size_t)(count + 1) * sizeof *d->lists);
    size_t at = 2 + (size_t)count * 28;
    for (int i = 0; i < count && at < lists.size; ++i) {
        d->lists[i].id = get(lists, 2 + (size_t)i * 28, 4);
        int levels = get(lists, 2 + (size_t)i * 28 + 26, 1) & 1 ? 1 : LEVELS;
        for (int k = 0; k < LEVELS; ++k) d->lists[i].at[k] = NOT_YET;
        for (int k = 0; k < levels; ++k) {
            struct level *l = &d->lists[i].levels[k];
            l->start = (int)(get(lists, at, 4) & 0xFFFF);
            l->how = (uint8_t)get(lists, at + 4, 1);
            at += 28 + get(lists, at + 24, 1) + get(lists, at + 25, 1);
            uint32_t length = get(lists, at, 2), n = 0;
            for (uint32_t c = 0; c < length && n + 3 < sizeof l->text; ++c) {
                uint32_t rune = get(lists, at + 2 + c * 2, 2);
                if (rune < LEVELS) l->text[n++] = '%', l->text[n++] = (char)('1' + rune);
                else if (rune >= ' ' && rune < 0x7F) l->text[n++] = (char)rune;
            }
            at += 2 + (size_t)length * 2;
        }
        d->list_count = i + 1;
    }
}

static bool list_next(struct doc *d, int number, int level, char *out, size_t size)
{
    static const char *const hows[] = { "decimal", "upperRoman", "lowerRoman", "upperLetter", "lowerLetter" };
    *out = 0;
    if (number < 1 || number > 2000) return false;
    uint32_t id = get(d->table, get(d->main, 0x2EA, 4) + 4 + (size_t)(number - 1) * 16, 4);
    int i = 0;
    while (i < d->list_count && d->lists[i].id != id) ++i;
    if (i == d->list_count) return false;
    for (int k = 0; k <= level; ++k) if (d->lists[i].at[k] == NOT_YET) d->lists[i].at[k] = d->lists[i].levels[k].start - (k == level);
    ++d->lists[i].at[level];
    for (int k = level + 1; k < LEVELS; ++k) d->lists[i].at[k] = NOT_YET;
    const struct level *l = &d->lists[i].levels[level];
    if (l->how == 23 || l->how == 255) {
        snprintf(out, size, "%s", l->how == 23 ? "\xE2\x80\xA2" : "");
        return *out;
    }
    size_t n = 0;
    for (const char *c = l->text; *c && n + 2 < size; ++c) {
        if (*c == '%' && c[1] >= '1' && c[1] <= '9') {
            int k = *++c - '1', how = d->lists[i].levels[k].how;
            list_mark(out + n, size - n, hows[how < 5 ? how : 0], d->lists[i].at[k] == NOT_YET ? 1 : d->lists[i].at[k]);
            n += strlen(out + n);
        } else out[n++] = *c;
    }
    out[n] = 0;
    return *out;
}

// The one that Word calls Title. The headings always are the styles 1 to 9.
static int find_title(const struct doc *d)
{
    struct bytes styles = part(d->table, get(d->main, 0xA2, 4), get(d->main, 0xA6, 4));
    size_t at = 2 + get(styles, 0, 2);
    for (int i = 0; i < 4000 && at + 2 <= styles.size; ++i) {
        uint32_t size = get(styles, at, 2);
        if (size && (get(styles, at + 2, 2) & 0xFFF) == 62) return i;
        at += 2 + size + (size & 1);
    }
    return -1;
}

// A picture as it came stands somewhere behind its description.
static void picture(struct doc *d, int32_t where)
{
    struct bytes b = where >= 0 ? part(d->data, (size_t)where, get(d->data, (size_t)where, 4)) : (struct bytes){0};
    char name[24];
    for (size_t i = 0x44; i + 100 < b.size && i < 4000; ++i) {
        bool png = !memcmp(b.at + i, "\x89PNG\r\n", 6);
        if (!png && memcmp(b.at + i, "\xFF\xD8\xFF", 3)) continue;
        fz_buffer *data = fz_new_buffer_from_copied_data(d->w->ctx, b.at + i, b.size - i);
        snprintf(name, sizeof name, "p%d.%s", ++d->pictures, png ? "png" : "jpg");
        fz_try(d->w->ctx) fz_tree_archive_add_buffer(d->w->ctx, d->w->pictures, name, data);
        fz_always(d->w->ctx) fz_drop_buffer(d->w->ctx, data);
        fz_catch(d->w->ctx) fz_rethrow(d->w->ctx);
        page_picture(d->w, name, (float)get(b, 0x1C, 2) / 20 * (float)get(b, 0x20, 2) / 1000);
        return;
    }
}

struct writer { char text[2000]; size_t used; struct letters how; bool begun; enum block what; int field; bool result[8]; };

static void flush(struct doc *d, struct writer *o)
{
    page_letters(d->w, &o->how, o->text, o->used);
    o->used = 0;
}

static void begin(struct doc *d, struct writer *o, const struct run *p)
{
    struct work *w = d->w;
    char mark[40], how[16] = "class=\"a\"";
    if (o->begun) return;
    o->begun = true;
    if (!p->table && page_inside(w, TABLE)) page_close(w, TABLE);
    if (p->table) {
        if (!page_inside(w, TABLE)) page_open(w, TABLE, "class=\"g\"");
        if (!page_inside(w, ROW)) page_open(w, ROW, NULL);
        if (!page_inside(w, CELL)) page_open(w, CELL, NULL);
    }
    int heading = p->style && p->style == d->title ? 1 : p->style >= 1 && p->style <= 9 ? p->style > 3 ? 3 : p->style : 0;
    bool row = list_next(d, p->list, p->level, mark, sizeof mark);
    o->what = heading ? (enum block)('0' + heading) : PARAGRAPH;
    if (row && !heading) strcpy(how, "class=\"l1\""), how[8] = (char)('1' + (p->level > 3 ? 3 : p->level));
    else if (p->align) how[7] = p->align;
    page_open(w, o->what, how);
    if (row) page_text(w, mark, strlen(mark)), page_put(w, "&#8194;");
}

static void finish(struct doc *d, struct writer *o)
{
    flush(d, o);
    if (o->begun) page_close(d->w, o->what);
    o->begun = false;
}

static void letter(struct doc *d, struct writer *o, uint32_t c, uint32_t place)
{
    struct work *w = d->w;
    if (c == 0x13) {
        if (o->field < 7) o->result[++o->field] = false;
        return;
    }
    if (c == 0x14 || c == 0x15) {
        if (o->field) o->result[o->field] = true;
        if (c == 0x15 && o->field) --o->field;
        return;
    }
    for (int i = 1; i <= o->field; ++i) if (!o->result[i]) return;
    const struct run *p = run_at(&d->paragraphs, place);
    if (c == '\r' || c == 0x0C) {
        finish(d, o);
        return;
    }
    if (c == 7) {
        if (!p->end && !page_inside(w, CELL)) begin(d, o, &(struct run){ .table = true });
        finish(d, o);
        page_close(w, p->end ? ROW : CELL);
        return;
    }
    const struct run *r = run_at(&d->letters, place);
    struct letters how = { r->bold, r->italic, r->under, r->struck, r->above, r->below, r->hidden };
    if (memcmp(&how, &o->how, sizeof how)) flush(d, o), o->how = how;
    if (c == 1) {
        if (r->picture < 0) return;
        begin(d, o, p);
        flush(d, o);
        picture(d, r->picture);
    } else if (c == 0x0B) {
        flush(d, o);
        if (o->begun) page_put(w, "<br/>");
    } else if (c == 0x1E || c >= ' ' || c == '\t') {
        if (c == 0x1E) c = '-';
        if (c == 0x1F || how.hidden) return;
        if (!o->begun && c == ' ') return;
        begin(d, o, p);
        o->used += (size_t)fz_runetochar(o->text + o->used, (int)c);
        if (o->used > sizeof o->text - 10) flush(d, o);
    }
}

void read_old_word(struct work *w)
{
    struct doc *d = fz_pool_alloc(w->ctx, w->pool, sizeof *d);
    struct writer *o = fz_pool_alloc(w->ctx, w->pool, sizeof *o);
    memset(d, 0, sizeof *d);
    memset(o, 0, sizeof *o);
    d->w = w;
    d->main = stream(w, "WordDocument");
    uint32_t version = get(d->main, 2, 2), flags = get(d->main, 0x0A, 2);
    if (get(d->main, 0, 1) != 0xEC && get(d->main, 0, 1) != 0xDC) fz_throw(w->ctx, FZ_ERROR_FORMAT, "no words");
    if (flags & 0x100) fz_throw(w->ctx, FZ_ERROR_FORMAT, "encrypted");
    const unsigned short *old = charset_page(1252);
    w->pictures = fz_new_tree_archive(w->ctx, NULL);
    if (version < 0xC1) {                 // Word 95 and before. Only the words
        uint32_t until = get(d->main, 0x1C, 4);
        for (uint32_t i = get(d->main, 0x18, 4); i < until && i < d->main.size && !page_full(w); ++i) letter(d, o, d->main.at[i] < 0x80 ? d->main.at[i] : old[d->main.at[i]], i);
        finish(d, o);
        return;
    }
    d->table = stream(w, flags & 0x200 ? "1Table" : "0Table");
    d->data = stream(w, "Data");
    fz_try(w->ctx) {
        read_runs(d, &d->letters, 0xFA, false);
        read_runs(d, &d->paragraphs, 0x102, true);
        read_lists(d);
        d->title = find_title(d);
        struct bytes pieces = part(d->table, get(d->main, 0x1A2, 4), get(d->main, 0x1A6, 4));
        size_t at = 0;
        while (get(pieces, at, 1) == 1) at += 3 + get(pieces, at + 1, 2);
        pieces = part(pieces, at + 5, get(pieces, at + 1, 4));
        size_t count = pieces.size >= 16 ? (pieces.size - 4) / 12 : 0;
        uint32_t words = get(d->main, 0x4C, 4);
        for (size_t i = 0; i < count && !page_full(w); ++i) {
            uint32_t from = get(pieces, i * 4, 4), until = get(pieces, i * 4 + 4, 4), where = get(pieces, (count + 1) * 4 + i * 8 + 2, 4);
            bool small = where & 0x40000000;
            where &= 0x3FFFFFFF;
            if (small) where /= 2;
            if (until > words) until = words;
            for (uint32_t c = from; c < until && where < d->main.size && !page_full(w); ++c, where += small ? 1 : 2) {
                uint32_t value = small ? old[d->main.at[where]] : get(d->main, where, 2);
                if (small && d->main.at[where] < 0x80) value = d->main.at[where];
                if (!small && value >= 0xD800 && value < 0xDC00) { // Two halves of one
                    uint32_t low = get(d->main, where + 2, 2);
                    value = low >= 0xDC00 && low < 0xE000 ? 0x10000 + ((value - 0xD800) << 10) + low - 0xDC00 : ' ';
                } else if (!small && value >= 0xDC00 && value < 0xE000) continue;
                letter(d, o, value, where);
            }
        }
        finish(d, o);
    }
    fz_always(w->ctx) {
        fz_free(w->ctx, d->letters.all);
        fz_free(w->ctx, d->paragraphs.all);
    }
    fz_catch(w->ctx) fz_rethrow(w->ctx);
}

// --- .ppt ---

// Writes the text of one record. Paragraphs end with \r, and lines with 0x0B.
static void slide_text(struct work *w, struct bytes b, bool wide, int kind)
{
    bool title = kind == 0 || kind == 6, rows = kind == 1 || kind == 7 || kind == 8;
    size_t count = b.size / (wide ? 2 : 1);
    struct letters how = {0};
    char out[512];
    size_t used = 0;
    bool begun = false;
    enum block what = title ? HEADING_2 : PARAGRAPH;
    for (size_t i = 0; i <= count && !page_full(w); ++i) {
        uint32_t c = i == count ? '\r' : get(b, wide ? i * 2 : i, wide ? 2 : 1);
        bool end = c == '\r' || c == '\n';
        if (!begun && !end && c > ' ') {
            begun = true;
            page_open(w, what, rows ? "class=\"l1\"" : NULL);
            if (rows) page_put(w, "&#8226;&#8194;");
        }
        if (used && (end || c == 0x0B || used > sizeof out - 8)) page_letters(w, &how, out, used), used = 0;
        if (end && begun) page_close(w, what), begun = false;
        else if (c == 0x0B && begun) page_put(w, "<br/>");
        else if (begun && c >= ' ' && !(c >= 0xD800 && c < 0xE000)) used += (size_t)fz_runetochar(out + used, (int)c);
    }
}

enum { SLIDES = 2000 };
struct show { struct bytes all; uint32_t at[SLIDES]; int count; };

// Goes through records, which may hold others. Those of a list of slides belong to the
// slide before them. In a slide itself it's what was written outside its two fields.
static void records(struct work *w, struct show *s, struct bytes b, int deep, bool outline, int *kind, int *number)
{
    for (size_t at = 0; at + 8 <= b.size && !page_full(w);) {
        uint32_t head = get(b, at, 2), type = get(b, at + 2, 2), size = get(b, at + 4, 4);
        struct bytes in = part(b, at + 8, size);
        at += 8 + (size_t)in.size;
        if (type == 0x03F3 && outline) {  // Where a slide's own record is, by its number
            uint32_t id = get(in, 0, 4);
            page_close(w, SLIDE);
            page_open(w, SLIDE, "class=\"s\"");
            fz_append_printf(w->ctx, w->out, "<p class=\"n\">%d</p>", ++*number);
            int other = -1, none = 0;
            if (id < SLIDES && s->at[id]) records(w, s, part(s->all, s->at[id] + 8, get(s->all, s->at[id] + 4, 4)), 1, false, &other, &none);
        } else if (type == 0x0F9F) *kind = (int)get(in, 0, 4);
        else if (type == 0x0FA0 || type == 0x0FA8) slide_text(w, in, type == 0x0FA0, *kind);
        else if ((head & 15) == 15 && deep < 12 && type != 0x03F8 && type != 0x03F0) records(w, s, in, deep + 1, outline, kind, number);
    }
}

void read_old_slides(struct work *w)
{
    struct show *s = fz_pool_alloc(w->ctx, w->pool, sizeof *s);
    memset(s, 0, sizeof *s);
    s->all = stream(w, "PowerPoint Document");
    if (!s->all.size) fz_throw(w->ctx, FZ_ERROR_FORMAT, "no slides");
    // The last place that a record is said to be at is the newest.
    for (size_t at = 0; at + 8 <= s->all.size;) {
        uint32_t type = get(s->all, at + 2, 2), size = get(s->all, at + 4, 4);
        struct bytes in = part(s->all, at + 8, size);
        for (size_t i = 0; type == 0x1772 && i + 4 <= in.size;) {
            uint32_t entry = get(in, i, 4), first = entry & 0xFFFFF, count = entry >> 20;
            i += 4;
            for (uint32_t k = 0; k < count && i + 4 <= in.size; ++k, i += 4) if (first + k < SLIDES) s->at[first + k] = get(in, i, 4);
        }
        at += 8 + (size_t)in.size;
    }
    int kind = -1, number = 0;
    for (size_t at = 0; at + 8 <= s->all.size;) {
        uint32_t type = get(s->all, at + 2, 2), size = get(s->all, at + 4, 4);
        struct bytes in = part(s->all, at + 8, size);
        // The document, and in it the list of its slides. Those of masters and notes have another mark.
        for (size_t i = 0; type == 0x03E8 && i + 8 <= in.size;) {
            struct bytes list = part(in, i + 8, get(in, i + 4, 4));
            if (get(in, i + 2, 2) == 0x0FF0 && get(in, i, 2) >> 4 == 0) records(w, s, list, 0, true, &kind, &number);
            i += 8 + (size_t)list.size;
        }
        at += 8 + (size_t)in.size;
        if (number) break;
    }
    page_close(w, SLIDE);
    if (!number) fz_throw(w->ctx, FZ_ERROR_FORMAT, "no slides");
}
