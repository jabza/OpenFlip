// Word and PowerPoint files since 2007, as a page for a small screen: the words with
// their headings, lists, tables and pictures, but not where they stood on paper.
#include "read.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- what a part points to ---

struct relation { struct relation *next; const char *id, *target; bool outside; };

static struct relation *relations(struct work *w, const char *part)
{
    char name[600], id[40], target[512], mode[16];
    const char *slash = strrchr(part, '/');
    int folder = slash ? (int)(slash + 1 - part) : 0;
    struct relation *all = NULL;
    snprintf(name, sizeof name, "%.*s_rels/%s.rels", folder, part, part + folder);
    struct xml x = xml_open(work_part(w, name));
    for (int count = 0; xml_next(&x) && count < 20000;) {
        if (x.is != XML_START || !xml_is(&x, "Relationship") || !xml_get(&x, "Id", id, sizeof id) || !xml_get(&x, "Target", target, sizeof target)) continue;
        struct relation *r = fz_pool_alloc(w->ctx, w->pool, sizeof *r);
        r->outside = xml_get(&x, "TargetMode", mode, sizeof mode) && !strcmp(mode, "External");
        r->id = fz_pool_strdup(w->ctx, w->pool, id);
        r->target = r->outside ? fz_pool_strdup(w->ctx, w->pool, target) : work_path(w, part, target);
        r->next = all;
        all = r;
        ++count;
    }
    return all;
}

static const struct relation *relation(const struct relation *all, const char *id)
{
    while (all && strcmp(all->id, id)) all = all->next;
    return all;
}

const char *office_main(struct work *w)
{
    char type[200], target[512];
    struct xml x = xml_open(work_part(w, "_rels/.rels"));
    while (xml_next(&x))
        if (x.is == XML_START && xml_is(&x, "Relationship") && xml_get(&x, "Type", type, sizeof type) && strstr(type, "/officeDocument") &&
            strlen(type) > 15 && !strcmp(type + strlen(type) - 15, "/officeDocument") && xml_get(&x, "Target", target, sizeof target))
            return work_path(w, "", target);
    return NULL;
}

// MuPDF reads these. Drawings for Windows, EMF and WMF, aren't among them.
static void picture(struct work *w, const struct relation *all, const char *id, float width)
{
    static const char *const known[] = { "png", "jpg", "jpeg", "gif", "bmp", "tif", "tiff", "svg" };
    const struct relation *r = relation(all, id);
    const char *dot = r && !r->outside ? strrchr(r->target, '.') : NULL;
    for (size_t i = 0; dot && i < sizeof known / sizeof *known; ++i)
        if (!fz_strcasecmp(dot + 1, known[i]) && fz_has_archive_entry(w->ctx, w->parts, r->target)) {
            page_picture(w, r->target, width);
            return;
        }
}

// --- Word's styles and lists ---

enum { LEVELS = 9, NOT_YET = -1000000 };
struct style { struct style *next; const char *id, *parent; int heading, list, level; };
struct list { struct list *next; int id, base; bool own, used; struct { char how[16], text[24]; int start; } levels[LEVELS]; int at[LEVELS]; };
struct word { struct work *w; struct style *styles; struct list *lists, *numbers; struct relation *links; int notes[500]; int count; };

static int heading_of(const char *name)
{
    if (!fz_strcasecmp(name, "title")) return 1;
    if (fz_strncasecmp(name, "heading ", 8)) return 0;
    int level = atoi(name + 8);
    return level < 1 ? 0 : level > 3 ? 3 : level;
}

