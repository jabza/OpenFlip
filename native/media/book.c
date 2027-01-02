// Files with tables: Excel since 2007, OpenDocument, and lines with commas between.
#include "book.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct book *book_new(fz_context *ctx, fz_archive *parts, void (*read)(fz_context *, struct book *, int, struct table *))
{
    struct book *b = fz_malloc_struct(ctx, struct book);
    b->read = read;
    b->shown = -1;
    fz_try(ctx) work_begin(&b->w, ctx, parts ? fz_keep_archive(ctx, parts) : NULL);
    fz_catch(ctx) {
        book_drop(ctx, b);
        fz_rethrow(ctx);
    }
    return b;
}

void book_add(struct book *b, const char *name, const char *part, int64_t at)
{
    if (b->count >= 500) return;
    struct sheet *s = fz_pool_alloc(b->w.ctx, b->w.pool, sizeof *s), **end = &b->sheets;
    *s = (struct sheet){ .name = fz_pool_strdup(b->w.ctx, b->w.pool, name), .part = part, .at = at };
    while (*end) end = &(*end)->next;
    *end = s;
    ++b->count;
}

const struct sheet *book_sheet(const struct book *b, int number)
{
    const struct sheet *s = b->sheets;
    while (s && number--) s = s->next;
    return s;
}

int book_count(const struct book *b) { return b->count; }

struct table *book_table(fz_context *ctx, struct book *b, int number)
{
    const struct sheet *s = book_sheet(b, number);
    if (b->table && b->shown == number) return b->table;
    table_drop(ctx, b->table);
    b->table = NULL;
    b->table = table_new(ctx);
    b->shown = -1;
    if (s) fz_strlcpy(b->table->name, s->name, sizeof b->table->name);
    b->read(ctx, b, number, b->table);
    work_forget(&b->w);
    table_done(ctx, b->table);
    b->shown = number;
    return b->table;
}

void book_drop(fz_context *ctx, struct book *b)
{
    if (!b) return;
    table_drop(ctx, b->table);
    fz_drop_buffer(ctx, b->data);
    fz_drop_buffer(ctx, b->words);
    fz_free(ctx, b->word_at);
    fz_archive *parts = b->w.parts;
    if (b->w.pool) work_end(&b->w);
    fz_drop_archive(ctx, parts);
    fz_free(ctx, b);
}

// --- what cells say, kept once for all of them ---

void book_word(fz_context *ctx, struct book *b, const char *text, size_t size, bool last)
{
    if (!b->words) b->words = fz_new_buffer(ctx, 4096);
    if (b->word_count == b->word_room) {
        int room = b->word_room ? b->word_room * 2 : 256;
        b->word_at = fz_realloc_array(ctx, b->word_at, (size_t)room, uint32_t);
        b->word_room = room;
    }
    if (!b->open) b->word_at[b->word_count] = (uint32_t)b->words->len;
    b->open = !last;
    fz_append_data(ctx, b->words, text, size);
    if (last) fz_append_byte(ctx, b->words, 0), ++b->word_count;
}

const char *book_say(const struct book *b, long number)
{
    return number >= 0 && number < b->word_count ? (const char *)b->words->data + b->word_at[number] : "";
}

void book_format(struct book *b, int id, const char *text)
{
    struct format *f = fz_pool_alloc(b->w.ctx, b->w.pool, sizeof *f);
    *f = (struct format){ b->formats, id, fz_pool_strdup(b->w.ctx, b->w.pool, text) };
    b->formats = f;
}

const char *book_format_of(const struct book *b, int style)
{
    int id = style >= 0 && style < b->style_count ? b->styles[style].format : 0;
    for (const struct format *f = b->formats; f; f = f->next) if (f->id == id) return f->text;
    return number_format(id);
}

void book_style(struct book *b, int format, bool bold)
{
    if (b->style_count < STYLES) b->styles[b->style_count++] = (struct look){ (short)format, bold };
}

