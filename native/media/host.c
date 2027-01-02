// openflip-media: reads and draws files for Files and whoever opens an
// attachment. A file from a stranger is the easiest way into a phone, so all of that
// happens here. This program starts when a tool needs it and ends with it.
// It gets open files over a socket, knows no names, and after its start the kernel
// lets it do little more than read, calculate and answer. See docs/media.md.
#define _GNU_SOURCE
#include "bytes.h"
#include "check.h"
#include "chip.h"
#include "code.h"
#include "film.h"
#include "link.h"
#include "media.h"
#include <errno.h>
#include <limits.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <malloc.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
#include <webp/decode.h>
#include <webp/demux.h>

enum {
    LINE = STDIN_FILENO,          // systemd hands over the connection here
    MEMORY_MOST = 96 << 20,       // for all that MuPDF takes
    MEMORY_KEPT = 24 << 20,       // of which fonts and pictures may stay for the next page
    ALL_MOST = 128 << 20,         // with what FFmpeg takes, which doesn't count
    STACK = 1 << 20,              // of its threads
    FILE_MOST = 32 << 20,         // of one that is read as a whole. A PDF, a book or an archive isn't
    PIECE = 12000,                // of a text, for one page
    SIDE_MOST = 30000,
    WEBP_MOST = 2048              // A larger one is made smaller while it's read
};

static uint8_t *shared;
static fz_context *ctx;
static fz_cookie cookie;

static int file = -1;
static int64_t file_size;
static enum media_result state = MEDIA_BROKEN; // Of the file as a whole. OK once it's open
static enum media_form form;
static fz_buffer *unpacked;       // What it became, if it isn't read as it is
static fz_image *picture;
static bool drawn;                // A picture of lines, which gets no steps when it grows
static fz_document *document;
static bool locked;
static int letters_zoom;          // How large the letters of a book are now
static struct book *book;
static struct film_facts film;
static fz_archive *parts;
static enum charset charset;
static const unsigned short *old_letters;
// The page that was looked at last, so that scrolling doesn't read it again
static fz_display_list *page_list;
static int page_number = -1;
static fz_rect page_part;         // without its white margins

// --- memory ---

static size_t taken;
static bool refused;              // Since the last question

static bool room(size_t more)
{
    if (more <= MEMORY_MOST && taken <= MEMORY_MOST - more) return true;
    return !(refused = true);
}

static void *take(void *user, size_t size)
{
    (void)user;
    void *p = room(size) ? malloc(size) : NULL;
    if (p) taken += malloc_usable_size(p);
    return p;
}

static void give(void *user, void *p)
{
    (void)user;
    if (p) taken -= malloc_usable_size(p);
    free(p);
}

static void *resize(void *user, void *p, size_t size)
{
    size_t old = p ? malloc_usable_size(p) : 0;
    if (!size) {
        give(user, p);
        return NULL;
    }
    if (size > old && !room(size - old)) return NULL;
    void *fresh = realloc(p, size);
    if (fresh) taken += malloc_usable_size(fresh) - old;
    return fresh;
}

// --- the file ---

struct source { int64_t at; uint8_t data[16384]; };

static int source_next(fz_context *c, fz_stream *stream, size_t most)
{
    (void)most;
    struct source *s = stream->state;
    ssize_t n = pread(file, s->data, sizeof s->data, s->at);
    if (n < 0) fz_throw(c, FZ_ERROR_SYSTEM, "read");
    stream->rp = stream->wp = s->data;
    if (!n) return EOF;
    s->at += n;
    stream->pos += n;
    stream->wp += n;
    return *stream->rp++;
}

static void source_seek(fz_context *c, fz_stream *stream, int64_t to, int whence)
{
    (void)c;
    struct source *s = stream->state;
    if (whence == SEEK_END) to += file_size;
    s->at = stream->pos = to < 0 ? 0 : to;
    stream->rp = stream->wp = s->data;
}

static void source_drop(fz_context *c, void *state) { fz_free(c, state); }

static fz_stream *source_open(void)
{
    if (unpacked) return fz_open_buffer(ctx, unpacked);
    fz_stream *stream = fz_new_stream(ctx, fz_malloc_struct(ctx, struct source), source_next, source_drop);
    stream->seek = source_seek;
    return stream;
}

static int64_t size_of(void) { return unpacked ? (int64_t)unpacked->len : file_size; }

static size_t read_at(void *to, size_t size, int64_t from)
{
    size_t used = 0;
    if (unpacked) {
        struct bytes some = part((struct bytes){ unpacked->data, unpacked->len }, (size_t)from, size);
        if (some.size) memcpy(to, some.at, some.size);
        return some.size;
    }
    for (ssize_t n; used < size && (n = pread(file, (uint8_t *)to + used, size - used, from + (int64_t)used)) > 0;) used += (size_t)n;
    return used;
}

static fz_buffer *read_part(int64_t from, size_t size)
{
    fz_buffer *buffer = fz_new_buffer(ctx, size);
    buffer->len = read_at(buffer->data, size, from);
    return buffer;
}

static fz_buffer *read_whole(void)
{
    if (size_of() > FILE_MOST) {
        refused = true;
        fz_throw(ctx, FZ_ERROR_LIMIT, "file");
    }
    return unpacked ? fz_keep_buffer(ctx, unpacked) : read_part(0, (size_t)size_of());
}

static void forget_page(void)
{
    fz_drop_display_list(ctx, page_list);
    page_list = NULL;
    page_number = -1;
}

static void forget(void)
{
    forget_page();
    fz_drop_image(ctx, picture);
    fz_drop_document(ctx, document);
    book_drop(ctx, book);
    fz_drop_archive(ctx, parts);
    fz_drop_buffer(ctx, unpacked);
    film_close();
    film = (struct film_facts){0};
    picture = NULL;
    document = NULL;
    book = NULL;
    parts = NULL;
    unpacked = NULL;
    state = MEDIA_BROKEN;
    locked = drawn = false;
    fz_empty_store(ctx);
}

static bool too_large(int64_t w, int64_t h) { return w < 1 || h < 1 || w > SIDE_MOST || h > SIDE_MOST; }

// A WebP moves or stands still. Of one that moves it's the first picture.
static fz_image *read_webp(fz_buffer *from)
{
    WebPData data = { from->data, from->len };
    WebPDecoderConfig to;
    WebPIterator first = {0};
    WebPDemuxer *parts = NULL;
    fz_pixmap *pixels = NULL;
    fz_image *image = NULL;
    if (!WebPInitDecoderConfig(&to) || WebPGetFeatures(data.bytes, data.size, &to.input) != VP8_STATUS_OK)
        fz_throw(ctx, FZ_ERROR_FORMAT, "webp");
    fz_var(parts);
    fz_var(pixels);
    fz_var(image);
    fz_try(ctx) {
        if (to.input.has_animation) {
            if (!(parts = WebPDemux(&data)) || !WebPDemuxGetFrame(parts, 1, &first) ||
                WebPGetFeatures(first.fragment.bytes, first.fragment.size, &to.input) != VP8_STATUS_OK)
                fz_throw(ctx, FZ_ERROR_FORMAT, "webp");
            data = first.fragment;
        }
        int w = to.input.width, h = to.input.height, most = w > h ? w : h;
        if (most > WEBP_MOST) {
            w = w * WEBP_MOST / most > 0 ? w * WEBP_MOST / most : 1;
            h = h * WEBP_MOST / most > 0 ? h * WEBP_MOST / most : 1;
            to.options.use_scaling = 1;
            to.options.scaled_width = w;
            to.options.scaled_height = h;
        }
        pixels = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, NULL, to.input.has_alpha);
        to.output.colorspace = to.input.has_alpha ? MODE_rgbA : MODE_RGB;
        to.output.is_external_memory = 1;
        to.output.u.RGBA = (WebPRGBABuffer){ pixels->samples, (int)pixels->stride, (size_t)pixels->stride * (size_t)h };
        if (WebPDecode(data.bytes, data.size, &to) != VP8_STATUS_OK) fz_throw(ctx, FZ_ERROR_FORMAT, "webp");
        image = fz_new_image_from_pixmap(ctx, pixels, NULL);
    }
    fz_always(ctx) {
        WebPDemuxReleaseIterator(&first);
        WebPDemuxDelete(parts);
        fz_drop_pixmap(ctx, pixels);
    }
    fz_catch(ctx) fz_rethrow(ctx);
    return image;
}