static void read_styles(struct word *d, const char *part)
{
    char text[80];
    struct xml x = xml_open(work_part(d->w, part));
    struct style *s = NULL;
    while (xml_next(&x)) {
        if (x.is == XML_END && xml_is(&x, "style")) s = NULL;
        if (x.is != XML_START) continue;
        if (xml_is(&x, "style") && xml_get(&x, "styleId", text, sizeof text)) {
            s = fz_pool_alloc(d->w->ctx, d->w->pool, sizeof *s);
            *s = (struct style){ .next = d->styles, .id = fz_pool_strdup(d->w->ctx, d->w->pool, text), .list = -1 };
            d->styles = s;
        } else if (!s) continue;
        else if (xml_is(&x, "name") && xml_get(&x, "val", text, sizeof text)) s->heading = heading_of(text);
        else if (xml_is(&x, "basedOn") && xml_get(&x, "val", text, sizeof text)) s->parent = fz_pool_strdup(d->w->ctx, d->w->pool, text);
        else if (xml_is(&x, "outlineLvl") && !s->heading) {
            int level = xml_number(&x, "val", 9);
            if (level >= 0 && level < 9) s->heading = level > 2 ? 3 : level + 1;
        } else if (xml_is(&x, "numId")) s->list = xml_number(&x, "val", -1);
        else if (xml_is(&x, "ilvl")) s->level = xml_number(&x, "val", 0);
    }
}

static struct style style_of(const struct word *d, const char *id)
{
    struct style found = { .list = -1 };
    for (int deep = 0; id && *id && deep < 12; ++deep) {
        const struct style *s = d->styles;
        while (s && strcmp(s->id, id)) s = s->next;
        if (!s) break;
        if (!found.heading) found.heading = s->heading;
        if (found.list < 0 && s->list >= 0) found.list = s->list, found.level = s->level;
        id = s->parent;
    }
    return found;
}

static struct list *list_find(struct list *all, int id)
{
    while (all && all->id != id) all = all->next;
    return all;
}

static void read_lists(struct word *d, const char *part)
{
    struct xml x = xml_open(work_part(d->w, part));
    struct list *l = NULL;
    int level = 0;
    while (xml_next(&x)) {
        if (x.is == XML_END && (xml_is(&x, "abstractNum") || xml_is(&x, "num"))) l = NULL;
        if (x.is != XML_START) continue;
        bool base = xml_is(&x, "abstractNum");
        if (base || xml_is(&x, "num")) {
            l = fz_pool_alloc(d->w->ctx, d->w->pool, sizeof *l);
            memset(l, 0, sizeof *l);
            l->id = xml_number(&x, base ? "abstractNumId" : "numId", -1);
            l->base = -1;
            for (int i = 0; i < LEVELS; ++i) l->at[i] = NOT_YET, l->levels[i].start = -1;
            struct list **first = base ? &d->lists : &d->numbers;
            l->next = *first;
            *first = l;
        } else if (!l) continue;
        else if (xml_is(&x, "abstractNumId")) l->base = xml_number(&x, "val", -1);
        else if (xml_is(&x, "lvl") || xml_is(&x, "lvlOverride")) {
            level = xml_number(&x, "ilvl", 0);
            level = level < 0 ? 0 : level >= LEVELS ? LEVELS - 1 : level;
        } else if (xml_is(&x, "numFmt")) xml_get(&x, "val", l->levels[level].how, sizeof l->levels[level].how), l->own = true;
        else if (xml_is(&x, "lvlText")) xml_get(&x, "val", l->levels[level].text, sizeof l->levels[level].text);
        else if (xml_is(&x, "start") || xml_is(&x, "startOverride")) l->levels[level].start = xml_number(&x, "val", 1);
    }
}

