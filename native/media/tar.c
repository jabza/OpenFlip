// The files in a tar archive, with long names however they were written. MuPDF's own
// reader takes what belongs to a name for another file.
#include "read.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BLOCK = 512, NAME_MOST = 4096, FILES_MOST = 20000 };
struct entry { int64_t at, size; };
struct tar { fz_archive super; int count, room; struct entry *entries; char **names; };

static int64_t number(const uint8_t *from, int n)
{
    int64_t value = 0;
    if (*from == 0x80) {                  // Too large for octal digits
        for (int i = 1; i < n; ++i) if (value >> 40) return -1; else value = value << 8 | from[i];
        return value;
    }
    for (int i = 0; i < n; ++i) {
        if (from[i] >= '0' && from[i] <= '7') value = value << 3 | (from[i] - '0');
        else if (from[i] != ' ' || value) break;
    }
    return value;
}

// "25 path=folder/name\n" and others like it. Lengths are in decimal and count themselves.
static void read_path(const char *at, size_t size, char *name)
{
    for (const char *end = at + size; at < end;) {
        char *text;
        long n = strtol(at, &text, 10);
        if (n < 5 || n > end - at || text >= at + n || *text != ' ') return;
        if (!strncmp(++text, "path=", 5)) {
            size_t length = (size_t)(at + n - 1 - (text + 5));
            if (length >= NAME_MOST) return;
            memcpy(name, text + 5, length);
            name[length] = 0;
        }
        at += n;
    }
}

static void drop(fz_context *ctx, fz_archive *archive)
{
    struct tar *t = (struct tar *)archive;
    for (int i = 0; i < t->count; ++i) fz_free(ctx, t->names[i]);
    fz_free(ctx, t->names);
    fz_free(ctx, t->entries);
}

static int count(fz_context *ctx, fz_archive *archive) { (void)ctx; return ((struct tar *)archive)->count; }
static const char *name_of(fz_context *ctx, fz_archive *archive, int i)
{
    (void)ctx;
    struct tar *t = (struct tar *)archive;
    return i >= 0 && i < t->count ? t->names[i] : NULL;
}

static int find(const struct tar *t, const char *name)
{
    for (int i = 0; i < t->count; ++i) if (!strcmp(t->names[i], name)) return i;
    return -1;
}
static int has(fz_context *ctx, fz_archive *archive, const char *name) { (void)ctx; return find((struct tar *)archive, name) >= 0; }

static fz_stream *open_one(fz_context *ctx, fz_archive *archive, const char *name)
{
    struct tar *t = (struct tar *)archive;
    int i = find(t, name);
    return i < 0 ? NULL : fz_open_null_filter(ctx, t->super.file, (uint64_t)t->entries[i].size, t->entries[i].at);
}

static void add(fz_context *ctx, struct tar *t, const char *name, int64_t at, int64_t size)
{
    if (t->count == t->room) {
        int room = t->room ? t->room * 2 : 64;
        t->entries = fz_realloc_array(ctx, t->entries, (size_t)room, struct entry);
        t->names = fz_realloc_array(ctx, t->names, (size_t)room, char *);
        t->room = room;
    }
    t->names[t->count] = fz_strdup(ctx, name);
    t->entries[t->count++] = (struct entry){ at, size };
}

static void read_all(fz_context *ctx, struct tar *t, int64_t whole)
{
    uint8_t head[BLOCK];
    char longer[NAME_MOST] = "", given[101 + 156 + 1];
    for (int64_t at = 0; at + BLOCK <= whole && t->count < FILES_MOST;) {
        fz_seek(ctx, t->super.file, at, SEEK_SET);
        if (fz_read(ctx, t->super.file, head, BLOCK) < BLOCK || !*head) return; // The end is zeros
        int64_t size = number(head + 124, 12);
        char kind = (char)head[156];
        at += BLOCK;
        if (size < 0 || size > whole - at) return;
        if ((kind == 'L' || kind == 'x') && size < 1 << 16) { // The name of the next one
            static char text[(1 << 16) + 1];
            size_t n = fz_read(ctx, t->super.file, (uint8_t *)text, (size_t)size);
            text[n] = 0;
            if (kind == 'x') read_path(text, n, longer);
            else fz_strlcpy(longer, text, sizeof longer);
        } else if (kind != 'g') {
            bool parted = !memcmp(head + 257, "ustar\0", 6) && head[345];
            snprintf(given, sizeof given, "%.155s%s%.100s", parted ? (const char *)head + 345 : "", parted ? "/" : "", (const char *)head);
            if (!kind || kind == '0' || kind == '7') add(ctx, t, *longer ? longer : given, at, size);
            *longer = 0;
        }
        at += (size + BLOCK - 1) / BLOCK * BLOCK;
    }
}

fz_archive *tar_open(fz_context *ctx, fz_stream *file, int64_t size)
{
    struct tar *t = fz_new_derived_archive(ctx, file, struct tar);
    t->super.format = "tar";
    t->super.drop_archive = drop;
    t->super.count_entries = count;
    t->super.list_entry = name_of;
    t->super.has_entry = has;
    t->super.open_entry = open_one;
    fz_try(ctx) read_all(ctx, t, size);
    fz_catch(ctx) {
        fz_drop_archive(ctx, &t->super);
        fz_rethrow(ctx);
    }
    return &t->super;
}