// What phones keep as one frame of a film
static bool is_still(const uint8_t *p, size_t n)
{
    static const char brands[][5] = { "heic", "heix", "heim", "heis", "hevc", "mif1" };
    for (size_t i = 0; n > 12 && i < sizeof brands / sizeof *brands; ++i) if (!memcmp(p + 4, "ftyp", 4) && !memcmp(p + 8, brands[i], 4)) return true;
    return false;
}

static fz_image *read_still(void)
{
    int w, h;
    uint8_t *bytes = still_read(file, file_size, WEBP_MOST, &cookie.abort, &w, &h);
    fz_pixmap *pixels = NULL;
    fz_image *image = NULL;
    if (!bytes) fz_throw(ctx, FZ_ERROR_FORMAT, "still");
    taken += malloc_usable_size(bytes);   // From now on it's MuPDF's, as if it had asked for it
    fz_var(bytes);
    fz_var(pixels);
    fz_try(ctx) {
        pixels = fz_new_pixmap_with_data(ctx, fz_device_rgb(ctx), w, h, NULL, 0, w * 3, bytes);
        pixels->flags |= FZ_PIXMAP_FLAG_FREE_SAMPLES;
        bytes = NULL;
        image = fz_new_image_from_pixmap(ctx, pixels, NULL);
    }
    fz_always(ctx) {
        fz_drop_pixmap(ctx, pixels);
        fz_free(ctx, bytes);
    }
    fz_catch(ctx) fz_rethrow(ctx);
    return image;
}

static fz_image *read_picture(fz_buffer *from)
{
    bool webp = from->len > 12 && !memcmp(from->data, "RIFF", 4) && !memcmp(from->data + 8, "WEBP", 4);
    fz_image *image = webp ? read_webp(from) : fz_new_image_from_buffer(ctx, from);
    if (!too_large(image->w, image->h)) return image;
    fz_drop_image(ctx, image);
    refused = true;
    fz_throw(ctx, FZ_ERROR_LIMIT, "size");
}

// --- what it is ---

// A page for this screen, in letters that can be read on it
static const char looks[] =
    "@page{margin:6px 10px}body{margin:0;font-family:sans-serif;line-height:1.3}"
    "p{margin:0.45em 0}h1{font-size:1.45em;margin:0.5em 0 0.35em;line-height:1.15}h2{font-size:1.25em;margin:0.6em 0 0.3em;line-height:1.15}"
    "h3{font-size:1.1em;margin:0.6em 0 0.3em}ul,ol{margin:0.45em 0;padding-left:1.5em}blockquote{margin:0.45em 1em}FictionBook{margin:0}"
    "section>title{page-break-before:auto}section+section>title{page-break-before:always}"
    ".l1{margin-left:0.5em}.l2{margin-left:1.6em}.l3{margin-left:2.7em}.l4{margin-left:3.8em}.l1,.l2,.l3,.l4{margin-top:0.2em;margin-bottom:0.2em}"
    ".m{text-align:center}.e{text-align:right}"
    ".g{border-spacing:0;border-top:1px solid #999;border-left:1px solid #999;margin:0.45em 0}"
    ".g td{border-right:1px solid #999;border-bottom:1px solid #999;padding:2px 4px}.g p{margin:0}"
    ".s+.s{page-break-before:always}.n{text-align:right;color:#888;font-size:0.8em;margin:0}.f{font-size:0.85em}";
// Pages from the web are made for wider screens, and books bring their own margins.
static const char narrow[] =
    "html,body,div,section,article,main,header,footer,nav,table,tbody,tr,td,th,form,center{width:auto!important;float:none!important;position:static!important}"
    "html,body{margin:0!important;padding:0!important}td,th{padding:2px!important}";

static void set_looks(const char *more)
{
    char css[sizeof looks + sizeof narrow];
    snprintf(css, sizeof css, "%s%s", looks, more);
    fz_style_document(ctx, document, 1, css);
    form = MEDIA_AS_BOOK;
    letters_zoom = 0;
}

static void open_with(const char *type, fz_archive *beside)
{
    fz_stream *stream = source_open();
    fz_try(ctx) document = fz_open_document_with_stream_and_dir(ctx, type, stream, beside);
    fz_always(ctx) fz_drop_stream(ctx, stream);
    fz_catch(ctx) fz_rethrow(ctx);
    form = MEDIA_AS_PAGES;
}

// From one of our own readers
static void open_written(void (*read)(struct work *w), fz_archive *from)
{
    struct work w = {0};
    fz_buffer *whole = NULL;
    fz_var(whole);
    fz_try(ctx) {
        work_begin(&w, ctx, from);
        page_put(&w, "<html><body>");
        if (read) read(&w);
        else whole = read_whole(), read_rich_text(&w, whole);
        while (w.deep) page_close(&w, (enum block)w.open[w.deep - 1]);
        page_put(&w, "</body></html>");
        fz_drop_buffer(ctx, unpacked);
        unpacked = fz_keep_buffer(ctx, w.out);
        open_with("application/xhtml+xml", w.pictures ? w.pictures : from);
        set_looks("");
    }
    fz_always(ctx) {
        work_end(&w);
        fz_drop_buffer(ctx, whole);
    }
    fz_catch(ctx) fz_rethrow(ctx);
}

static bool begins_with(fz_archive *from, const char *name, const char *text)
{
    fz_buffer *data = fz_try_read_archive_entry(ctx, from, name);
    bool found = data && data->len >= strlen(text) && !memcmp(data->data, text, strlen(text));
    fz_drop_buffer(ctx, data);
    return found;
}

// The first element in the part that an Office file says is its main one
static void office_root(fz_archive *from, char *out, size_t size)
{
    struct work w = {0};
    *out = 0;
    fz_try(ctx) {
        work_begin(&w, ctx, from);
        const char *main = office_main(&w);
        struct xml x = xml_open(main ? work_part(&w, main) : NULL);
        while (!*out && xml_next(&x)) if (x.is == XML_START) snprintf(out, size, "%.*s", (int)(x.length < size ? x.length : size - 1), x.name);
    }
    fz_always(ctx) work_end(&w);
    fz_catch(ctx) fz_rethrow(ctx);
}

static void open_zip(const struct media_ask *q)
{
    static const char open[] = "application/vnd.oasis.opendocument.";
    char root[24];
    fz_stream *stream = source_open();
    fz_try(ctx) parts = fz_open_zip_archive_with_stream(ctx, stream);
    fz_always(ctx) fz_drop_stream(ctx, stream);
    fz_catch(ctx) fz_rethrow(ctx);
    if (fz_has_archive_entry(ctx, parts, "META-INF/container.xml") && !fz_has_archive_entry(ctx, parts, "content.xml")) {
        open_with("application/epub+zip", NULL);
        set_looks(narrow);
    } else if (fz_has_archive_entry(ctx, parts, "[Content_Types].xml") && fz_has_archive_entry(ctx, parts, "_rels/.rels")) {
        office_root(parts, root, sizeof root);
        if (!strcmp(root, "document")) open_written(read_word, parts);
        else if (!strcmp(root, "presentation")) open_written(read_slides, parts);
        else if (!strcmp(root, "workbook")) book = book_office(ctx, parts, q->comma), form = MEDIA_AS_TABLE;
        else if (fz_has_archive_entry(ctx, parts, "FixedDocSeq.fdseq") || fz_has_archive_entry(ctx, parts, "FixedDocumentSequence.fdseq")) open_with("application/vnd.ms-xpsdocument", NULL);
        else form = MEDIA_AS_LIST;        // One for another program, such as .xlsb
    } else if (begins_with(parts, "mimetype", open) && fz_has_archive_entry(ctx, parts, "content.xml")) {
        char type[60];
        snprintf(type, sizeof type, "%sspreadsheet", open);
        if (begins_with(parts, "mimetype", type)) book = book_open_document(ctx, parts), form = MEDIA_AS_TABLE;
        else open_written(read_open_document, parts);
    } else if (q->hint == MEDIA_COMIC) open_with("application/vnd.comicbook+zip", NULL);
    else form = MEDIA_AS_LIST;
}