// Counts on, and writes what stands before this row, such as "2.1".
static bool list_next(struct word *d, int number, int level, char *out, size_t size)
{
    struct list *n = list_find(d->numbers, number), *l = n && !n->own ? list_find(d->lists, n->base) : n;
    *out = 0;
    if (!number || !n || !l) return false;
    level = level < 0 ? 0 : level >= LEVELS ? LEVELS - 1 : level;
    for (int i = 0; i <= level; ++i) {
        int other = n->levels[i].start, start = other >= 0 ? other : l->levels[i].start >= 0 ? l->levels[i].start : 1;
        if (l->at[i] == NOT_YET || (i == level && other >= 0 && !n->used)) l->at[i] = start - (i == level);
    }
    n->used = true;
    ++l->at[level];
    for (int i = level + 1; i < LEVELS; ++i) l->at[i] = NOT_YET;
    if (!strcmp(l->levels[level].how, "bullet")) {
        snprintf(out, size, "\xE2\x80\xA2");
        return true;
    }
    size_t at = 0;
    for (const char *c = l->levels[level].text; *c && at + 2 < size; ++c) {
        if (*c == '%' && c[1] >= '1' && c[1] <= '9') {
            int i = *++c - '1';
            list_mark(out + at, size - at, l->levels[i].how, l->at[i] == NOT_YET ? 1 : l->at[i]);
            at += strlen(out + at);
        } else out[at++] = *c;
    }
    out[at] = 0;
    return *out;
}

// --- a Word file's paragraphs ---

struct paragraph { bool begun, rows; int heading, list, level; char align[12]; };

static void begin_row(struct work *w, int level, const char *mark)
{
    char how[40];
    snprintf(how, sizeof how, "class=\"l%d\"", level > 3 ? 4 : level + 1);
    page_open(w, PARAGRAPH, how);
    page_text(w, mark, strlen(mark));
    page_put(w, "&#8194;");
}

static void begin(struct word *d, struct paragraph *p)
{
    if (p->begun) return;
    p->begun = true;
    char mark[40];
    bool row = list_next(d, p->list, p->level, mark, sizeof mark);
    const char *side = !strcmp(p->align, "center") ? "class=\"m\"" : !strcmp(p->align, "right") || !strcmp(p->align, "end") ? "class=\"e\"" : NULL;
    if (row && !p->heading) begin_row(d->w, p->level, mark);
    else {
        page_open(d->w, p->heading ? (enum block)('0' + p->heading) : PARAGRAPH, side);
        if (row) page_text(d->w, mark, strlen(mark)), page_put(d->w, " ");
    }
}

static void finish(struct word *d, struct paragraph *p)
{
    if (p->begun) page_close(d->w, p->heading ? (enum block)('0' + p->heading) : PARAGRAPH);
    *p = (struct paragraph){ .list = -1 };
}

static void paragraph_how(struct word *d, struct xml *x, struct paragraph *p)
{
    char id[80];
    bool levels = false;
    for (int deep = 1; deep && xml_next(x);) {
        deep += x->is == XML_START ? 1 : x->is == XML_END ? -1 : 0;
        if (x->is != XML_START) continue;
        if (xml_is(x, "rPr") || xml_is(x, "sectPr") || xml_is(x, "pPrChange")) {
            xml_skip(x);
            --deep;
        } else if (xml_is(x, "pStyle") && xml_get(x, "val", id, sizeof id)) {
            struct style s = style_of(d, id);
            p->heading = s.heading;
            if (p->list < 0) p->list = s.list;
            if (!levels) p->level = s.level;
        } else if (xml_is(x, "numId")) p->list = xml_number(x, "val", -1);
        else if (xml_is(x, "ilvl")) p->level = xml_number(x, "val", 0), levels = true;
        else if (xml_is(x, "jc")) xml_get(x, "val", p->align, sizeof p->align);
        else if (xml_is(x, "outlineLvl") && !p->heading) {
            int level = xml_number(x, "val", 9);
            if (level >= 0 && level < 9) p->heading = level > 2 ? 3 : level + 1;
        }
    }
}

static struct letters run_how(struct xml *x)
{
    struct letters how = {0};
    char value[16];
    for (int deep = 1; deep && xml_next(x);) {
        deep += x->is == XML_START ? 1 : x->is == XML_END ? -1 : 0;
        if (x->is != XML_START) continue;
        if (xml_is(x, "rPrChange")) xml_skip(x), --deep;
        else if (xml_is(x, "b")) how.bold = xml_on(x);
        else if (xml_is(x, "i")) how.italic = xml_on(x);
        else if (xml_is(x, "u")) how.under = xml_on(x);
        else if (xml_is(x, "strike")) how.struck = xml_on(x);
        else if (xml_is(x, "vanish")) how.hidden = xml_on(x);
        else if (xml_is(x, "vertAlign") && xml_get(x, "val", value, sizeof value)) {
            how.above = !strcmp(value, "superscript");
            how.below = !strcmp(value, "subscript");
        }
    }
    return how;
}