void book_number(fz_context *ctx, struct book *b, struct table *t, int row, int column, double value, int style)
{
    char text[200];
    bool bold = style >= 0 && style < b->style_count && b->styles[style].bold;
    number_text(text, sizeof text, value, book_format_of(b, style), b->from_1904, b->comma);
    table_cell(ctx, t, row, column, text, strlen(text), CELL_RIGHT | (bold ? CELL_BOLD : 0));
}

// --- Excel ---

static void office_words(fz_context *ctx, struct book *b, struct xml x)
{
    char some[8192];
    bool words = false;
    while (xml_next(&x)) {
        if (x.is == XML_TEXT) {
            if (words) book_word(ctx, b, some, xml_text(&x, some, sizeof some), false);
        } else if (xml_is(&x, "rPh")) xml_skip(&x);
        else if (xml_is(&x, "t")) words = x.is == XML_START;
        else if (xml_is(&x, "si") && x.is == XML_END) book_word(ctx, b, "", 0, true);
    }
}

static void office_styles(struct book *b, struct xml x)
{
    char text[200];
    bool bold[200] = {0}, cells = false, fonts = false;
    int font = -1;
    while (xml_next(&x)) {
        if (xml_is(&x, "cellXfs")) cells = x.is == XML_START;
        else if (xml_is(&x, "fonts")) fonts = x.is == XML_START;
        else if (x.is != XML_START) continue;
        else if (xml_is(&x, "numFmt") && xml_get(&x, "formatCode", text, sizeof text)) book_format(b, xml_number(&x, "numFmtId", 0), text);
        else if (fonts && xml_is(&x, "font")) ++font;
        else if (fonts && xml_is(&x, "b") && font >= 0 && font < 200) bold[font] = xml_on(&x);
        else if (cells && xml_is(&x, "xf")) {
            int f = xml_number(&x, "fontId", 0);
            book_style(b, xml_number(&x, "numFmtId", 0), f >= 0 && f < 200 && bold[f]);
        }
    }
}

// "BC12" is row 11 and column 54.
static void place(const char *name, int *row, int *column)
{
    int c = 0;
    for (; (*name | 0x20) >= 'a' && (*name | 0x20) <= 'z' && c < 20000; ++name) c = c * 26 + (*name | 0x20) - 'a' + 1;
    long r = strtol(name, NULL, 10);
    if (c < 1 || r < 1 || r > 2000000) return;
    *column = c - 1;
    *row = (int)r - 1;
}

static void office_table(fz_context *ctx, struct book *b, int number, struct table *t)
{
    char text[8192], name[16], kind[12] = "";
    struct xml x = xml_open(work_part(&b->w, book_sheet(b, number)->part));
    int row = -1, column = -1, style = 0;
    size_t used = 0;
    bool words = false;
    while (!t->cut && xml_next(&x)) {
        bool starts = x.is == XML_START;
        if (x.is == XML_TEXT) {
            if (words) used += xml_text(&x, text + used, sizeof text - used);
        } else if (starts && (xml_is(&x, "f") || xml_is(&x, "rPh"))) xml_skip(&x);
        else if (xml_is(&x, "v") || xml_is(&x, "t")) words = starts;
        else if (starts && xml_is(&x, "row")) {
            int given = xml_number(&x, "r", 0);
            row = given > 0 && given < 2000000 ? given - 1 : row + 1;
            column = -1;
            char hidden[8];
            if (xml_get(&x, "hidden", hidden, sizeof hidden) && (*hidden == '1' || *hidden == 't')) xml_skip(&x);
        } else if (starts && xml_is(&x, "c")) {
            ++column;
            if (xml_get(&x, "r", name, sizeof name)) place(name, &row, &column);
            xml_get(&x, "t", kind, sizeof kind);
            style = xml_number(&x, "s", 0);
            used = 0;
            *text = 0;
        } else if (!starts && xml_is(&x, "c") && used) {
            text[used] = 0;
            int bold = style >= 0 && style < b->style_count && b->styles[style].bold ? CELL_BOLD : 0;
            if (!strcmp(kind, "s")) {
                const char *word = book_say(b, strtol(text, NULL, 10));
                table_cell(ctx, t, row, column, word, strlen(word), bold);
            } else if (!strcmp(kind, "b")) table_cell(ctx, t, row, column, *text == '1' ? "\xE2\x9C\x93" : "\xE2\x80\x93", 3, bold);
            else if (*kind && strcmp(kind, "n")) table_cell(ctx, t, row, column, text, used, bold);
            else {
                char *end;
                double value = strtod(text, &end);
                if (end == text) table_cell(ctx, t, row, column, text, used, bold);
                else book_number(ctx, b, t, row, column, value, style);
            }
            used = 0;
        }
    }
}

