// OpenDocument texts and slides, as LibreOffice and others write them, as a page.
#include "read.h"
#include <stdio.h>
#include <string.h>

struct look { struct look *next; const char *name, *parent; int bold, italic, under, struck, place; char align; }; // -1 is as in the parent
struct rows { struct rows *next; const char *name; struct { char how[8], after[8]; bool counted; int start; } levels[10]; };
struct open { struct work *w; struct look *looks; struct rows *rows; };

static void read_looks(struct open *o, struct xml x)
{
    char text[120];
    struct look *l = NULL;
    struct rows *r = NULL;
    while (xml_next(&x)) {
        if (x.is == XML_TEXT) continue;
        if (x.is == XML_END) {
            if (xml_is(&x, "style")) l = NULL;
            if (xml_is(&x, "list-style")) r = NULL;
            if (xml_is(&x, "automatic-styles")) return;
            continue;
        }
        if (xml_is(&x, "style") && xml_get(&x, "style:name", text, sizeof text)) {
            l = fz_pool_alloc(o->w->ctx, o->w->pool, sizeof *l);
            *l = (struct look){ .next = o->looks, .name = fz_pool_strdup(o->w->ctx, o->w->pool, text), .bold = -1, .italic = -1, .under = -1, .struck = -1, .place = -2 };
            if (xml_get(&x, "parent-style-name", text, sizeof text)) l->parent = fz_pool_strdup(o->w->ctx, o->w->pool, text);
            o->looks = l;
        } else if (xml_is(&x, "list-style") && xml_get(&x, "style:name", text, sizeof text)) {
            r = fz_pool_alloc(o->w->ctx, o->w->pool, sizeof *r);
            memset(r, 0, sizeof *r);
            r->name = fz_pool_strdup(o->w->ctx, o->w->pool, text);
            r->next = o->rows;
            o->rows = r;
        } else if (l && xml_is(&x, "text-properties")) {
            if (xml_get(&x, "fo:font-weight", text, sizeof text)) l->bold = !strcmp(text, "bold") || (*text >= '6' && *text <= '9');
            if (xml_get(&x, "fo:font-style", text, sizeof text)) l->italic = strcmp(text, "normal") != 0;
            if (xml_get(&x, "text-underline-style", text, sizeof text)) l->under = strcmp(text, "none") != 0;
            if (xml_get(&x, "text-line-through-style", text, sizeof text)) l->struck = strcmp(text, "none") != 0;
            if (xml_get(&x, "text-position", text, sizeof text)) l->place = !strncmp(text, "super", 5) ? 1 : !strncmp(text, "sub", 3) || *text == '-' ? -1 : *text > '0' && *text <= '9';
        } else if (l && xml_is(&x, "paragraph-properties") && xml_get(&x, "text-align", text, sizeof text))
            l->align = !strcmp(text, "center") ? 'm' : !strcmp(text, "end") || !strcmp(text, "right") ? 'e' : 'a';
        else if (r && (xml_is(&x, "list-level-style-number") || xml_is(&x, "list-level-style-bullet"))) {
            int level = xml_number(&x, "level", 1);
            if (level < 1 || level > 10) continue;
            r->levels[level - 1].counted = xml_is(&x, "list-level-style-number");
            r->levels[level - 1].start = xml_number(&x, "start-value", 1);
            xml_get(&x, "num-format", r->levels[level - 1].how, sizeof r->levels[0].how);
            if (!*r->levels[level - 1].how && r->levels[level - 1].counted) strcpy(r->levels[level - 1].how, "none");
            xml_get(&x, "num-suffix", r->levels[level - 1].after, sizeof r->levels[0].after);
        }
    }
}

static struct look look_of(const struct open *o, const char *name)
{
    struct look all = { .bold = -1, .italic = -1, .under = -1, .struck = -1, .place = -2 };
    for (int deep = 0; name && *name && deep < 12; ++deep) {
        const struct look *l = o->looks;
        while (l && strcmp(l->name, name)) l = l->next;
        if (!l) break;
        if (all.bold < 0) all.bold = l->bold;
        if (all.italic < 0) all.italic = l->italic;
        if (all.under < 0) all.under = l->under;
        if (all.struck < 0) all.struck = l->struck;
        if (all.place < -1) all.place = l->place;
        if (!all.align) all.align = l->align;
        name = l->parent;
    }
    return all;
}