static bool open_old(const struct media_ask *q)
{
    fz_stream *stream = source_open();
    fz_try(ctx) parts = fz_open_cfb_archive_with_stream(ctx, stream);
    fz_always(ctx) fz_drop_stream(ctx, stream);
    fz_catch(ctx) fz_rethrow(ctx);
    if (fz_has_archive_entry(ctx, parts, "WordDocument")) open_written(read_old_word, parts);
    else if (fz_has_archive_entry(ctx, parts, "PowerPoint Document")) open_written(read_old_slides, parts);
    else if (fz_has_archive_entry(ctx, parts, "Workbook") || fz_has_archive_entry(ctx, parts, "Book")) book = book_old(ctx, parts, q->comma), form = MEDIA_AS_TABLE;
    else return false;
    return true;
}

static const char *find(const uint8_t *in, size_t size, const char *what)
{
    size_t n = strlen(what);
    for (size_t i = 0; i + n <= size; ++i) if (!fz_strncasecmp((const char *)in + i, what, n)) return (const char *)in + i;
    return NULL;
}

// What the head of a page says about its letters goes before a guess.
static const unsigned short *letters_said(const uint8_t *head, size_t size)
{
    const char *said = find(head, size, "windows-125"), *end = (const char *)head + size;
    if (!said) said = find(head, size, "cp125");
    if (said && (said = memchr(said, '1', (size_t)(end - said))) && end - said >= 4) return charset_page(1250 + (said[3] >= '0' && said[3] <= '8' ? said[3] - '0' : 2));
    return find(head, size, "iso-8859-2") ? charset_page(1250) : find(head, size, "koi8-") ? charset_page(20866) : NULL;
}

static void open_text(const struct media_ask *q, const uint8_t *head, size_t n)
{
    const unsigned short *said = letters_said(head, n);
    old_letters = said ? said : charset_old(q->language);
    bool page = q->hint != MEDIA_PLAIN && (q->hint == MEDIA_WEB || find(head, n, "<!doctype html") || find(head, n, "<html")), story = find(head, n, "<FictionBook");
    bool drawing = q->hint != MEDIA_PLAIN && !page && find(head, n, "<svg");
    form = MEDIA_AS_TEXT;
    if (!page && !story && !drawing && q->hint != MEDIA_LINES && q->hint != MEDIA_MARKDOWN && q->hint != MEDIA_CARD) return;
    fz_buffer *whole = read_whole(), *text = NULL;
    fz_var(text);
    fz_try(ctx) {
        // The end may have letters that the beginning hasn't.
        enum charset all = charset_of(whole->data, whole->len, &(bool){false});
        text = charset_read(ctx, whole->data, whole->len, all, old_letters);
        if (q->hint == MEDIA_LINES && !page && !story && !drawing) book = book_lines(ctx, (const char *)text->data, text->len), form = MEDIA_AS_TABLE;
        else if (q->hint == MEDIA_CARD) {
            unpacked = card_read(ctx, text);
            charset = UTF8;
        } else if (drawing) {
            fz_terminate_buffer(ctx, text);
            picture = fz_new_image_from_svg(ctx, text, NULL, NULL);
            form = MEDIA_AS_PICTURE;
            drawn = true;
        } else {
            // MuPDF's Markdown leaves out the last byte, and an empty text has none.
            fz_append_byte(ctx, text, '\n');
            fz_drop_buffer(ctx, unpacked);
            unpacked = fz_keep_buffer(ctx, text);
            open_with(story ? "application/x-fictionbook" : page ? "text/html" : "text/markdown", NULL);
            set_looks(page ? narrow : "");
        }
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, text);
        fz_drop_buffer(ctx, whole);
    }
    fz_catch(ctx) fz_rethrow(ctx);
}

static void unpack(void)
{
    fz_stream *from = source_open(), *out = NULL;
    fz_buffer *all = NULL;
    fz_var(out);
    fz_var(all);
    fz_try(ctx) {
        out = fz_open_flated(ctx, from, 15 + 16);
        all = fz_read_all(ctx, out, 65536);
    }
    fz_always(ctx) {
        fz_drop_stream(ctx, out);
        fz_drop_stream(ctx, from);
    }
    fz_catch(ctx) fz_rethrow(ctx);
    unpacked = all;
}

static void open_picture(void)
{
    fz_buffer *whole = read_whole();
    fz_try(ctx) picture = read_picture(whole);
    fz_always(ctx) fz_drop_buffer(ctx, whole);
    fz_catch(ctx) fz_rethrow(ctx);
    form = MEDIA_AS_PICTURE;
}

static bool is_picture(const uint8_t *p, size_t n, bool plain)
{
    static const struct { const char *begins; uint8_t size; bool words; } known[] = {
        {"\xFF\xD8", 2, false}, {"\x89PNG", 4, false}, {"GIF8", 4, false}, {"II*\0", 4, false}, {"MM\0*", 4, false}, {"BM", 2, true},
        {"P4", 2, true}, {"P5", 2, true}, {"P6", 2, true}, {"8BPS", 4, false}, {"\xFF\x4F\xFF", 3, false}, {"\0\0\0\x0CjP", 6, false}, {"II\xBC", 3, false}
    };
    for (size_t i = 0; i < sizeof known / sizeof *known; ++i)
        if (n > 12 && !memcmp(p, known[i].begins, known[i].size) && !(known[i].words && plain)) return true;
    return n > 12 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WEBP", 4);
}

static bool open_film(void)
{
    if (!film_open(file, file_size, &cookie.abort, &film)) return false;
    form = film.sight ? MEDIA_AS_FILM : MEDIA_AS_SOUND;
    fz_buffer *cover = NULL;
    fz_var(cover);
    fz_try(ctx) {
        if (!film.sight && film.cover_size) picture = read_picture(cover = fz_new_buffer_from_copied_data(ctx, film.cover, film.cover_size));
    }
    fz_always(ctx) fz_drop_buffer(ctx, cover);
    fz_catch(ctx) fz_ignore_error(ctx); // Then it has none
    return true;
}

// What it is decides its beginning. A name only tells texts apart. False if it's of a
// kind that isn't known here.
static bool open_file(const struct media_ask *q)
{
    uint8_t head[4096];
    bool plain;
    size_t n = read_at(head, sizeof head, 0);
    if (n > 18 && head[0] == 0x1F && head[1] == 0x8B) {
        unpack();
        n = read_at(head, sizeof head, 0);
    }
    charset = charset_of(head, n, &plain);
    if (n > 4 && memmem(head, n < 1024 ? n : 1024, "%PDF-", 5)) {
        open_with("application/pdf", NULL);
        locked = fz_needs_password(ctx, document);
    } else if (is_picture(head, n, plain)) open_picture();
    else if (n > 4 && (!memcmp(head, "PK\3\4", 4) || !memcmp(head, "PK\5\6", 4))) open_zip(q);
    else if (n > 512 && !memcmp(head, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8)) return open_old(q);
    else if (n > 5 && !memcmp(head, "{\\rtf", 5)) open_written(NULL, NULL);
    else if (n > 68 && (!memcmp(head + 60, "BOOKMOBI", 8) || !memcmp(head + 60, "TEXtREAd", 8))) {
        open_with("application/x-mobipocket-ebook", NULL);
        set_looks(narrow);
    } else if (n > 262 && !memcmp(head + 257, "ustar", 5)) {
        fz_stream *stream = source_open();
        fz_try(ctx) parts = tar_open(ctx, stream, size_of());
        fz_always(ctx) fz_drop_stream(ctx, stream);
        fz_catch(ctx) fz_rethrow(ctx);
        form = MEDIA_AS_LIST;
    } else if (plain || !n) open_text(q, head, n);
    else if (unpacked) return false;
    else if (is_still(head, n)) {
        picture = read_still();
        form = MEDIA_AS_PICTURE;
    } else return open_film();
    return true;
}

// --- drawing ---

