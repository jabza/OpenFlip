// A file with tables while it's open. Only the one in view is read.
#pragma once
#include "read.h"

enum { STYLES = 4000 };
struct sheet { struct sheet *next; const char *name, *part; int64_t at; };
struct format { struct format *next; int id; const char *text; };
struct look { short format; bool bold; };
struct book {
    struct work w;
    void (*read)(fz_context *ctx, struct book *b, int number, struct table *t);
    struct sheet *sheets;
    int count, shown;
    struct table *table;
    struct format *formats;
    struct look styles[STYLES];
    int style_count;
    bool from_1904, comma, open;
    fz_buffer *data, *words;              // The file itself, if it isn't an archive. What cells say
    const unsigned short *old;            // Its letters, if they take one byte
    uint32_t *word_at;
    int word_count, word_room;
};
struct book *book_new(fz_context *ctx, fz_archive *parts, void (*read)(fz_context *ctx, struct book *b, int number, struct table *t));
void book_add(struct book *b, const char *name, const char *part, int64_t at);
const struct sheet *book_sheet(const struct book *b, int number);
void book_word(fz_context *ctx, struct book *b, const char *text, size_t size, bool last); // Until `last` they are one
const char *book_say(const struct book *b, long number);
void book_format(struct book *b, int id, const char *text);
const char *book_format_of(const struct book *b, int style);
void book_style(struct book *b, int format, bool bold);
void book_number(fz_context *ctx, struct book *b, struct table *t, int row, int column, double value, int style);