struct book *book_office(fz_context *ctx, fz_archive *parts, bool comma)
{
    char name[120], id[40], target[512], state[16];
    struct book *b = book_new(ctx, parts, office_table);
    b->comma = comma;
    fz_try(ctx) {
        struct work *w = &b->w;
        const char *main = office_main(w);
        if (!main || !work_part(w, main)) fz_throw(ctx, FZ_ERROR_FORMAT, "no tables");
        char links[600];
        const char *slash = strrchr(main, '/');
        int folder = slash ? (int)(slash + 1 - main) : 0;
        snprintf(links, sizeof links, "%.*s_rels/%s.rels", folder, main, main + folder);
        struct xml x = xml_open(work_part(w, main));
        while (xml_next(&x)) {
            if (x.is != XML_START) continue;
            if (xml_is(&x, "workbookPr")) b->from_1904 = xml_get(&x, "date1904", state, sizeof state) && (*state == '1' || *state == 't');
            if (!xml_is(&x, "sheet") || !xml_get(&x, "r:id", id, sizeof id)) continue;
            xml_get(&x, "name", name, sizeof name);
            if (xml_get(&x, "state", state, sizeof state) && strcmp(state, "visible")) continue;
            struct xml r = xml_open(work_part(w, links));
            while (xml_next(&r))
                if (r.is == XML_START && xml_is(&r, "Relationship") && xml_get(&r, "Id", target, sizeof target) && !strcmp(target, id) &&
                    xml_get(&r, "Target", target, sizeof target)) {
                    const char *part = work_path(w, main, target);
                    if (fz_has_archive_entry(ctx, parts, part) && !strstr(part, "chartsheets")) book_add(b, name, part, 0);
                    break;
                }
        }
        if (!b->count) fz_throw(ctx, FZ_ERROR_FORMAT, "no tables");
        office_styles(b, xml_open(work_part(w, work_path(w, main, "styles.xml"))));
        office_words(ctx, b, xml_open(work_part(w, work_path(w, main, "sharedStrings.xml"))));
    }
    fz_catch(ctx) {
        book_drop(ctx, b);
        fz_rethrow(ctx);
    }
    return b;
}

// --- OpenDocument ---

static void open_table(fz_context *ctx, struct book *b, int number, struct table *t)
{
    char text[8192], kind[16];
    struct xml x = xml_open(work_part(&b->w, "content.xml"));
    for (int i = -1; i < number && xml_next(&x);) i += x.is == XML_START && xml_is(&x, "table");
    int row = 0, column = 0, rows = 1, columns = 1, how = 0, first = t->count;
    size_t used = 0;
    bool words = false;
    for (int deep = 1; deep && !t->cut && xml_next(&x);) {
        bool starts = x.is == XML_START;
        if (x.is == XML_TEXT) {
            if (words) used += xml_text(&x, text + used, sizeof text - used);
            continue;
        }
        if (xml_is(&x, "table")) deep += starts ? 1 : -1;
        else if (starts && (xml_is(&x, "annotation") || xml_is(&x, "shapes") || xml_is(&x, "frame"))) xml_skip(&x);
        else if (xml_is(&x, "table-row")) {
            if (starts) {
                rows = xml_number(&x, "number-rows-repeated", 1);
                column = 0;
                first = t->count;
            } else {
                // A row that stands for several, unless it's only the empty end
                int count = t->count - first;
                for (int i = 1; i < rows && i < 1000 && count; ++i)
                    for (int k = 0; k < count; ++k) {
                        const char *word = fz_pool_strdup(ctx, b->w.pool, (const char *)t->text->data + t->cells[first + k].text);
                        table_cell(ctx, t, row + i, t->cells[first + k].column, word, strlen(word), t->cells[first + k].how);
                    }
                row += rows > 0 && rows < 2000000 ? rows : 1;
                if (row > 2000000) return;
            }
        } else if (xml_is(&x, "table-cell") || xml_is(&x, "covered-table-cell")) {
            if (starts) {
                columns = xml_number(&x, "number-columns-repeated", 1);
                xml_get(&x, "value-type", kind, sizeof kind);
                how = *kind && strcmp(kind, "string") && strcmp(kind, "boolean") ? CELL_RIGHT : 0;
                used = 0;
            } else {
                for (int i = 0; used && i < columns && i < 200; ++i) table_cell(ctx, t, row, column + i, text, used, how);
                column += columns > 0 && columns < 100000 ? columns : 1;
                if (column > 100000) column = 100000;
                used = 0;
            }
        } else if (xml_is(&x, "p")) {
            words = starts;
            if (starts && used && used + 2 < sizeof text) text[used++] = ' ';
        } else if (starts && xml_is(&x, "s") && used + 2 < sizeof text) text[used++] = ' ';
    }
}