static void upright(const fz_image *image, int *w, int *h)
{
    bool lies = image->orientation && !(image->orientation & 1);
    *w = lies ? image->h : image->w;
    *h = lies ? image->w : image->h;
}

// 65,536 colours show steps in a sky. A fine pattern hides them, and leaves what
// is black or white as it is.
static void to_screen(const fz_pixmap *from, uint16_t *out)
{
    static const uint8_t pattern[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
    for (int y = 0; y < from->h; ++y) {
        const uint8_t *p = from->samples + y * from->stride;
        for (int x = 0; x < from->w; ++x, p += from->n) {
            unsigned add = pattern[y & 3][x & 3];
            unsigned r = (p[0] * 31u * 16 + add * 255) / (255 * 16), g = (p[1] * 63u * 16 + add * 255) / (255 * 16),
                     b = (p[2] * 31u * 16 + add * 255) / (255 * 16);
            *out++ = (uint16_t)(r << 11 | g << 5 | b);
        }
    }
}

// Draws part of what is w by h pixels large in all. `to` takes a page or a unit
// square there.
static void draw_part(const fz_irect part, fz_matrix to, fz_image *image, const struct table *table, uint16_t *out)
{
    fz_pixmap *pixels = fz_new_pixmap_with_bbox(ctx, fz_device_rgb(ctx), part, NULL, 0);
    fz_device *device = NULL;
    fz_var(device);
    fz_try(ctx) {
        fz_clear_pixmap_with_value(ctx, pixels, 255);
        device = fz_new_draw_device(ctx, fz_identity, pixels);
        if (image) fz_fill_image(ctx, device, image, fz_concat(fz_image_orientation_matrix(ctx, image), to), 1, fz_default_color_params);
        else if (table) table_draw(ctx, table, device, to, fz_transform_rect(fz_rect_from_irect(part), fz_invert_matrix(to)));
        else fz_run_display_list(ctx, page_list, device, to, fz_rect_from_irect(part), &cookie);
        fz_close_device(ctx, device);
        if (!cookie.abort) to_screen(pixels, out);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, device);
        fz_drop_pixmap(ctx, pixels);
    }
    fz_catch(ctx) fz_rethrow(ctx);
}

// The margins of a page are a quarter of this screen. Cut what is white, but not so
// much that a page with few words gets larger letters than the one before.
static fz_rect content(fz_rect all)
{
    fz_rect ink = fz_empty_rect;
    fz_device *device = fz_new_bbox_device(ctx, &ink);
    fz_try(ctx) {
        fz_run_display_list(ctx, page_list, device, fz_identity, fz_infinite_rect, &cookie);
        fz_close_device(ctx, device);
    }
    fz_always(ctx) fz_drop_device(ctx, device);
    fz_catch(ctx) fz_rethrow(ctx);
    ink = fz_intersect_rect(ink, all);
    if (fz_is_empty_rect(ink)) return all;
    float w = all.x1 - all.x0, h = all.y1 - all.y0, side = w * 0.015f, most = w * 0.14f;
    fz_rect r;
    r.x0 = all.x0 + fz_clamp(ink.x0 - side - all.x0, 0, most);
    r.x1 = all.x1 - fz_clamp(all.x1 - ink.x1 - side, 0, most);
    r.y0 = all.y0 + fz_clamp(ink.y0 - side - all.y0, 0, h);
    r.y1 = all.y1 - fz_clamp(all.y1 - ink.y1 - side, 0, h);
    return r;
}

static void read_page(int number)
{
    if (number == page_number) return;
    forget_page();
    fz_page *page = fz_load_page(ctx, document, number);
    fz_device *device = NULL;
    fz_var(device);
    fz_try(ctx) {
        fz_rect all = fz_bound_page(ctx, page);
        if (!(all.x1 - all.x0 >= 1 && all.y1 - all.y0 >= 1 && all.x1 - all.x0 < 20000 && all.y1 - all.y0 < 20000))
            fz_throw(ctx, FZ_ERROR_FORMAT, "page size");
        page_list = fz_new_display_list(ctx, all);
        device = fz_new_list_device(ctx, page_list);
        fz_run_page(ctx, page, device, fz_identity, &cookie);
        fz_close_device(ctx, device);
        page_part = form == MEDIA_AS_PAGES ? content(all) : all;
        page_number = number;
    }
    fz_always(ctx) {
        fz_drop_device(ctx, device);
        fz_drop_page(ctx, page);
        if (cookie.abort) forget_page(); // It's only half of one
    }
    fz_catch(ctx) {
        forget_page();
        fz_rethrow(ctx);
    }
}

static int clamp(int value, int low, int high) { return value > high ? high : value < low ? low : value; }

// A book gets its pages from the size of the screen and of its letters. With other
// letters the same words are on another page.
static int set_letters(const struct media_ask *q)
{
    static const float sizes[5] = { 15, 15, 20, 20, 27 };
    int zoom = q->zoom > 4 ? 4 : q->zoom, page = q->page;
    if (form != MEDIA_AS_BOOK || zoom == letters_zoom) return page;
    fz_bookmark mark = 0;
    if (letters_zoom) mark = fz_make_bookmark(ctx, document, fz_location_from_page_number(ctx, document, page));
    forget_page();
    fz_layout_document(ctx, document, (float)q->w, (float)q->h, sizes[zoom]);
    if (letters_zoom) page = fz_page_number_from_location(ctx, document, fz_lookup_bookmark(ctx, document, mark));
    letters_zoom = zoom;
    return page < 0 ? 0 : page;
}

static void look(const struct media_ask *q, uint16_t *out, struct media_answer *a)
{
    struct table *table = NULL;
    fz_rect box;
    bool turned = q->turn & 1, is_image = picture;
    if (is_image) {
        int w, h;
        upright(picture, &w, &h);
        box = fz_make_rect(0, 0, (float)w, (float)h);
    } else if (form == MEDIA_AS_TABLE) {
        table = book_table(ctx, book, q->page);
        fz_strlcpy(a->title, table->name, sizeof a->title);
        box = table_size(table);
    } else {
        read_page(a->page);
        if (cookie.abort) return;
        box = page_part;
    }
    float w = box.x1 - box.x0, h = box.y1 - box.y0, across = turned ? h : w, down = turned ? w : h;
    // A picture fits as a whole, and a small one stays as it is. A page is as wide as
    // the screen. A table is as wide as it is.
    float fit = (float)q->w / across;
    if (is_image) {
        if ((float)q->h / down < fit) fit = (float)q->h / down;
        if (fit > 1 && !drawn) fit = 1;
    }
    float scale = form == MEDIA_AS_BOOK ? fit : (table ? 1 : fit) * (float)q->zoom;
    // All of a long table can be reached. What is asked for is never more than the screen.
    int most = table ? INT_MAX / 2 : SIDE_MOST;
    if (!table && (across * scale > SIDE_MOST || down * scale > SIDE_MOST)) scale = SIDE_MOST / (across > down ? across : down);
    a->width = clamp((int)lroundf(across * scale), 1, most);
    a->height = clamp((int)lroundf(down * scale), 1, most);
    a->w = a->width < q->w ? a->width : q->w;
    a->h = a->height < q->h ? a->height : q->h;
    a->x = clamp(q->x, 0, a->width - a->w);
    a->y = clamp(q->y, 0, a->height - a->h);
    a->closer = table ? q->zoom < 2 : q->zoom < 4 || (is_image && (scale < 1 || drawn) && q->zoom < 16);
    fz_matrix to = is_image ? fz_scale(w, h) : fz_translate(-box.x0, -box.y0);
    static const fz_matrix turns[4] = { { 1, 0, 0, 1, 0, 0 }, { 0, 1, -1, 0, 1, 0 }, { -1, 0, 0, -1, 1, 1 }, { 0, -1, 1, 0, 0, 1 } };
    to = fz_concat(to, fz_scale(1 / w, 1 / h));
    to = fz_concat(to, turns[q->turn & 3]);
    to = fz_concat(to, fz_scale((float)a->width, (float)a->height));
    draw_part(fz_make_irect(a->x, a->y, a->x + a->w, a->y + a->h), to, is_image ? picture : NULL, table, out);
}

// --- the code on a page ---