static void write_xml(struct work *w, const struct letters *how, const struct xml *x)
{
    char some[4096];
    struct xml part = *x;
    // In pieces, which never end within a sign or a letter.
    while (part.length) {
        size_t n = part.length;
        if (n > sizeof some - 8) {
            n = sizeof some - 8;
            for (size_t back = 0; back < 16; ++back) if (part.name[n - back] == '&' || part.name[n - back] == ' ') { n -= back; break; }
            while (n > 1 && (part.name[n] & 0xC0) == 0x80) --n;
        }
        struct xml piece = part;
        piece.length = n;
        page_letters(w, how, some, xml_text(&piece, some, sizeof some));
        part.name += n;
        part.length -= n;
    }
}

static bool passed_over(const struct xml *x)
{
    static const char *const names[] = {
        "del", "moveFrom", "Fallback", "sectPr", "tblPr", "tblGrid", "trPr", "sdtPr", "sdtEndPr", "instrText", "delText",
        "tblPrEx", "ruby", "pos", "posOffset", "pctWidth", "pctHeight", "align"
    };
    for (size_t i = 0; i < sizeof names / sizeof *names; ++i) if (xml_is(x, names[i])) return true;
    return false;
}

static void read_body(struct word *d, struct xml *x, int stop)
{
    enum { DEEP = 6 };
    struct work *w = d->w;
    struct paragraph stack[DEEP], *p = stack;
    struct letters run = {0};
    bool words = false;
    float width = 0;
    char id[80];
    for (int i = 0; i < DEEP; ++i) stack[i] = (struct paragraph){ .list = -1 };
    for (int deep = 0; !page_full(w) && xml_next(x);) {
        if (x->is == XML_TEXT) {
            if (!words) continue;
            begin(d, p);
            write_xml(w, &run, x);
        } else if (x->is == XML_START) {
            if (passed_over(x)) {
                xml_skip(x);
                continue;
            }
            ++deep;
            if (xml_is(x, "p")) {
                // A box with text may stand inside another paragraph.
                if (p < stack + DEEP - 1) ++p;
                *p = (struct paragraph){ .list = -1 };
            } else if (xml_is(x, "pPr")) paragraph_how(d, x, p), --deep;
            else if (xml_is(x, "r")) run = (struct letters){0};
            else if (xml_is(x, "rPr")) run = run_how(x), --deep;
            else if (xml_is(x, "t")) words = true;
            else if (xml_is(x, "tab") && p->begun) page_put(w, "&#8195;");
            else if (xml_is(x, "noBreakHyphen")) begin(d, p), page_put(w, "-");
            else if (xml_is(x, "sym")) begin(d, p), page_put(w, "&#8226;");
            else if (xml_is(x, "cr") || xml_is(x, "br")) {
                if (p->begun) page_put(w, "<br/>");
            } else if (xml_is(x, "extent")) width = (float)xml_number(x, "cx", 0) / 12700;
            else if (xml_is(x, "blip") || xml_is(x, "imagedata")) {
                if (xml_get(x, xml_is(x, "blip") ? "r:embed" : "r:id", id, sizeof id)) begin(d, p), picture(w, d->links, id, width);
                width = 0;
            } else if (xml_is(x, "tbl")) page_open(w, TABLE, "class=\"g\"");
            else if (xml_is(x, "tr")) page_open(w, ROW, NULL);
            else if (xml_is(x, "tc")) page_open(w, CELL, NULL);
            else if (xml_is(x, "tcPr")) {
                // The cell is written again with how many columns it takes.
                int span = 1;
                for (int in = 1; in && xml_next(x);) {
                    in += x->is == XML_START ? 1 : x->is == XML_END ? -1 : 0;
                    if (x->is == XML_START && xml_is(x, "gridSpan")) span = xml_number(x, "val", 1);
                }
                --deep;
                if (span > 1 && span < 100 && w->deep && w->open[w->deep - 1] == CELL && w->out->len > 4 && !memcmp(w->out->data + w->out->len - 4, "<td>", 4)) {
                    w->out->len -= 1;
                    fz_append_printf(w->ctx, w->out, " colspan=\"%d\">", span);
                }
            } else if (xml_is(x, "footnoteReference") || xml_is(x, "endnoteReference")) {
                int note = xml_number(x, "id", 0);
                if (note > 0 && d->count < (int)(sizeof d->notes / sizeof *d->notes)) {
                    d->notes[d->count++] = xml_is(x, "footnoteReference") ? note : -note;
                    begin(d, p);
                    fz_append_printf(w->ctx, w->out, "<sup>%d</sup>", d->count);
                }
            }
        } else {
            --deep;
            if (xml_is(x, "t")) words = false;
            else if (xml_is(x, "p")) {
                finish(d, p);
                if (p > stack) --p;
            } else if (xml_is(x, "tc")) page_close(w, CELL);
            else if (xml_is(x, "tr")) page_close(w, ROW);
            else if (xml_is(x, "tbl")) page_close(w, TABLE);
            if (deep < stop) return;
        }
    }
}