struct book *book_open_document(fz_context *ctx, fz_archive *parts)
{
    char name[120];
    struct book *b = book_new(ctx, parts, open_table);
    fz_try(ctx) {
        struct xml x = xml_open(work_part(&b->w, "content.xml"));
        while (xml_next(&x))
            if (x.is == XML_START && xml_is(&x, "table")) xml_get(&x, "name", name, sizeof name), book_add(b, name, NULL, 0);
        if (!b->count) fz_throw(ctx, FZ_ERROR_FORMAT, "no tables");
    }
    fz_catch(ctx) {
        book_drop(ctx, b);
        fz_rethrow(ctx);
    }
    return b;
}

// --- lines with something between ---

static bool is_number(const char *text, size_t size)
{
    bool digit = false;
    for (size_t i = 0; i < size; ++i) {
        if (text[i] >= '0' && text[i] <= '9') digit = true;
        else if (!memchr("+-.,% ", text[i], 6)) return false;
    }
    return digit;
}

static void lines_table(fz_context *ctx, struct book *b, int number, struct table *t)
{
    (void)number;
    const char *at = (const char *)b->data->data, *end = at + b->data->len;
    char text[2048], between = ',';
    int most = 0, row = 0, column = 0;
    size_t used = 0;
    // What the first lines have most of
    static const char marks[] = { ';', '\t', ',', '|' };
    for (size_t i = 0; i < sizeof marks; ++i) {
        int count = 0, lines = 0;
        bool quoted = false;
        for (const char *c = at; c < end && lines < 5; ++c) {
            if (*c == '"') quoted = !quoted;
            count += !quoted && *c == marks[i];
            lines += *c == '\n';
        }
        if (count > most) most = count, between = marks[i];
    }
    bool quoted = false;
    for (; at <= end && !t->cut; ++at) {
        char c = at < end ? *at : '\n';
        if (c == '"' && quoted && at + 1 < end && at[1] == '"') ++at;
        else if (c == '"' && (quoted || !used)) {
            quoted = !quoted;
            continue;
        } else if (at == end || (!quoted && (c == between || c == '\n'))) {
            table_cell(ctx, t, row, column, text, used, is_number(text, used) ? CELL_RIGHT : 0);
            used = 0;
            ++column;
            if (c == '\n') ++row, column = 0;
            continue;
        }
        if (used < sizeof text) text[used++] = c;
    }
}

struct book *book_lines(fz_context *ctx, const char *utf8, size_t size)
{
    struct book *b = book_new(ctx, NULL, lines_table);
    fz_try(ctx) {
        b->data = fz_new_buffer_from_copied_data(ctx, (const unsigned char *)utf8, size);
        book_add(b, "", NULL, 0);
    }
    fz_catch(ctx) {
        book_drop(ctx, b);
        fz_rethrow(ctx);
    }
    return b;
}