static fz_pixmap *draw_grey(fz_irect part, fz_matrix to)
{
    fz_pixmap *pixels = fz_new_pixmap_with_bbox(ctx, fz_device_gray(ctx), part, NULL, 0);
    fz_device *device = NULL;
    fz_var(device);
    fz_try(ctx) {
        fz_clear_pixmap_with_value(ctx, pixels, 255);
        device = fz_new_draw_device(ctx, fz_identity, pixels);
        fz_run_display_list(ctx, page_list, device, to, fz_rect_from_irect(part), &cookie);
        fz_close_device(ctx, device);
    }
    fz_always(ctx) fz_drop_device(ctx, device);
    fz_catch(ctx) {
        fz_drop_pixmap(ctx, pixels);
        fz_rethrow(ctx);
    }
    return pixels;
}

// Every field gets the same number of pixels, which a scanner reads better than a smooth picture.
static void draw_code(const uint8_t *fields, int side, const struct media_ask *q, uint16_t *out)
{
    int room = q->w < q->h ? q->w : q->h, each = room / (side + 2 * code_edge(fields, side));
    if (each < 1) each = 1;
    int left = (q->w - side * each) / 2, top = (q->h - side * each) / 2;
    for (int y = 0; y < q->h; ++y)
        for (int x = 0; x < q->w; ++x) {
            bool inside = x >= left && y >= top && x < left + side * each && y < top + side * each;
            out[y * q->w + x] = inside && fields[(y - top) / each * side + (x - left) / each] ? 0 : 0xFFFF;
        }
}

static void find_code(const struct media_ask *q, uint16_t *out, struct media_answer *a)
{
    static uint8_t fields[CODE_MOST * CODE_MOST];
    struct code_box found[CODE_TRIES];
    if (form != MEDIA_AS_PAGES) return;
    read_page(q->page);
    if (cookie.abort) return;
    float scale = CODE_PAGE / (page_part.x1 - page_part.x0), high = (page_part.y1 - page_part.y0) * scale;
    fz_matrix to = fz_concat(fz_translate(-page_part.x0, -page_part.y0), fz_scale(scale, scale));
    fz_pixmap *pixels = draw_grey(fz_make_irect(0, 0, CODE_PAGE, clamp((int)high, 1, CODE_PAGE * 4)), to);
    int count = cookie.abort ? 0 : code_find(pixels->samples, pixels->w, pixels->h, found);
    fz_drop_pixmap(ctx, pixels);
    for (int i = 0; i < count && !a->text && !cookie.abort; ++i) {
        float side = (float)(found[i].x1 - found[i].x0), edge = side * 0.04f, closer = CODE_CLOSE / (side + 2 * edge);
        fz_matrix near = fz_concat(to, fz_concat(fz_translate(edge - (float)found[i].x0, edge - (float)found[i].y0), fz_scale(closer, closer)));
        pixels = draw_grey(fz_make_irect(0, 0, CODE_CLOSE, CODE_CLOSE), near);
        a->text = cookie.abort ? 0 : code_read(pixels->samples, CODE_CLOSE, fields);
        fz_drop_pixmap(ctx, pixels);
    }
    if (!a->text) return;
    draw_code(fields, a->text, q, out);
    a->w = a->width = q->w;
    a->h = a->height = q->h;
}

// --- the words of a page ---

struct words { char *out; int size, used; };

static void put(struct words *t, int c)
{
    char text[8];
    // The phone's letters have one bullet and two dashes.
    if (c == 0x2010 || c == 0x2011) c = '-';
    else if (c == 0x2012 || c == 0x2015) c = 0x2013;
    else if (c == 0x25CF || c == 0x25AA || c == 0x25A0 || c == 0x2023 || c == 0x2043 || c == 0xF0B7 || c == 0xF0A7) c = 0x2022;
    else if (c == 0x201B) c = 0x2018;
    else if (c == 0xA0 || (c >= 0x2000 && c <= 0x200A) || c == '\t') c = ' ';
    if ((c < ' ' && c != '\n') || (c >= 0x7F && c < 0xA0) || c == 0xAD || c == 0xFFFD || (c >= 0x200B && c <= 0x200F) || c == 0xFEFF) return;
    if (c == ' ' && (!t->used || strchr(" \n", t->out[t->used - 1]))) return;
    if (c == '\n') {
        while (t->used && t->out[t->used - 1] == ' ') --t->used;
        if (!t->used || (t->used > 1 && t->out[t->used - 1] == '\n' && t->out[t->used - 2] == '\n')) return;
    }
    int n = fz_runetochar(text, c);
    if (t->used + n >= t->size) return;
    memcpy(t->out + t->used, text, (size_t)n);
    t->used += n;
}

// A line that ends well before its neighbours was meant to end there, as in an
// address. Any other goes on in the next, and the phone breaks it where it must.
static void paragraph(struct words *t, const fz_stext_block *block)
{
    float right = block->bbox.x1, width = right - block->bbox.x0;
    for (const fz_stext_line *line = block->u.t.first_line; line; line = line->next) {
        bool joined = line->flags & FZ_STEXT_LINE_FLAGS_JOINED;
        for (const fz_stext_char *c = line->first_char; c; c = c->next) {
            if (joined && !c->next && (c->c == '-' || c->c == 0xAD || c->c == 0x2010)) break;
            put(t, c->c);
        }
        if (!line->next) break;
        bool same = fabsf(line->next->bbox.y0 - line->bbox.y0) < (line->bbox.y1 - line->bbox.y0) / 2;
        if (!joined) put(t, same || (line->bbox.x1 > right - width * 0.2f && !line->wmode) ? ' ' : '\n');
    }
}

static void blocks(struct words *t, const fz_stext_block *block, int deep)
{
    float below = 0;
    for (; block; block = block->next) {
        if (block->type == FZ_STEXT_BLOCK_STRUCT && block->u.s.down && deep < 32) blocks(t, block->u.s.down->first_block, deep + 1);
        if (block->type != FZ_STEXT_BLOCK_TEXT || !block->u.t.first_line) continue;
        const fz_stext_line *line = block->u.t.first_line;
        float high = line->bbox.y1 - line->bbox.y0;
        // What stands beside the last block belongs to its line, such as a price.
        bool beside = t->used && fabsf(block->bbox.y1 - below) < high / 2;
        put(t, beside ? ' ' : '\n');
        if (!beside && block->bbox.y0 - below > high * 0.6f) put(t, '\n');
        paragraph(t, block);
        below = block->bbox.y1;
    }
}

// Each line by itself, for somebody who looks for something in a form
static void lines_of(struct words *t, const fz_stext_block *block, float scale, int deep)
{
    for (; block; block = block->next) {
        if (block->type == FZ_STEXT_BLOCK_STRUCT && block->u.s.down && deep < 32) lines_of(t, block->u.s.down->first_block, scale, deep + 1);
        if (block->type != FZ_STEXT_BLOCK_TEXT) continue;
        for (const fz_stext_line *line = block->u.t.first_line; line; line = line->next) {
            if (t->size - t->used < 64) return;
            put(t, '\n');
            t->used += snprintf(t->out + t->used, 48, "%d\t%d\t%d\t", clamp((int)((line->bbox.x0 - page_part.x0) * scale), -9999, 99999),
                                clamp((int)((line->bbox.y0 - page_part.y0) * scale), -9999, 99999), clamp((int)((line->bbox.y1 - line->bbox.y0) * scale), 0, 99999));
            for (const fz_stext_char *c = line->first_char; c; c = c->next) put(t, c->c);
        }
    }
}

static void page_words(char *out, struct media_answer *a, bool places)
{
    if (!document) return;
    read_page(a->page);
    if (cookie.abort) return;
    fz_stext_options how = { .flags = (places ? 0 : FZ_STEXT_DEHYPHENATE) | FZ_STEXT_MEDIABOX_CLIP };
    fz_stext_page *page = fz_new_stext_page_from_display_list(ctx, page_list, &how);
    struct words t = { .out = out, .size = MEDIA_SLOT };
    if (places) lines_of(&t, page->first_block, 1000 / (page_part.x1 - page_part.x0), 0);
    else blocks(&t, page->first_block, 0);
    fz_drop_stext_page(ctx, page);
    while (t.used && strchr(" \n", out[t.used - 1])) --t.used;
    a->text = t.used;
}