static void read_notes(struct word *d, const char *part, int sign)
{
    for (int i = 0; i < d->count; ++i) {
        struct xml x = xml_open(d->notes[i] * sign > 0 ? work_part(d->w, part) : NULL);
        while (xml_next(&x)) {
            if (x.is != XML_START || !(xml_is(&x, "footnote") || xml_is(&x, "endnote")) || xml_number(&x, "id", 0) != d->notes[i] * sign) continue;
            page_open(d->w, NOTE, "class=\"f\"");
            fz_append_printf(d->w->ctx, d->w->out, "<sup>%d</sup> ", i + 1);
            read_body(d, &x, 0);
            page_close(d->w, NOTE);
            break;
        }
    }
}

void read_word(struct work *w)
{
    const char *part = office_main(w);
    struct word *d = fz_pool_alloc(w->ctx, w->pool, sizeof *d);
    memset(d, 0, sizeof *d);
    d->w = w;
    if (!part || !work_part(w, part)) fz_throw(w->ctx, FZ_ERROR_FORMAT, "no document");
    read_styles(d, work_path(w, part, "styles.xml"));
    read_lists(d, work_path(w, part, "numbering.xml"));
    d->links = relations(w, part);
    struct xml x = xml_open(work_part(w, part));
    while (xml_next(&x) && !(x.is == XML_START && xml_is(&x, "body"))) {}
    read_body(d, &x, 0);
    if (!d->count) return;
    page_put(w, "<hr/>");
    d->links = NULL;
    int count = d->count; // A note in a note isn't followed
    read_notes(d, work_path(w, part, "footnotes.xml"), 1);
    d->count = count;
    read_notes(d, work_path(w, part, "endnotes.xml"), -1);
}

// --- slides ---

struct shape { bool title, rows, over, other; float width; };

