// What the readers of other files share. Each of them turns a file into a page of
// HTML, which MuPDF lays out, or into a table. They run inside the confined program
// and throw MuPDF's errors, so nothing that they took stays behind.
#pragma once
#include <mupdf/fitz.h>
#include <stdbool.h>
#include <stdint.h>

// --- one file at work ---

enum { PAGE_MOST = 6 << 20 };             // Bytes of HTML. What comes after that is left out
struct work {
    fz_context *ctx;
    fz_archive *parts;                    // The file, if it's an archive inside
    fz_archive *pictures;                 // Where the page's pictures are, if that is another one
    fz_pool *pool;                        // Gone with the work
    struct loaded *loaded;
    fz_buffer *out;
    char open[64];                        // The marks that are open in the page, each a letter
    int deep;
};
void work_begin(struct work *w, fz_context *ctx, fz_archive *parts);
void work_end(struct work *w);            // Also after an error
void *work_new(struct work *w, size_t size); // Zeroed, in the pool, and in step for a double
// A part of the archive, which stays until the end or work_forget(). NULL if there is none.
fz_buffer *work_part(struct work *w, const char *name);
void work_forget(struct work *w);
// "../media/a.png" seen from "ppt/slides/slide1.xml". In the pool
char *work_path(struct work *w, const char *from, const char *to);

// --- writing the page ---

// Text is escaped, and what can't be shown is left out.
void page_text(struct work *w, const char *utf8, size_t size);
void page_rune(struct work *w, int rune);
void page_put(struct work *w, const char *html);
// A block: p, a heading from 1 to 3, a list's row, a table, its row or its cell. What is
// still open inside is closed with it, so that the page is sound whatever the file says.
enum block { PARAGRAPH = 'p', HEADING_1 = '1', HEADING_2, HEADING_3, TABLE = 't', ROW = 'r', CELL = 'c', SLIDE = 's', NOTE = 'n' };
bool page_open(struct work *w, enum block what, const char *attributes); // False if it's too deep
void page_close(struct work *w, enum block what);
bool page_inside(const struct work *w, enum block what);
bool page_full(const struct work *w);
void page_picture(struct work *w, const char *name, float width); // In points, or 0
// What a row of a list begins with: 1 for the first, in the way of the format
void list_mark(char *out, size_t size, const char *how, int number);

struct letters { bool bold, italic, under, struck, above, below, hidden; };
void page_letters(struct work *w, const struct letters *how, const char *utf8, size_t size);

// --- XML, one piece after the other ---

// Names are compared without what stands before the colon, unless the name asked for
// has one. An element without content also gets its end.
struct xml {
    const char *at, *end;
    enum { XML_START, XML_END, XML_TEXT } is;
    const char *name, *more;              // The name or the text, and the attributes
    size_t length, rest;
    bool plain, alone;                    // plain: no signs such as &amp; in the text
};
struct xml xml_open(const fz_buffer *from);
bool xml_next(struct xml *x);
bool xml_is(const struct xml *x, const char *name);
bool xml_get(const struct xml *x, const char *name, char *out, size_t size); // Empty if it isn't there
int xml_number(const struct xml *x, const char *name, int otherwise);
bool xml_on(const struct xml *x);         // w:b and its like: on, unless val says no
void xml_skip(struct xml *x);             // To the end of the element that has just begun
size_t xml_text(const struct xml *x, char *out, size_t size); // Without signs, as UTF-8

// --- tables ---

enum { CELL_RIGHT = 1, CELL_BOLD = 2 };
struct cell { int row, column; uint32_t text; uint8_t how; };
struct table {
    char name[64];
    int count, room, rows, columns;       // Rows are those that are shown
    bool head, cut;                       // The first row stays in view. More than fits
    struct cell *cells;
    fz_buffer *text;
    int *first, *at;                      // The first cell of each row, and where a row is
    float *left;                          // Where each column begins, and the last ends
};
enum { TABLE_CELLS = 300000, TABLE_COLUMNS = 1024 };
struct table *table_new(fz_context *ctx);
void table_drop(fz_context *ctx, struct table *t);
// False if no more fit. Width is in letters, or 0.
bool table_cell(fz_context *ctx, struct table *t, int row, int column, const char *text, size_t size, int how);
void table_done(fz_context *ctx, struct table *t);
fz_rect table_size(const struct table *t);
// Draws what is inside `part`. `to` takes the table there.
void table_draw(fz_context *ctx, const struct table *t, fz_device *device, fz_matrix to, fz_rect part);

// A number as its cell wants to see it, with a comma if that is how the phone writes it
void number_text(char *out, size_t size, double value, const char *format, bool from_1904, bool comma);
const char *number_format(int id);        // Those that every file knows, or NULL

// --- the readers ---

struct book;                              // Tables, one a page
void read_word(struct work *w);           // .docx
void read_slides(struct work *w);         // .pptx
void read_open_document(struct work *w);  // .odt and .odp
void read_rich_text(struct work *w, const fz_buffer *from);
void read_old_word(struct work *w);       // .doc
void read_old_slides(struct work *w);     // .ppt
const char *office_main(struct work *w);  // The part that is the document, or NULL

// Tables of one file. The names of all of them come first, each in its turn later.
struct book *book_office(fz_context *ctx, fz_archive *parts, bool comma);    // .xlsx
struct book *book_open_document(fz_context *ctx, fz_archive *parts);         // .ods
struct book *book_old(fz_context *ctx, fz_archive *parts, bool comma);       // .xls
struct book *book_lines(fz_context *ctx, const char *utf8, size_t size);     // .csv
int book_count(const struct book *b);
struct table *book_table(fz_context *ctx, struct book *b, int number);       // The book's own
void book_drop(fz_context *ctx, struct book *b);

// --- letters ---

// How a text is written. The language helps where the text doesn't tell.
enum charset { UTF8, UTF16_LE, UTF16_BE, OLD };
enum charset charset_of(const uint8_t *head, size_t size, bool *plain); // plain: it is a text at all
const unsigned short *charset_old(const char *language);
const unsigned short *charset_page(int number);      // 1250 and so on
fz_buffer *charset_read(fz_context *ctx, const uint8_t *from, size_t size, enum charset how, const unsigned short *old); // As UTF-8
// The lines of a contact (.vcf) or an appointment (.ics) that say something
fz_archive *tar_open(fz_context *ctx, fz_stream *file, int64_t size);
fz_buffer *card_read(fz_context *ctx, const fz_buffer *from);
