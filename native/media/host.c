// openflip-media: draws pictures and PDF pages for Gallery, PDF and whoever opens
// an attachment. A picture from a stranger is the easiest way into a phone, so all
// of that happens here. This program starts when a tool needs it and ends with it.
// It gets open files over a socket, knows no names, and after its start the kernel
// lets it do little more than read, calculate and answer. See docs/media.md.
#define _GNU_SOURCE
#include "check.h"
#include "code.h"
#include "link.h"
#include <errno.h>
#include <limits.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <malloc.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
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
    FILE_MOST = 32 << 20,         // of a picture, which is read as a whole. A PDF isn't
    SIDE_MOST = 30000,
    WEBP_MOST = 2048              // A larger one is made smaller while it's read
};

static uint8_t *shared;
static fz_context *ctx;
static fz_cookie cookie;

static int file = -1;
static int64_t file_size;
static enum { NOTHING, PICTURE, DOCUMENT } kind;
static fz_image *picture;
static fz_document *document;
static bool locked;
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
    fz_stream *stream = fz_new_stream(ctx, fz_malloc_struct(ctx, struct source), source_next, source_drop);
    stream->seek = source_seek;
    return stream;
}

static fz_buffer *read_part(int64_t from, size_t size)
{
    fz_buffer *buffer = fz_new_buffer(ctx, size);
    while (buffer->len < size) {
        ssize_t n = pread(file, buffer->data + buffer->len, size - buffer->len, from + (int64_t)buffer->len);
        if (n <= 0) break;
        buffer->len += (size_t)n;
    }
    return buffer;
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
    picture = NULL;
    document = NULL;
    kind = NOTHING;
    locked = false;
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

static fz_image *read_picture(fz_buffer *from)
{
    bool webp = from->len > 12 && !memcmp(from->data, "RIFF", 4) && !memcmp(from->data + 8, "WEBP", 4);
    fz_image *image = webp ? read_webp(from) : fz_new_image_from_buffer(ctx, from);
    if (!too_large(image->w, image->h)) return image;
    fz_drop_image(ctx, image);
    refused = true;
    fz_throw(ctx, FZ_ERROR_LIMIT, "size");
}

// What it is decides its beginning, never its name.
static void open_file(void)
{
    uint8_t head[1024];
    ssize_t n = pread(file, head, sizeof head, 0);
    fz_buffer *whole = NULL;
    fz_stream *stream = NULL;
    fz_var(whole);
    fz_var(stream);
    fz_try(ctx) {
        if (n > 4 && memmem(head, (size_t)n, "%PDF-", 5)) {
            stream = source_open();
            document = &pdf_open_document_with_stream(ctx, stream)->super;
            locked = fz_needs_password(ctx, document);
            kind = DOCUMENT;
        } else {
            if (file_size > FILE_MOST) {
                refused = true;
                fz_throw(ctx, FZ_ERROR_LIMIT, "file");
            }
            whole = read_part(0, (size_t)file_size);
            picture = read_picture(whole);
            kind = PICTURE;
        }
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, whole);
        fz_drop_stream(ctx, stream);
    }
    fz_catch(ctx) fz_rethrow(ctx);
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
static void draw_part(const fz_irect part, fz_matrix to, fz_image *image, uint16_t *out)
{
    fz_pixmap *pixels = fz_new_pixmap_with_bbox(ctx, fz_device_rgb(ctx), part, NULL, 0);
    fz_device *device = NULL;
    fz_var(device);
    fz_try(ctx) {
        fz_clear_pixmap_with_value(ctx, pixels, 255);
        device = fz_new_draw_device(ctx, fz_identity, pixels);
        if (image) fz_fill_image(ctx, device, image, fz_concat(fz_image_orientation_matrix(ctx, image), to), 1, fz_default_color_params);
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
        page_part = content(all);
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

static void look(const struct media_ask *q, uint16_t *out, struct media_answer *a)
{
    fz_rect box;
    if (kind == PICTURE) {
        int w, h;
        upright(picture, &w, &h);
        box = fz_make_rect(0, 0, (float)w, (float)h);
    } else {
        read_page(q->page);
        if (cookie.abort) return;
        box = page_part;
    }
    bool turned = q->turn & 1;
    float w = box.x1 - box.x0, h = box.y1 - box.y0, across = turned ? h : w, down = turned ? w : h;
    // A picture fits as a whole, and a small one stays as it is. A page is as wide as the screen.
    float fit = (float)q->w / across;
    if (kind == PICTURE) {
        if ((float)q->h / down < fit) fit = (float)q->h / down;
        if (fit > 1) fit = 1;
    }
    float scale = fit * (float)q->zoom;
    if (across * scale > SIDE_MOST || down * scale > SIDE_MOST) scale = SIDE_MOST / (across > down ? across : down);
    a->width = clamp((int)lroundf(across * scale), 1, SIDE_MOST);
    a->height = clamp((int)lroundf(down * scale), 1, SIDE_MOST);
    a->w = a->width < q->w ? a->width : q->w;
    a->h = a->height < q->h ? a->height : q->h;
    a->x = clamp(q->x, 0, a->width - a->w);
    a->y = clamp(q->y, 0, a->height - a->h);
    a->closer = q->zoom < 4 || (kind == PICTURE && scale < 1 && q->zoom < 16);
    fz_matrix to = kind == PICTURE ? fz_scale(w, h) : fz_translate(-box.x0, -box.y0);
    static const fz_matrix turns[4] = { { 1, 0, 0, 1, 0, 0 }, { 0, 1, -1, 0, 1, 0 }, { -1, 0, 0, -1, 1, 1 }, { 0, -1, 1, 0, 0, 1 } };
    to = fz_concat(to, fz_scale(1 / w, 1 / h));
    to = fz_concat(to, turns[q->turn & 3]);
    to = fz_concat(to, fz_scale((float)a->width, (float)a->height));
    draw_part(fz_make_irect(a->x, a->y, a->x + a->w, a->y + a->h), to, kind == PICTURE ? picture : NULL, out);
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
    if (kind != DOCUMENT) return;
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

static void words(const struct media_ask *q, char *out, struct media_answer *a)
{
    if (kind != DOCUMENT) return;
    read_page(q->page);
    if (cookie.abort) return;
    fz_stext_options how = { .flags = FZ_STEXT_DEHYPHENATE | FZ_STEXT_MEDIABOX_CLIP };
    fz_stext_page *page = fz_new_stext_page_from_display_list(ctx, page_list, &how);
    struct words t = { .out = out, .size = MEDIA_SLOT };
    blocks(&t, page->first_block, 0);
    fz_drop_stext_page(ctx, page);
    while (t.used && strchr(" \n", out[t.used - 1])) --t.used;
    a->text = t.used;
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
            whole = read_part(0, (size_t)file_size);
            image = read_picture(whole);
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
        draw_part(fz_make_irect(a->x, a->y, a->x + a->w, a->y + a->h), fz_scale((float)a->width, (float)a->height), image, out);
    }
    fz_always(ctx) {
        fz_drop_image(ctx, image);
        fz_drop_buffer(ctx, whole);
    }
    fz_catch(ctx) fz_rethrow(ctx);
}

// --- the line to the shell ---

static void answer(const struct media_ask *q, bool fresh)
{
    struct media_answer a = { .number = q->number, .result = MEDIA_OK };
    uint8_t *out = shared + q->slot * MEDIA_SLOT;
    refused = false;
    fz_var(a);
    fz_try(ctx) {
        if (fresh) {
            forget();
            if (q->what != MEDIA_THUMB_OF) open_file();
        }
        if (q->what == MEDIA_THUMB_OF) thumb(q, (uint16_t *)(void *)out, &a);
        else if (kind == NOTHING) a.result = MEDIA_BROKEN;
        else {
            if (locked && *q->password) locked = !fz_authenticate_password(ctx, document, q->password);
            if (locked) a.result = MEDIA_LOCKED;
            else {
                a.pages = kind == PICTURE ? 1 : fz_count_pages(ctx, document);
                if (q->page >= a.pages) a.result = MEDIA_BROKEN;
                else if (q->what == MEDIA_LOOK) look(q, (uint16_t *)(void *)out, &a);
                else if (q->what == MEDIA_CODE) find_code(q, (uint16_t *)(void *)out, &a);
                else words(q, (char *)out, &a);
            }
        }
    }
    fz_catch(ctx) {
        fz_ignore_error(ctx);
        a = (struct media_answer){ .number = q->number, .result = refused ? MEDIA_TOO_LARGE : MEDIA_BROKEN, .pages = a.pages };
    }
    if (cookie.abort && a.result == MEDIA_OK) a.result = MEDIA_STOPPED;
    send(LINE, &a, sizeof a, MSG_NOSIGNAL);
}

static bool sound(const struct media_ask *q)
{
    bool size = q->w > 0 && q->h > 0 && q->w <= 320 && q->h <= 320 && q->w * q->h * 2 <= MEDIA_SLOT;
    return q->slot < MEDIA_SLOTS && q->page >= 0 && q->zoom && q->zoom <= 16 && !q->password[MEDIA_PASSWORD - 1] &&
        (q->what == MEDIA_TEXT || ((q->what == MEDIA_LOOK || q->what == MEDIA_THUMB_OF || q->what == MEDIA_CODE) && size));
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
// programs, no other processes.
static bool confine(void)
{
#if defined(__arm__)
    enum { ARCH = AUDIT_ARCH_ARM };
#elif defined(__x86_64__)
    enum { ARCH = AUDIT_ARCH_X86_64 };
#elif defined(__aarch64__)
    enum { ARCH = AUDIT_ARCH_AARCH64 };
#endif
    static const int fine[] = {
        __NR_recvmsg, __NR_sendto, __NR_close, __NR_pread64, __NR_brk, __NR_munmap, __NR_mremap, __NR_madvise, __NR_futex,
        __NR_clock_gettime, __NR_rt_sigreturn, __NR_exit, __NR_exit_group,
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
    enum { COUNT = sizeof fine / sizeof *fine };
    struct sock_filter rules[COUNT + 6] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ARCH, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
    };
    for (int i = 0; i < COUNT; ++i)
        rules[4 + i] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned)fine[i], (uint8_t)(COUNT - i), 0);
    rules[COUNT + 4] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM);
    rules[COUNT + 5] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    struct sock_fprog program = { COUNT + 6, rules };
    return !prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) && !prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program);
}

