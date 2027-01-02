// FlipChat's film decoder against a made-up chip that behaves as the kernel's
// stateful decoder interface says: it tells the size after the first coded picture,
// holds pictures back, changes size in the middle and marks the last one.
//   cc -std=c11 -g -fsanitize=address,undefined tests/flipchat-film.c -o film && ./film
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <linux/videodev2.h>
#include <sys/mman.h>
#undef NDEBUG

enum { CHIP = 77, CODED_Q, RAW_Q, SLOTS = 16 };
struct coded { uint16_t width, height, number; };     // What the chip reads as a coded picture
static struct buffer { uint8_t *data; unsigned bytes; int64_t when; bool flagged; } slot[2][SLOTS];
static struct fifo { int at[SLOTS], count; } waiting[2], done[2];
static int buffers[2], width, height, events, kept_back, opened;
static bool on[2], stopping, marked, paused, broken;
static unsigned largest;

static void add(struct fifo *f, int i) { assert(f->count < SLOTS); f->at[f->count++] = i; }
static int take(struct fifo *f) { int i = f->at[0]; memmove(f->at, f->at + 1, sizeof *f->at * (size_t)--f->count); return i; }
static int side(unsigned type) { return type == V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; }
static int aligned(int n, int to) { return (n + to - 1)/to*to; }
static unsigned picture_bytes(void) { return (unsigned)(aligned(width, 128)*aligned(height, 32)*3/2); }

static void last(void)
{
    if (!waiting[1].count || marked) return;
    int i = take(&waiting[1]);
    slot[1][i].bytes = 0;
    slot[1][i].flagged = marked = true;
    add(&done[1], i);
}

static void work(void)
{
    while (on[0] && waiting[0].count && !paused) {
        struct coded c;
        int i = waiting[0].at[0];
        memcpy(&c, slot[0][i].data, sizeof c);
        if (c.width != width || c.height != height) { // Its event, and nothing more until the program has new buffers
            if (on[1]) { if (!waiting[1].count) return; last(); }
            width = c.width, height = c.height;
            ++events;
            paused = true;
            return;
        }
        if (!on[1] || !waiting[1].count) return;
        int o = take(&waiting[1]);
        assert(slot[1][o].data && picture_bytes() <= largest);
        memset(slot[1][o].data, c.number, (size_t)aligned(width, 128)*(size_t)aligned(height, 32));
        memset(slot[1][o].data + aligned(width, 128)*aligned(height, 32), 255 - c.number, (size_t)aligned(width, 128)*(size_t)aligned(height, 32)/2);
        slot[1][o].bytes = picture_bytes();
        slot[1][o].when = slot[0][i].when;
        add(&done[1], o);
        add(&done[0], take(&waiting[0]));
    }
    if (stopping && !waiting[0].count) last();
}

