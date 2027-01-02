// Rich text (.rtf) as a page.
#include "read.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { GROUPS = 100, FONTS = 400, PICTURE_MOST = 24 << 20 };
struct state { struct letters how; const unsigned short *letters; bool quiet, symbols, fonts, picture, mark; int after; };
struct rich {
    struct work *w;
    struct state stack[GROUPS], *s;
    struct { int id; const unsigned short *letters; bool symbols; } fonts[FONTS];
    int font_count, font;
    const unsigned short *usual;
    // The paragraph
    bool begun, rows, in_table, cell;
    int heading, level;
    char align;
    int skip;                             // Letters that stand in for the last one
    fz_buffer *picture;
    const char *ending;
    int width, scale, count, half;
};

static void begin(struct rich *r)
{
    struct work *w = r->w;
    if (r->begun) return;
    r->begun = true;
    if (!r->in_table && page_inside(w, TABLE)) page_close(w, TABLE);
    if (r->in_table) {
        if (!page_inside(w, TABLE)) page_open(w, TABLE, "class=\"g\"");
        if (!page_inside(w, ROW)) page_open(w, ROW, NULL);
        if (!page_inside(w, CELL)) page_open(w, CELL, NULL);
    }
    char how[16] = "class=\"a\"";
    if (r->rows) strcpy(how, "class=\"l1\""), how[8] = (char)('1' + (r->level < 0 ? 0 : r->level > 3 ? 3 : r->level));
    else if (r->align) how[7] = r->align;
    page_open(w, r->heading ? (enum block)('0' + r->heading) : PARAGRAPH, how);
}

static void finish(struct rich *r)
{
    if (r->begun) page_close(r->w, r->heading ? (enum block)('0' + r->heading) : PARAGRAPH);
    r->begun = false;
}

static void rune(struct rich *r, int c)
{
    char text[8];
    struct state *s = r->s;
    if (r->skip) {
        --r->skip;
        return;
    }
    if (s->quiet || s->fonts || s->picture) return;
    if (!r->begun && c == ' ') return;
    if (s->mark) r->rows = true;
    begin(r);
    page_letters(r->w, &s->how, text, (size_t)fz_runetochar(text, c));
}

static void text(struct rich *r, const char *from, size_t size)
{
    struct state *s = r->s;
    while (size && r->skip) --size, --r->skip, ++from;
    if (!size || s->quiet || s->fonts || s->picture) return;
    if (!r->begun) while (size && *from == ' ') --size, ++from;
    if (!size) return;
    if (s->mark) r->rows = true;
    begin(r);
    page_letters(r->w, &s->how, from, size);
}

static int hex(int c) { return c >= '0' && c <= '9' ? c - '0' : (c | 0x20) >= 'a' && (c | 0x20) <= 'f' ? (c | 0x20) - 'a' + 10 : -1; }

static void picture_done(struct rich *r)
{
    char name[24];
    if (r->picture && r->picture->len && r->ending) {
        snprintf(name, sizeof name, "p%d.%s", ++r->count, r->ending);
        fz_tree_archive_add_buffer(r->w->ctx, r->w->pictures, name, r->picture);
        begin(r);
        page_picture(r->w, name, (float)r->width / 20 * (float)(r->scale > 0 && r->scale < 1000 ? r->scale : 100) / 100);
    }
    fz_drop_buffer(r->w->ctx, r->picture);
    r->picture = NULL;
}

static void use_font(struct rich *r, int id)
{
    for (int i = 0; i < r->font_count; ++i)
        if (r->fonts[i].id == id) {
            r->s->letters = r->fonts[i].letters;
            r->s->symbols = r->fonts[i].symbols;
            return;
        }
    r->s->letters = r->usual;
    r->s->symbols = false;
}

static bool is_one(const char *word, const char *const *of)
{
    for (; *of; ++of) if (!strcmp(word, *of)) return true;
    return false;
}