static void put_on(struct letters *how, const struct look *l)
{
    if (l->bold >= 0) how->bold = l->bold;
    if (l->italic >= 0) how->italic = l->italic;
    if (l->under >= 0) how->under = l->under;
    if (l->struck >= 0) how->struck = l->struck;
    if (l->place >= -1) how->above = l->place > 0, how->below = l->place == -1;
}

// A paragraph begins with its first word or picture, so an empty one leaves no gap.
struct paragraph { bool begun; enum block what; char how[16], mark[48]; };
static void begin(struct work *w, struct paragraph *p)
{
    if (p->begun) return;
    p->begun = true;
    page_open(w, p->what, p->how);
    if (*p->mark) page_text(w, p->mark, strlen(p->mark)), page_put(w, "&#8194;");
}

static float length_of(const char *text)
{
    float value = 0;
    char unit[4] = "";
    if (sscanf(text, "%f%3s", &value, unit) < 1 || !(value > 0 && value < 5000)) return 0;
    return !strcmp(unit, "cm") ? value * 28.35f : !strcmp(unit, "mm") ? value * 2.835f : !strcmp(unit, "in") ? value * 72 : value;
}

void read_open_document(struct work *w)
{
    enum { DEEP = 12 };
    struct open *o = fz_pool_alloc(w->ctx, w->pool, sizeof *o);
    *o = (struct open){ .w = w };
    fz_buffer *content = work_part(w, "content.xml");
    if (!content) fz_throw(w->ctx, FZ_ERROR_FORMAT, "no content");
    read_looks(o, xml_open(work_part(w, "styles.xml")));
    struct xml x = xml_open(content);
    read_looks(o, x);
    struct letters spans[DEEP] = {{0}};
    struct { const struct rows *rows; int at; bool waits; } lists[DEEP] = {{0}};
    struct paragraph paragraphs[DEEP], *p = NULL;
    int span = 0, list = 0, page = 0;
    bool title = false, body = false, note = false;
    float width = 0;
    char text[600];
    while (!page_full(w) && xml_next(&x)) {
        bool starts = x.is == XML_START;
        if (x.is == XML_TEXT) {
            // Line breaks in the file are only for those who read the file.
            bool blank = true;
            for (size_t i = 0; i < x.length; ++i) blank &= x.name[i] == ' ' || (x.name[i] >= '\t' && x.name[i] <= '\r');
            if (!p || (blank && !p->begun)) continue;
            begin(w, p);
            for (struct xml part = x; part.length;) {
                char some[4096];
                size_t n = part.length < sizeof some - 8 ? part.length : sizeof some - 8;
                for (size_t back = 0; n < part.length && back < 64 && back < n; ++back) if (part.name[n - back] == ' ' || part.name[n - back] == '&') { n -= back; break; }
                struct xml piece = part;
                piece.length = n;
                page_letters(w, &spans[span], some, xml_text(&piece, some, sizeof some));
                part.name += n;
                part.length -= n;
            }
            continue;
        }
        if (xml_is(&x, "body")) {
            body = starts;
            continue;
        }
        if (!body) continue;
        if (starts && (xml_is(&x, "tracked-changes") || xml_is(&x, "annotation") || xml_is(&x, "notes") || xml_is(&x, "forms") || xml_is(&x, "sequence-decls") ||
                       xml_is(&x, "title") || xml_is(&x, "desc") || xml_is(&x, "note-citation"))) xml_skip(&x);
        else if (xml_is(&x, "p") || xml_is(&x, "h")) {
            if (note) {                   // It stays in the line that it belongs to
                if (!starts) page_put(w, " ");
                continue;
            }
            if (!starts) {
                if (!p) continue;
                if (p->begun) page_close(w, p->what);
                p = p == paragraphs ? NULL : p - 1;
                span = 0;
                continue;
            }
            p = !p ? paragraphs : p < paragraphs + DEEP - 1 ? p + 1 : p;
            *p = (struct paragraph){ .what = PARAGRAPH };
            int heading = xml_is(&x, "h") ? xml_number(&x, "outline-level", 1) : title ? 2 : 0;
            xml_get(&x, "style-name", text, sizeof text);
            if (!strcmp(text, "Title")) heading = 1;
            struct look l = look_of(o, text);
            if (heading) p->what = (enum block)('0' + (heading < 1 ? 1 : heading > 3 ? 3 : heading));
            spans[span = 0] = (struct letters){0};
            if (!heading) put_on(spans, &l);
            if (list && lists[list - 1].waits) {
                const struct rows *r = lists[list - 1].rows;
                int level = list < 10 ? list - 1 : 9;
                if (r && r->levels[level].counted) {
                    list_mark(p->mark, sizeof p->mark - 8, r->levels[level].how, lists[list - 1].at);
                    strcat(p->mark, r->levels[level].after);
                } else strcpy(p->mark, "\xE2\x80\xA2");
                lists[list - 1].waits = false;
            }
            strcpy(p->how, "class=\"a\"");
            if (list && !heading) strcpy(p->how, "class=\"l1\""), p->how[8] = (char)('0' + (list > 4 ? 4 : list));
            else if (l.align) p->how[7] = l.align;
        } else if (xml_is(&x, "span")) {
            if (!starts) span -= span > 0;
            else if (span < DEEP - 1) {
                xml_get(&x, "style-name", text, sizeof text);
                struct look l = look_of(o, text);
                spans[span + 1] = spans[span];
                put_on(&spans[++span], &l);
            } else xml_skip(&x);
        } else if (starts && xml_is(&x, "s") && p) {
            int count = xml_number(&x, "c", 1);
            page_put(w, count > 3 ? "&#8195;" : " ");
        } else if (starts && xml_is(&x, "tab") && p && p->begun) page_put(w, "&#8195;");
        else if (starts && xml_is(&x, "line-break") && p && p->begun) page_put(w, "<br/>");
        else if (xml_is(&x, "list")) {
            if (!starts) {
                list -= list > 0;
                continue;
            }
            if (list == DEEP) {
                xml_skip(&x);
                continue;
            }
            const struct rows *r = NULL;
            if (xml_get(&x, "style-name", text, sizeof text)) for (r = o->rows; r && strcmp(r->name, text); r = r->next) {}
            if (!r && list) r = lists[list - 1].rows;
            char on[8] = "";
            bool goes_on = (xml_get(&x, "continue-numbering", on, sizeof on) && *on == 't') || xml_get(&x, "continue-list", on, sizeof on);
            int start = r && list < 10 ? r->levels[list].start - 1 : 0;
            lists[list].at = goes_on ? lists[list].at : start;
            lists[list].rows = r;
            lists[list++].waits = false;
        } else if (starts && xml_is(&x, "list-item") && list) ++lists[list - 1].at, lists[list - 1].waits = true;
        else if (xml_is(&x, "table") && starts) page_open(w, TABLE, "class=\"g\"");
        else if (xml_is(&x, "table")) page_close(w, TABLE);
        else if (xml_is(&x, "table-row")) starts ? (void)page_open(w, ROW, NULL) : page_close(w, ROW);
        else if (xml_is(&x, "table-cell")) {
            int across = starts ? xml_number(&x, "number-columns-spanned", 1) : 1;
            snprintf(text, sizeof text, "colspan=\"%d\"", across > 1 && across < 100 ? across : 1);
            if (starts) page_open(w, CELL, text);
            else page_close(w, CELL);
        } else if (xml_is(&x, "frame")) {
            title = starts && xml_get(&x, "presentation:class", text, sizeof text) && !strcmp(text, "title");
            width = starts && xml_get(&x, "svg:width", text, sizeof text) ? length_of(text) : 0;
            if (page) width = 0;          // A slide is much wider than this screen
        } else if (starts && xml_is(&x, "image")) {
            const char *dot = xml_get(&x, "href", text, sizeof text) ? strrchr(text, '.') : NULL;
            // A chart or a drawing for Windows has a picture in another way after it.
            if (!dot || !fz_strcasecmp(dot, ".svm") || !fz_strcasecmp(dot, ".emf") || !fz_strcasecmp(dot, ".wmf") || !fz_has_archive_entry(w->ctx, w->parts, fz_cleanname(text))) continue;
            if (p) begin(w, p);
            else page_open(w, PARAGRAPH, "class=\"m\"");
            page_picture(w, text, width);
            if (!p) page_close(w, PARAGRAPH);
        } else if (xml_is(&x, "page") && starts) {
            page_open(w, SLIDE, "class=\"s\"");
            fz_append_printf(w->ctx, w->out, "<p class=\"n\">%d</p>", ++page);
        } else if (xml_is(&x, "page")) page_close(w, SLIDE);
        else if (xml_is(&x, "note-body") && p) {
            begin(w, p);
            note = starts;
            page_put(w, starts ? " (" : ")");
        }
    }
}