static int chip_open(const char *name, int flags) { (void)flags; if (strcmp(name, "/dev/video3")) return errno = ENOENT, -1; ++opened; return CHIP; }
static int chip_close(int fd) { assert(fd == CHIP); --opened; return 0; }
static int chip_poll(struct pollfd *p, nfds_t n, int timeout) { (void)n; (void)timeout; work(); p->revents = POLLIN; return 1; }
static void *chip_mmap(void *at, size_t bytes, int prot, int flags, int fd, off_t offset)
{
    (void)at; (void)flags;
    assert(fd == CHIP);
    struct buffer *b = &slot[offset >> 8][offset & 255];
    return b->data = mmap(NULL, bytes, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
}

static int chip_ioctl(int fd, unsigned long what, ...)
{
    va_list list;
    va_start(list, what);
    void *arg = va_arg(list, void *);
    va_end(list);
    assert(fd == CHIP);
    switch (what) {
    case VIDIOC_ENUM_FMT: {
        struct v4l2_fmtdesc *f = arg;
        if (f->index > 1) break;
        f->pixelformat = f->index ? V4L2_PIX_FMT_H264 : V4L2_PIX_FMT_MPEG4;
        return 0;
    }
    case VIDIOC_SUBSCRIBE_EVENT: return 0;
    case VIDIOC_S_FMT: return 0;
    case VIDIOC_G_FMT: {
        struct v4l2_pix_format_mplane *p = &((struct v4l2_format *)arg)->fmt.pix_mp;
        p->pixelformat = V4L2_PIX_FMT_NV12, p->num_planes = 1;
        p->width = (unsigned)aligned(width, 128), p->height = (unsigned)aligned(height, 32);
        p->plane_fmt[0].bytesperline = p->width;
        return 0;
    }
    case VIDIOC_G_SELECTION: {
        struct v4l2_selection *s = arg;
        s->r = (struct v4l2_rect){0, 0, (unsigned)width, (unsigned)height};
        return 0;
    }
    case VIDIOC_G_CTRL: ((struct v4l2_control *)arg)->value = 4; return 0;
    case VIDIOC_REQBUFS: {
        struct v4l2_requestbuffers *r = arg;
        int q = side(r->type);
        assert(!on[q]);
        buffers[q] = (int)r->count;
        memset(slot[q], 0, sizeof slot[q]);
        waiting[q].count = done[q].count = 0;
        if (q) largest = picture_bytes();
        return 0;
    }
    case VIDIOC_QUERYBUF: {
        struct v4l2_buffer *b = arg;
        b->length = 1;
        b->m.planes[0].length = side(b->type) ? picture_bytes() : 256 << 10;
        b->m.planes[0].m.mem_offset = (unsigned)side(b->type) << 8 | b->index;
        return 0;
    }
    case VIDIOC_QBUF: {
        struct v4l2_buffer *b = arg;
        int q = side(b->type);
        assert((int)b->index < buffers[q]);
        for (int i = 0; i < waiting[q].count; ++i) assert(waiting[q].at[i] != (int)b->index); // Never twice
        slot[q][b->index].when = b->timestamp.tv_sec*1000000LL + b->timestamp.tv_usec;
        slot[q][b->index].flagged = false;
        add(&waiting[q], (int)b->index);
        work();
        return 0;
    }
    case VIDIOC_DQBUF: {
        struct v4l2_buffer *b = arg;
        int q = side(b->type);
        if (broken) return errno = EIO, -1;
        work();
        if (done[q].count <= (q && !stopping && !marked && !paused ? kept_back : 0)) return errno = EAGAIN, -1;
        int i = take(&done[q]);
        b->index = (unsigned)i;
        b->flags = slot[q][i].flagged ? V4L2_BUF_FLAG_LAST : 0;
        b->timestamp = (struct timeval){slot[q][i].when/1000000, slot[q][i].when%1000000};
        b->m.planes[0].bytesused = slot[q][i].bytes;
        return 0;
    }
    case VIDIOC_DQEVENT: {
        struct v4l2_event *e = arg;
        if (!events) return errno = ENOENT, -1;
        --events;
        e->type = V4L2_EVENT_SOURCE_CHANGE;
        e->u.src_change.changes = V4L2_EVENT_SRC_CH_RESOLUTION;
        return 0;
    }
    case VIDIOC_STREAMON: {
        int q = side(*(unsigned *)arg);
        on[q] = true;
        if (q) paused = marked = false;
        return 0;
    }
    case VIDIOC_STREAMOFF: {
        int q = side(*(unsigned *)arg);
        on[q] = false;
        waiting[q].count = done[q].count = 0;
        if (q) marked = false; else stopping = false;
        return 0;
    }
    case VIDIOC_DECODER_CMD: assert(((struct v4l2_decoder_cmd *)arg)->cmd == V4L2_DEC_CMD_STOP); stopping = true; work(); return 0;
    }
    return errno = EINVAL, -1;
}

#define FILM_OPEN chip_open
#define FILM_CLOSE chip_close
#define FILM_IOCTL chip_ioctl
#define FILM_MMAP chip_mmap
#define FILM_POLL chip_poll
#include "../native/flipchat/service/film.c"

static void fresh(void)
{
    assert(!opened);
    width = height = events = kept_back = 0;
    stopping = marked = paused = broken = on[0] = on[1] = false;
    waiting[0].count = waiting[1].count = done[0].count = done[1].count = 0;
}
static bool put(struct film *f, int w, int h, int number)
{
    struct coded c = {(uint16_t)w, (uint16_t)h, (uint16_t)number};
    return film_put(f, (const uint8_t *)&c, sizeof c, number*40000LL);
}
// Plays pictures from, to, as the service does. Hold keeps one on the screen.
static int play(struct film *f, int from, int to, int w, int h, int change_at, int w2, int h2)
{
    struct film_picture p;
    int next = from, seen = from, held = -1, is;
    for (int turn = 0; turn < 1000; ++turn) {
        while (next < to && film_room(f)) { bool second = next >= change_at; assert(put(f, second ? w2 : w, second ? h2 : h, next)); ++next; }
        if (next == to) assert(film_end(f));
        is = film_take(f, 10, &p);
        if (is == 2) break;
        if (is < 0) return -1;
        if (!is) continue;
        bool second = seen >= change_at;
        assert(p.width == (second ? w2 : w) && p.height == (second ? h2 : h) && p.when == seen*40000LL);
        assert(p.luma[0] == (uint8_t)seen && p.luma[(p.height - 1)*p.stride + p.width - 1] == (uint8_t)seen);
        assert(p.chroma[0] == (uint8_t)(255 - seen) && p.chroma[(p.height/2 - 1)*p.stride + p.width - 1] == (uint8_t)(255 - seen));
        if (held >= 0) film_give(f, held);
        held = p.index;
        ++seen;
    }
    assert(is == 2);
    return seen - from;
}

int main(void)
{
    struct film_picture p;
    fresh();
    assert(film_there() && !opened);
    assert(!film_open(4000, 4000) && !film_open(0, 10) && !opened);

    struct film *f = film_open(848, 480);             // A whole film, with pictures held back
    kept_back = 2;
    assert(f && play(f, 0, 100, 848, 480, 1000, 0, 0) == 100);
    film_close(f);

    fresh();
    f = film_open(640, 352);                          // One picture, and none
    assert(play(f, 0, 1, 640, 352, 1000, 0, 0) == 1);
    film_close(f);

    fresh();
    f = film_open(640, 352);                          // Another size in the middle
    assert(play(f, 0, 40, 640, 352, 20, 352, 640) == 40);
    film_close(f);

    fresh();
    f = film_open(640, 352);                          // Jumps: before anything, in the middle and after the end
    assert(film_jump(f));
    for (int i = 0; i < 3; ++i) assert(put(f, 640, 352, i));
    while (!film_take(f, 10, &p)) { }
    assert(film_jump(f));
    assert(play(f, 50, 70, 640, 352, 1000, 0, 0) == 20);
    assert(film_jump(f));
    assert(play(f, 10, 20, 640, 352, 1000, 0, 0) == 10);
    film_close(f);

    fresh();
    f = film_open(640, 352);                          // Too large for its buffer, and a chip that fails
    static uint8_t large[300 << 10];
    assert(!film_put(f, large, sizeof large, 0) && film_take(f, 1, &p) == -1);
    film_close(f);
    fresh();
    f = film_open(640, 352);
    assert(put(f, 640, 352, 0));
    broken = true;
    while ((p.index = film_take(f, 1, &p)) == 0) { }
    assert(p.index == -1 && !film_room(f) && !film_jump(f));
    film_close(f);
    assert(!opened);
    puts("FlipChat film: OK");
}