static void slide_text(struct work *w, struct xml *x, const struct relation *links, bool titles)
{
    struct shape s = {0};
    struct letters run = {0};
    bool words = false, begun = false, bullet = false;
    int level = 0;
    char value[80];
    enum block now = PARAGRAPH;
    while (!page_full(w) && xml_next(x)) {
        if (x->is == XML_TEXT) {
            if (!words || s.over || s.title != titles) continue;
            if (!begun) {
                begun = true;
                now = s.title ? HEADING_2 : PARAGRAPH;
                if (bullet && !s.title && !page_inside(w, TABLE)) begin_row(w, level, "\xE2\x80\xA2");
                else page_open(w, now, NULL);
            }
            write_xml(w, &run, x);
            continue;
        }
        bool starts = x->is == XML_START;
        if (starts && (xml_is(x, "Fallback") || xml_is(x, "timing") || xml_is(x, "extLst"))) {
            xml_skip(x);
        } else if (starts && (xml_is(x, "sp") || xml_is(x, "pic") || xml_is(x, "graphicFrame"))) s = (struct shape){0};
        else if (starts && xml_is(x, "ph")) {
            xml_get(x, "type", value, sizeof value);
            s.title = !strcmp(value, "title") || !strcmp(value, "ctrTitle");
            s.over = !strcmp(value, "dt") || !strcmp(value, "ftr") || !strcmp(value, "sldNum") || !strcmp(value, "hdr");
            s.rows = !*value || !strcmp(value, "body") || !strcmp(value, "obj");
        } else if (starts && xml_is(x, "ext") && !s.width) s.width = (float)xml_number(x, "cx", 0) / 12700 / 4; // A slide is ten inches
        else if (xml_is(x, "p")) {
            if (!starts && begun) page_close(w, now);
            begun = false;
            level = 0;
            bullet = s.rows;
        } else if (starts && xml_is(x, "pPr")) level = xml_number(x, "lvl", 0);
        else if (starts && xml_is(x, "buNone")) bullet = false;
        else if (starts && (xml_is(x, "buChar") || xml_is(x, "buAutoNum"))) bullet = true;
        else if (starts && xml_is(x, "r")) run = (struct letters){0};
        else if (starts && xml_is(x, "rPr")) {
            run.bold = xml_get(x, "b", value, sizeof value) && (*value == '1' || *value == 't');
            run.italic = xml_get(x, "i", value, sizeof value) && (*value == '1' || *value == 't');
        } else if (xml_is(x, "t")) words = starts;
        else if (starts && xml_is(x, "br") && begun) page_put(w, "<br/>");
        else if (titles) continue;
        else if (starts && xml_is(x, "blip")) {
            if (xml_get(x, "r:embed", value, sizeof value)) {
                page_open(w, PARAGRAPH, "class=\"m\"");
                picture(w, links, value, 0);
                page_close(w, PARAGRAPH);
            }
        } else if (xml_is(x, "tbl")) starts ? (void)page_open(w, TABLE, "class=\"g\"") : page_close(w, TABLE);
        else if (xml_is(x, "tr")) starts ? (void)page_open(w, ROW, NULL) : page_close(w, ROW);
        else if (xml_is(x, "tc")) starts ? (void)page_open(w, CELL, NULL) : page_close(w, CELL);
    }
}

void read_slides(struct work *w)
{
    const char *part = office_main(w);
    char id[40], show[8];
    if (!part || !work_part(w, part)) fz_throw(w->ctx, FZ_ERROR_FORMAT, "no slides");
    const struct relation *slides = relations(w, part);
    struct xml x = xml_open(work_part(w, part));
    int number = 0;
    while (!page_full(w) && xml_next(&x)) {
        if (x.is != XML_START || !xml_is(&x, "sldId") || !xml_get(&x, "r:id", id, sizeof id)) continue;
        const struct relation *slide = relation(slides, id);
        if (!slide || slide->outside) continue;
        ++number;
        const fz_buffer *data = work_part(w, slide->target);
        struct xml head = xml_open(data);
        while (xml_next(&head) && !(head.is == XML_START && xml_is(&head, "sld"))) {}
        if (xml_get(&head, "show", show, sizeof show) && !strcmp(show, "0")) continue;
        page_open(w, SLIDE, "class=\"s\"");
        fz_append_printf(w->ctx, w->out, "<p class=\"n\">%d</p>", number);
        const struct relation *links = relations(w, slide->target);
        struct xml one = xml_open(data), two = one;
        slide_text(w, &one, links, true);
        slide_text(w, &two, links, false);
        page_close(w, SLIDE);
    }
    if (!number) fz_throw(w->ctx, FZ_ERROR_FORMAT, "no slides");
}