// --- texts and archives, which the phone shows in its own letters ---

static int pieces(void)
{
    int64_t count = (size_of() + PIECE - 1) / PIECE;
    return count < 1 ? 1 : count > INT_MAX ? INT_MAX : (int)count;
}

// Where a piece begins: after the first end of a line, or after a space if the lines
// are long. The one before ends at the same place.
static int64_t piece_at(int number)
{
    uint8_t near[1024];
    int64_t at = (int64_t)number * PIECE;
    if (!number || at >= size_of()) return at > size_of() ? size_of() : at;
    size_t wide = charset == UTF16_LE || charset == UTF16_BE ? 2 : 1, n = read_at(near, sizeof near, at), space = 0;
    for (size_t i = 0; i + wide <= n; i += wide) {
        int c = near[i + (charset == UTF16_BE)];
        if (wide == 2 && near[i + (charset != UTF16_BE)]) continue;
        if (c == '\n') return at + (int64_t)(i + wide);
        if (c == ' ' && !space) space = i + wide;
    }
    if (space) return at + (int64_t)space;
    size_t i = 0;
    while (charset == UTF8 && i < n && i < 4 && (near[i] & 0xC0) == 0x80) ++i;
    return at + (int64_t)i;
}

static void text_piece(int number, char *out, struct media_answer *a)
{
    int64_t from = piece_at(number), until = piece_at(number + 1);
    fz_buffer *raw = read_part(from, (size_t)(until - from)), *text = NULL;
    int used = 0;
    fz_var(text);
    fz_try(ctx) {
        text = charset_read(ctx, raw->data, raw->len, charset, old_letters);
        for (size_t i = 0; i < text->len && used < MEDIA_SLOT - 8; ++i) {
            uint8_t c = text->data[i];
            if (c == '\t') for (int k = 0; k < 4; ++k) out[used++] = ' ';
            else if (c == '\f') out[used++] = '\n';
            else if (c >= ' ' || c == '\n') out[used++] = (char)c;
        }
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, raw);
        fz_drop_buffer(ctx, text);
    }
    fz_catch(ctx) fz_rethrow(ctx);
    a->text = used;
}

static bool worth_showing(const char *name)
{
    size_t n = strlen(name);
    const char *slash = strrchr(name, '/');
    return n && name[n - 1] != '/' && strncmp(name, "__MACOSX/", 9) && strcmp(slash ? slash + 1 : name, ".DS_Store");
}

static void names(char *out, struct media_answer *a)
{
    int count = fz_count_archive_entries(ctx, parts), used = 0;
    for (int i = 0; i < count; ++i) {
        const char *name = fz_list_archive_entry(ctx, parts, i);
        if (!name || !worth_showing(name)) continue;
        while (!strncmp(name, "./", 2)) name += 2;
        size_t n = strlen(name);
        if (!n || n > 400 || used + (int)n + 16 > MEDIA_SLOT) continue;
        used += snprintf(out + used, 16, "%d\t", i);
        for (; *name; ++name) if ((uint8_t)*name >= ' ') out[used++] = *name;
        out[used++] = '\n';
    }
    a->text = used;
}

static void take_out(int number, int to, int64_t room, struct media_answer *a)
{
    const char *name = parts && form == MEDIA_AS_LIST && number < fz_count_archive_entries(ctx, parts) ? fz_list_archive_entry(ctx, parts, number) : NULL;
    if (!name) fz_throw(ctx, FZ_ERROR_ARGUMENT, "no such file");
    static uint8_t some[65536];
    // Just by its name. fz_open_archive_entry() tidies it up first, and then "./a" isn't there.
    fz_stream *from = parts->open_entry(ctx, parts, name);
    if (!from) fz_throw(ctx, FZ_ERROR_FORMAT, "no such file");
    fz_try(ctx) {
        int64_t all = 0;
        for (size_t n; !cookie.abort && (n = fz_read(ctx, from, some, sizeof some)) > 0; all += (int64_t)n) {
            if (all + (int64_t)n > room) {
                refused = true;
                fz_throw(ctx, FZ_ERROR_LIMIT, "file");
            }
            for (size_t done = 0; done < n;) {
                ssize_t w = write(to, some + done, n - done);
                if (w < 0 && errno == EINTR) continue;
                if (w <= 0) fz_throw(ctx, FZ_ERROR_SYSTEM, "write");
                done += (size_t)w;
            }
        }
    }
    fz_always(ctx) fz_drop_stream(ctx, from);
    fz_catch(ctx) fz_rethrow(ctx);
    a->pages = 1;
}

// --- small pictures ---

static unsigned number(const uint8_t *p, int bytes, bool little)
{
    unsigned value = 0;
    for (int i = 0; i < bytes; ++i) value = value << 8 | p[little ? bytes - 1 - i : i];
    return value;
}

// What the head of a camera's file says: how large the picture is, how the camera
// was held, and where its small picture is.
struct camera { unsigned wide, high, orientation; const uint8_t *small; size_t bytes; };

static void read_exif(const uint8_t *tiff, unsigned most, struct camera *out)
{
    bool little = tiff[0] == 'I';
    unsigned list = number(tiff + 4, 4, little), from = 0, bytes = 0;
    for (int i = 0; i < 2 && list && list < most - 2; ++i) {
        unsigned count = number(tiff + list, 2, little), entry = list + 2;
        for (; count && entry + 12 <= most; --count, entry += 12) {
            unsigned tag = number(tiff + entry, 2, little), type = number(tiff + entry + 2, 2, little);
            unsigned value = number(tiff + entry + 8, type == 3 ? 2 : 4, little);
            if (!i && tag == 0x0112) out->orientation = value;
            if (i && tag == 0x0201) from = value;
            if (i && tag == 0x0202) bytes = value;
        }
        list = entry + 4 <= most ? number(tiff + entry, 4, little) : 0;
    }
    if (bytes < 100 || from >= most || bytes > most - from) return;
    out->small = tiff + from;
    out->bytes = bytes;
}

static struct camera read_head(const uint8_t *p, size_t size)
{
    struct camera found = { .orientation = 1 };
    for (size_t at = 2; size > 4 && p[0] == 0xFF && p[1] == 0xD8 && at + 4 <= size && p[at] == 0xFF;) {
        unsigned mark = p[at + 1], n = number(p + at + 2, 2, false);
        const uint8_t *body = p + at + 4;
        if (n < 2 || at + 2 + n > size || mark == 0xDA) break;
        at += 2 + n;
        n -= 2;
        if (mark >= 0xC0 && mark <= 0xCF && mark != 0xC4 && mark != 0xC8 && mark != 0xCC && n >= 5) {
            found.high = number(body + 1, 2, false);
            found.wide = number(body + 3, 2, false);
            break;
        }
        if (mark == 0xE1 && n > 14 && !memcmp(body, "Exif\0\0", 6)) read_exif(body + 6, n - 6, &found);
    }
    return found;
}

// A camera puts a small picture in front of the large one. Reading that takes a few
// kilobytes instead of some megabytes. NULL if there is none that fits.
static fz_image *camera_thumb(int w, int h)
{
    static const uint8_t ours[9] = { 1, 1, 5, 3, 7, 6, 4, 8, 2 }; // MuPDF has its own numbers for that
    fz_image *image = NULL;
    fz_buffer *data = NULL, *head = read_part(0, file_size < 131072 ? (size_t)file_size : 131072);
    fz_var(image);
    fz_var(data);
    fz_try(ctx) {
        const struct camera c = read_head(head->data, head->len);
        if (c.small && c.wide && c.high) {
            data = fz_new_buffer_from_copied_data(ctx, c.small, c.bytes);
            image = fz_new_image_from_buffer(ctx, data);
            // One with black bars beside it, or too small for its place, is no use.
            float odd = (float)image->w * (float)c.high / ((float)image->h * (float)c.wide);
            int least = image->w < image->h ? image->w : image->h;
            if (odd < 0.97f || odd > 1.03f || least < (w > h ? w : h)) {
                fz_drop_image(ctx, image);
                image = NULL;
            } else image->orientation = ours[c.orientation < 9 ? c.orientation : 0];
        }
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, data);
        fz_drop_buffer(ctx, head);
    }
    fz_catch(ctx) {
        fz_ignore_error(ctx);
        image = NULL;
    }
    return image;
}