static void control(struct rich *r, const char *word, bool given, int value, bool star)
{
    static const char *const quiet[] = {
        "colortbl", "stylesheet", "info", "header", "headerl", "headerr", "headerf", "footer", "footerl", "footerr", "footerf", "fldinst",
        "nonshppict", "objdata", "themedata", "datastore", "latentstyles", "listtable", "listoverridetable", "revtbl", "ftnsep", "ftnsepc",
        "aftnsep", "aftnsepc", "filetbl", "generator", "xmlnstbl", "template", "pnseclvl", "pgptbl", "rsidtbl", "sp", "bkmkstart", "bkmkend", NULL
    };
    static const char *const shown[] = { "shppict", "shpinst", "shptxt", NULL };
    static const struct { const char *word; int rune; } signs[] = {
        {"bullet", 0x2022}, {"endash", 0x2013}, {"emdash", 0x2014}, {"lquote", 0x2018}, {"rquote", 0x2019}, {"ldblquote", 0x201C},
        {"rdblquote", 0x201D}, {"emspace", 0x2003}, {"enspace", 0x2002}, {"qmspace", 0x2005}, {"tab", '\t'}, {"zwj", 0x200D}, {"zwnj", 0x200C}
    };
    struct state *s = r->s;
    bool on = !given || value;
    if (is_one(word, quiet) || (star && !is_one(word, shown))) s->quiet = true;
    else if (!strcmp(word, "fonttbl")) s->fonts = true;
    else if (s->fonts) {
        if (!strcmp(word, "f") && r->font_count < FONTS) r->fonts[r->font_count].letters = r->usual, r->fonts[r->font_count].symbols = false, r->fonts[r->font_count++].id = value;
        else if (!strcmp(word, "fcharset") && r->font_count) {
            r->fonts[r->font_count - 1].letters = value == 238 ? charset_page(1250) : value == 204 ? charset_page(1251) : value == 161 ? charset_page(1253) : r->usual;
            r->fonts[r->font_count - 1].symbols = value == 2;
        }
    } else if (!strcmp(word, "ansicpg")) r->usual = s->letters = charset_page(value);
    else if (!strcmp(word, "uc")) s->after = value < 0 ? 0 : value > 20 ? 20 : value;
    else if (!strcmp(word, "u")) {
        r->skip = 0;
        int c = value < 0 ? value + 65536 : value;
        // A letter beyond the first 65,536 comes in two halves.
        if (c >= 0xD800 && c < 0xDC00) r->half = c;
        else if (c >= 0xDC00 && c < 0xE000) {
            if (r->half) rune(r, 0x10000 + ((r->half - 0xD800) << 10) + c - 0xDC00);
            r->half = 0;
        } else rune(r, c);
        r->skip = s->after;
    } else if (!strcmp(word, "pict") && !s->quiet) {
        s->picture = true;
        r->ending = NULL;
        r->width = 0;
        r->scale = 100;
        fz_drop_buffer(r->w->ctx, r->picture);
        r->picture = NULL;
        r->picture = fz_new_buffer(r->w->ctx, 1024);
    } else if (s->picture) {
        if (!strcmp(word, "pngblip")) r->ending = "png";
        else if (!strcmp(word, "jpegblip")) r->ending = "jpg";
        else if (!strcmp(word, "picwgoal")) r->width = value;
        else if (!strcmp(word, "picscalex")) r->scale = value;
    } else if (s->quiet) return;
    else if (!strcmp(word, "listtext") || !strcmp(word, "pntext")) s->mark = true;
    else if (!strcmp(word, "f")) use_font(r, value);
    else if (!strcmp(word, "b")) s->how.bold = on;
    else if (!strcmp(word, "i")) s->how.italic = on;
    else if (!strcmp(word, "ul")) s->how.under = on;
    else if (!strcmp(word, "ulnone")) s->how.under = false;
    else if (!strcmp(word, "strike")) s->how.struck = on;
    else if (!strcmp(word, "super")) s->how.above = on, s->how.below = false;
    else if (!strcmp(word, "sub")) s->how.below = on, s->how.above = false;
    else if (!strcmp(word, "nosupersub")) s->how.above = s->how.below = false;
    else if (!strcmp(word, "v") || !strcmp(word, "deleted")) s->how.hidden = on;
    else if (!strcmp(word, "plain")) s->how = (struct letters){ .hidden = false };
    else if (!strcmp(word, "pard")) {
        if (!r->begun) r->rows = r->in_table = false, r->heading = r->level = 0, r->align = 0;
    } else if (!strcmp(word, "intbl")) r->in_table = true;
    else if (!strcmp(word, "qc")) r->align = 'm';
    else if (!strcmp(word, "qr")) r->align = 'e';
    else if (!strcmp(word, "ql") || !strcmp(word, "qj")) r->align = 0;
    else if (!strcmp(word, "ilvl")) r->level = value;
    else if (!strcmp(word, "outlinelevel") && !r->begun) r->heading = value < 0 || value > 8 ? 0 : value > 2 ? 3 : value + 1;
    else if (!strcmp(word, "par") || !strcmp(word, "sect") || !strcmp(word, "page")) finish(r), r->rows = false;
    else if (!strcmp(word, "line") && r->begun) page_put(r->w, "<br/>");
    else if (!strcmp(word, "cell") || !strcmp(word, "nestcell")) {
        r->in_table = true;
        if (!r->begun && !page_inside(r->w, CELL)) begin(r); // An empty one has its place too
        finish(r);
        page_close(r->w, CELL);
    } else if (!strcmp(word, "row") || !strcmp(word, "nestrow")) finish(r), page_close(r->w, ROW);
    else for (size_t i = 0; i < sizeof signs / sizeof *signs; ++i) if (!strcmp(word, signs[i].word)) rune(r, signs[i].rune);
}