static void quiet(void *user, const char *text) { (void)user; (void)text; }

int main(int argc, char **argv)
{
    struct media_ask q;
    int fd;
    if (argc == 2 && !strcmp(argv[1], "--self-test")) return media_check();
    if (!hear(&q, &fd) || q.what != MEDIA_HELLO || fd < 0) return 1;
    shared = mmap(NULL, MEDIA_MEMORY, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (shared == MAP_FAILED) return 1;
    fz_alloc_context memory = { NULL, take, resize, give };
    ctx = fz_new_context(&memory, NULL, MEMORY_KEPT);
    if (!ctx) return 1;
    fz_set_warning_callback(ctx, quiet, NULL);
    fz_set_error_callback(ctx, quiet, NULL);
    struct sigaction on = { .sa_handler = arrived, .sa_flags = SA_RESTART };
    if (sigaction(SIGIO, &on, NULL) || fcntl(LINE, F_SETOWN, getpid()) ||
        fcntl(LINE, F_SETFL, (fcntl(LINE, F_GETFL) | O_ASYNC) & ~O_NONBLOCK)) return 1;
    // The tests on a PC look deeper than that allows, and an emulator of single
    // programs can't do it at all.
    if (!(argc == 2 && !strcmp(argv[1], "--unconfined")) && !confine()) return 1;
    while (hear(&q, &fd)) {
        if (!sound(&q)) return 1;
        cookie = (fz_cookie){0};
        arrived(0); // What came before this line didn't count
        bool fresh = fd >= 0;
        if (fresh) {
            if (file >= 0) close(file);
            file = fd; // The shell has looked that it's a plain file
            file_size = lseek(file, 0, SEEK_END);
            if (file_size < 0) file_size = 0;
        }
        answer(&q, fresh);
    }
    return 0;
}