// The first picture of a film, just large enough
static fz_image *read_scene(int w, int h)
{
    struct film_facts f;
    static uint16_t scene[240 * 320];
    int64_t when;
    fz_image *image = NULL;
    fz_pixmap *pixels = NULL;
    bool any = film_open(file, file_size, &cookie.abort, &f) && f.sight;
    float scale = any ? fmaxf((float)w / (float)f.w, (float)h / (float)f.h) : 1;
    w = any ? clamp((int)ceilf((float)f.w * scale), w, 240) : w;
    h = any ? clamp((int)ceilf((float)f.h * scale), h, 320) : h;
    any = any && film_see(scene, &w, &h, 0, 0, &when);
    film_close();
    if (!any) fz_throw(ctx, FZ_ERROR_FORMAT, "film");
    fz_var(pixels);
    fz_var(image);
    fz_try(ctx) {
        pixels = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, NULL, 0);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                unsigned p = scene[y * w + x];
                uint8_t *to = pixels->samples + y * pixels->stride + 3 * x;
                to[0] = (uint8_t)((p >> 11) * 255 / 31);
                to[1] = (uint8_t)((p >> 5 & 63) * 255 / 63);
                to[2] = (uint8_t)((p & 31) * 255 / 31);
            }
        image = fz_new_image_from_pixmap(ctx, pixels, NULL);
    }
    fz_always(ctx) fz_drop_pixmap(ctx, pixels);
    fz_catch(ctx) fz_rethrow(ctx);
    return image;
}

static void thumb(const struct media_ask *q, uint16_t *out, struct media_answer *a)
{
    fz_image *image = camera_thumb(q->w, q->h);
    fz_buffer *whole = NULL;
    fz_var(image);
    fz_var(whole);
    fz_try(ctx) {
        if (!image) {
            if (file_size > FILE_MOST) {
                refused = true;
                fz_throw(ctx, FZ_ERROR_LIMIT, "file");
            }
            uint8_t head[16];
            size_t n = read_at(head, sizeof head, 0);
            if (is_still(head, n)) image = read_still();
            else if (!is_picture(head, n, false)) image = read_scene(q->w, q->h);
            else {
                whole = read_part(0, (size_t)file_size);
                image = read_picture(whole);
            }
        }
        int w, h;
        upright(image, &w, &h);
        float scale = fmaxf((float)q->w / (float)w, (float)q->h / (float)h);
        a->width = clamp((int)lroundf((float)w * scale), q->w, SIDE_MOST);
        a->height = clamp((int)lroundf((float)h * scale), q->h, SIDE_MOST);
        a->x = (a->width - q->w) / 2;
        a->y = (a->height - q->h) / 2;
        a->w = q->w;
        a->h = q->h;
        draw_part(fz_make_irect(a->x, a->y, a->x + a->w, a->y + a->h), fz_scale((float)a->width, (float)a->height), image, NULL, out);
    }
    fz_always(ctx) {
        fz_drop_image(ctx, image);
        fz_drop_buffer(ctx, whole);
    }
    fz_catch(ctx) fz_rethrow(ctx);
}

// --- the line to the shell ---

static int count_pages(void)
{
    switch (form) {
    case MEDIA_AS_TABLE: return book_count(book);
    case MEDIA_AS_TEXT: return pieces();
    case MEDIA_AS_PAGES: case MEDIA_AS_BOOK: return fz_count_pages(ctx, document);
    default: return 1;
    }
}

static void play(const struct media_ask *q, uint8_t *out, struct media_answer *a)
{
    int64_t when = q->x;
    int w = q->w, h = q->h;
    bool any = true;
    if (q->what == MEDIA_GO) when = film_go(q->x, q->y);
    else if (q->what == MEDIA_HEAR) a->text = 4 * film_hear((int16_t *)(void *)out, q->room, &when);
    else any = film_see((uint16_t *)(void *)out, &w, &h, q->turn == MEDIA_ACROSS ? film.w > film.h : q->turn, q->x, &when);
    if (q->what == MEDIA_SEE) a->w = any ? w : 0, a->h = any ? h : 0, a->chip = film_by_chip();
    a->x = (int32_t)when;
}

// The first picture of a film, or what lies around a song
static void front(const struct media_ask *q, uint16_t *out, struct media_answer *a)
{
    a->length = film.length > INT32_MAX ? 0 : (int32_t)film.length;
    a->sound = film.sound;
    a->sight = film.sight;
    fz_strlcpy(a->title, film.title, sizeof a->title);
    fz_strlcpy(a->by, film.by, sizeof a->by);
    if (film.sight) {
        struct media_ask see = { .what = MEDIA_SEE, .turn = q->turn, .w = q->w, .h = q->h };
        play(&see, (uint8_t *)out, a);
        a->width = film.w;
        a->height = film.h;
        a->x = 0;
        film_go(0, false);
    } else if (picture) {
        struct media_ask cover = *q;
        if (q->room > 0 && q->room < q->w) cover.w = (int16_t)q->room;
        if (q->room > 0 && q->room < q->h) cover.h = (int16_t)q->room;
        fz_try(ctx) look(&cover, out, a);
        fz_catch(ctx) {                       // The sound may be fine
            fz_ignore_error(ctx);
            a->w = a->h = 0;
        }
    }
}

static void answer(const struct media_ask *q, int beside)
{
    struct media_answer a = { .number = q->number, .result = MEDIA_OK, .page = q->page };
    uint8_t *out = shared + q->slot * MEDIA_SLOT;
    bool fresh = beside >= 0 && q->what != MEDIA_TAKE, opening = false;
    refused = false;
    fz_var(a);
    fz_var(opening);
    fz_try(ctx) {
        if (fresh) {
            opening = q->what != MEDIA_THUMB_OF;
            if (opening) state = open_file(q) ? MEDIA_OK : MEDIA_STRANGE;
            opening = false;
        }
        if (q->what == MEDIA_THUMB_OF) thumb(q, (uint16_t *)(void *)out, &a);
        else if (state != MEDIA_OK) a.result = (uint8_t)state;
        else if (q->what >= MEDIA_GO) {
            if (form < MEDIA_AS_SOUND) a.result = MEDIA_STRANGE;
            else play(q, out, &a);
        } else if (q->what == MEDIA_TAKE) take_out(q->page, beside, (int64_t)q->room * 1024, &a);
        else {
            if (locked && *q->password) locked = !fz_authenticate_password(ctx, document, q->password);
            if (locked) a.result = MEDIA_LOCKED;
            else {
                a.form = (uint8_t)form;
                a.page = set_letters(q);
                a.pages = count_pages();
                if (a.page >= a.pages) a.result = MEDIA_BROKEN;
                else if (form == MEDIA_AS_TEXT) text_piece(a.page, (char *)out, &a);
                else if (form == MEDIA_AS_LIST) names((char *)out, &a);
                else if (form >= MEDIA_AS_SOUND) front(q, (uint16_t *)(void *)out, &a);
                else if (q->what == MEDIA_LOOK) look(q, (uint16_t *)(void *)out, &a);
                else if (q->what == MEDIA_CODE) find_code(q, (uint16_t *)(void *)out, &a);
                else page_words((char *)out, &a, q->what == MEDIA_LINES_OF);
            }
        }
    }
    fz_catch(ctx) {
        fz_ignore_error(ctx);
        a = (struct media_answer){ .number = q->number, .result = refused ? MEDIA_TOO_LARGE : MEDIA_BROKEN, .pages = a.pages };
        if (opening) state = (enum media_result)a.result;
    }
    if (cookie.abort && a.result == MEDIA_OK) a.result = MEDIA_STOPPED;
    send(LINE, &a, sizeof a, MSG_NOSIGNAL);
}