static void read_all(struct rich *r, const char *at, const char *end)
{
    bool star = false;
    while (at < end && !page_full(r->w)) {
        struct state *s = r->s;
        char c = *at;
        if (c == '{') {
            if (s == r->stack + GROUPS - 1) return;
            r->s = s + 1;
            *r->s = *s;
            r->skip = 0;
            star = false;
            ++at;
        } else if (c == '}') {
            if (s->picture && (s == r->stack || !s[-1].picture)) picture_done(r);
            if (s == r->stack) return;
            bool mark = s->mark && !s[-1].mark;
            --r->s;
            if (mark && r->begun) page_put(r->w, " ");
            r->skip = 0;
            star = false;
            ++at;
        } else if (c == '\\' && at + 1 < end) {
            char word[24];
            size_t n = 0;
            c = *++at;
            if ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') {
                while (at < end && (*at | 0x20) >= 'a' && (*at | 0x20) <= 'z') {
                    if (n < sizeof word - 1) word[n++] = *at;
                    ++at;
                }
                word[n] = 0;
                bool minus = at < end && *at == '-', given = false;
                at += minus;
                long value = 0;
                while (at < end && *at >= '0' && *at <= '9') {
                    given = true;
                    if (value < 100000000) value = value * 10 + *at - '0';
                    ++at;
                }
                if (at < end && *at == ' ') ++at;
                if (!strcmp(word, "bin")) {
                    size_t most = (size_t)(end - at), size = (size_t)value < most ? (size_t)value : most;
                    if (s->picture && r->picture && r->picture->len + size < PICTURE_MOST) fz_append_data(r->w->ctx, r->picture, at, size);
                    at += size;
                } else control(r, word, given, minus ? -(int)value : (int)value, star);
                star = false;
            } else {
                ++at;
                if (c == '*') star = true;
                else if (c == '\'' && at + 1 < end) {
                    int value = hex(at[0]) * 16 + hex(at[1]);
                    at += 2;
                    if (value > 0) rune(r, s->symbols ? 0x2022 : value < 0x80 ? value : s->letters[value & 255]);
                } else if (c == '~') rune(r, 0xA0);
                else if (c == '_') rune(r, '-');
                else if (c == '\n' || c == '\r') control(r, "par", false, 0, false);
                else if (c == '\\' || c == '{' || c == '}') rune(r, c);
            }
        } else if (c == '\r' || c == '\n' || !c) ++at;
        else if (s->picture) {
            int a = hex(c), b = at + 1 < end ? hex(at[1]) : -1;
            if (a >= 0 && b >= 0 && r->picture && r->picture->len < PICTURE_MOST) fz_append_byte(r->w->ctx, r->picture, a * 16 + b);
            at += b >= 0 ? 2 : 1;
        } else if (c & 0x80) rune(r, s->letters[(uint8_t)c]), ++at;
        else {
            const char *from = at;
            while (at < end && at - from < 2000 && !(*at & 0x80) && !strchr("\\{}\r\n", *at)) ++at;
            if (at == from) ++at;
            else text(r, from, (size_t)(at - from));
        }
    }
}

void read_rich_text(struct work *w, const fz_buffer *from)
{
    struct rich *r = fz_malloc_struct(w->ctx, struct rich);
    fz_try(w->ctx) {
        w->pictures = fz_new_tree_archive(w->ctx, NULL);
        r->w = w;
        r->s = r->stack;
        r->usual = charset_page(1252);
        *r->s = (struct state){ .letters = r->usual, .after = 1 };
        read_all(r, (const char *)from->data, (const char *)from->data + from->len);
    }
    fz_always(w->ctx) {
        fz_drop_buffer(w->ctx, r->picture);
        fz_free(w->ctx, r);
    }
    fz_catch(w->ctx) fz_rethrow(w->ctx);
}