static bool sound(const struct media_ask *q)
{
    bool size = q->w > 0 && q->h > 0 && q->w <= 320 && q->h <= 320 && q->w * q->h * 2 <= MEDIA_SLOT;
    return q->slot < MEDIA_SLOTS && q->page >= 0 && q->zoom && q->zoom <= 16 && !q->password[MEDIA_PASSWORD - 1] &&
        !q->language[sizeof q->language - 1] && (q->what == MEDIA_TAKE || q->what == MEDIA_GO || (q->what == MEDIA_HEAR && q->room > 0 && q->room <= MEDIA_SLOT / 4) || ((q->what == MEDIA_LOOK || q->what == MEDIA_SEE || q->what == MEDIA_TEXT || q->what == MEDIA_LINES_OF || q->what == MEDIA_CODE || q->what == MEDIA_THUMB_OF) && size));
}

// The next question, and a descriptor if there is one beside it
static bool hear(struct media_ask *q, int *fd)
{
    union { struct cmsghdr head; char room[CMSG_SPACE(sizeof(int))]; } beside;
    struct iovec to = { q, sizeof *q };
    struct msghdr packet = { .msg_iov = &to, .msg_iovlen = 1, .msg_control = &beside, .msg_controllen = sizeof beside };
    ssize_t n;
    do n = recvmsg(LINE, &packet, MSG_CMSG_CLOEXEC); while (n < 0 && errno == EINTR);
    *fd = -1;
    struct cmsghdr *c = n > 0 ? CMSG_FIRSTHDR(&packet) : NULL;
    if (c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS && c->cmsg_len == CMSG_LEN(sizeof(int)))
        memcpy(fd, CMSG_DATA(c), sizeof(int));
    return n == (ssize_t)sizeof *q && !(packet.msg_flags & (MSG_TRUNC | MSG_CTRUNC));
}

// The kernel calls this when something arrives. A newer question ends the drawing
// for the last one. When the tool has gone there is nothing left to do, however
// deep in a broken file this program is.
static void arrived(int signal)
{
    (void)signal;
    int error = errno;
    struct pollfd p = { .fd = LINE, .events = POLLIN | POLLRDHUP };
    if (poll(&p, 1, 0) > 0) {
        if (p.revents & (POLLRDHUP | POLLHUP | POLLERR)) _exit(0);
        cookie.abort = 1;
    }
    errno = error;
}

// From here on the kernel refuses everything but this. No files, no network, no
// programs, no other processes, only threads. It writes only to what the shell hands
// over for that. With the phone's video decoder it may also ask that one for what chip.c
// needs, and nothing else of it or of any other device.
static bool confine(int chip)
{
#if defined(__arm__)
    enum { ARCH = AUDIT_ARCH_ARM };
#elif defined(__x86_64__)
    enum { ARCH = AUDIT_ARCH_X86_64 };
#elif defined(__aarch64__)
    enum { ARCH = AUDIT_ARCH_AARCH64 };
#endif
    static const int fine[] = {
        __NR_recvmsg, __NR_sendto, __NR_close, __NR_pread64, __NR_write, __NR_brk, __NR_munmap, __NR_mremap, __NR_madvise, __NR_futex,
        __NR_clock_gettime, __NR_rt_sigreturn, __NR_exit, __NR_exit_group,
        __NR_mprotect, __NR_rt_sigprocmask, __NR_set_robust_list, __NR_rseq,
#ifdef __NR_mmap2
        __NR_mmap2, __NR__llseek, __NR_clock_gettime64, __NR_send, __NR_sigreturn,
#else
        __NR_mmap, __NR_lseek,
#endif
#ifdef __NR_poll
        __NR_poll,
#endif
        __NR_ppoll,
#ifdef __NR_ppoll_time64
        __NR_ppoll_time64,
#endif
    };
    enum { COUNT = sizeof fine / sizeof *fine, CHIP = COUNT + 10, ASKS = 32 };
    const unsigned *asks;
    int count = chip_asks(&asks);
    if (count > ASKS) return false;
    struct sock_filter rules[CHIP + 5 + ASKS] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ARCH, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
    };
    for (int i = 0; i < COUNT; ++i)
        rules[4 + i] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned)fine[i], (uint8_t)(COUNT + 4 - i), 0);
    // The C library tries clone3() first, and this one only if the kernel doesn't know that.
    rules[COUNT + 4] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_ioctl, chip < 0 ? 3 : 5, 0);
    rules[COUNT + 5] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_clone, 0, 2);
    rules[COUNT + 6] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args));
    rules[COUNT + 7] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, CLONE_THREAD, 1, 0);
    rules[COUNT + 8] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOSYS);
    rules[COUNT + 9] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    rules[CHIP] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args));
    rules[CHIP + 1] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned)chip, 0, (uint8_t)(count + 1));
    rules[CHIP + 2] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[1]));
    for (int i = 0; i < count; ++i)
        rules[CHIP + 3 + i] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, asks[i], (uint8_t)(count - i), 0);
    rules[CHIP + 3 + count] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOSYS);
    rules[CHIP + 4 + count] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    struct sock_fprog program = { (unsigned short)(CHIP + 5 + count), rules };
    return !prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) && !prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program);
}

static void quiet(void *user, const char *text) { (void)user; (void)text; }

int main(int argc, char **argv)
{
    struct media_ask q;
    int fd;
    const char *how = argc >= 2 ? argv[1] : "";
    if (!strcmp(how, "--self-test")) return media_check(argv + 2);
    if (!hear(&q, &fd) || q.what != MEDIA_HELLO || fd < 0) return 1;
    shared = mmap(NULL, MEDIA_MEMORY, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (shared == MAP_FAILED) return 1;
    fz_alloc_context memory = { NULL, take, resize, give };
    ctx = fz_new_context(&memory, NULL, MEMORY_KEPT);
    if (!ctx) return 1;
    fz_set_warning_callback(ctx, quiet, NULL);
    fz_set_error_callback(ctx, quiet, NULL);
    extern fz_document_handler pdf_document_handler, xps_document_handler, cbz_document_handler, fb2_document_handler, html_document_handler,
        xhtml_document_handler, mobi_document_handler, epub_document_handler, md_document_handler;
    const fz_document_handler *const readers[] = { &pdf_document_handler, &xps_document_handler, &cbz_document_handler, &fb2_document_handler,
        &html_document_handler, &xhtml_document_handler, &mobi_document_handler, &epub_document_handler, &md_document_handler };
    for (size_t i = 0; i < sizeof readers / sizeof *readers; ++i) fz_register_document_handler(ctx, readers[i]);
    struct sigaction on = { .sa_handler = arrived, .sa_flags = SA_RESTART };
    if (sigaction(SIGIO, &on, NULL) || fcntl(LINE, F_SETOWN, getpid()) ||
        fcntl(LINE, F_SETFL, (fcntl(LINE, F_GETFL) | O_ASYNC) & ~O_NONBLOCK)) return 1;
    // FFmpeg asks the processor what it can do, and starts threads that draw.
    pthread_attr_t threads;
    if (pthread_attr_init(&threads) || pthread_attr_setstacksize(&threads, STACK) || pthread_setattr_default_np(&threads)) return 1;
    mallopt(M_ARENA_MAX, 1);
    int chip = film_begin(*how);
#ifndef __SANITIZE_ADDRESS__
    if (setrlimit(RLIMIT_DATA, &(struct rlimit){ ALL_MOST, ALL_MOST })) return 1;
#endif
    // The tests on a PC look deeper than that allows, and an emulator of single
    // programs can't do it at all.
    if (strcmp(how, "--unconfined") && !confine(chip)) return 1;
    while (hear(&q, &fd)) {
        if (!sound(&q)) return 1;
        cookie = (fz_cookie){0};
        arrived(0); // What came before this line didn't count
        if (fd >= 0 && q.what != MEDIA_TAKE) {
            forget();
            if (file >= 0) close(file);
            file = fd; // The shell has looked that it's a plain file
            file_size = lseek(file, 0, SEEK_END);
            if (file_size < 0) file_size = 0;
        }
        if (q.what != MEDIA_TAKE || fd >= 0) answer(&q, fd);
        if (q.what == MEDIA_TAKE && fd >= 0) close(fd);
    }
    return 0;
}
