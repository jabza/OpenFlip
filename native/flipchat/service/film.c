// Follows "Memory-to-memory Stateful Video Decoder Interface" of the kernel.
#define _GNU_SOURCE
#include "film.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

// The test puts its own chip behind these.
#ifndef FILM_OPEN
#define FILM_OPEN open
#define FILM_CLOSE close
#define FILM_IOCTL ioctl
#define FILM_MMAP mmap
#define FILM_POLL poll
#endif

enum { CODED = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, RAW = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE };
enum { MOST = 32, CODED_BUFFERS = 4 };

struct queue {
    unsigned type, count;
    struct { uint8_t *data; unsigned bytes; bool queued; } buffer[MOST];
    bool streaming;
};

struct film {
    int fd;
    struct queue coded, raw;
    unsigned stride, rows, left, top, width, height;
    bool resize, last, ending, failed;
};

static bool fail(struct film *f, const char *what)
{
    if (!f->failed) fprintf(stderr, "film: %s: %s\n", what, strerror(errno));
    f->failed = true;
    return false;
}

static int find(void)
{
    for (int i = 0; i < 64; ++i) {
        char node[32];
        snprintf(node, sizeof node, "/dev/video%d", i);
        int fd = FILM_OPEN(node, O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        for (unsigned n = 0; n < 64; ++n) {
            struct v4l2_fmtdesc format = {.index = n, .type = CODED};
            if (FILM_IOCTL(fd, VIDIOC_ENUM_FMT, &format)) break;
            if (format.pixelformat == V4L2_PIX_FMT_H264) return fd;
        }
        FILM_CLOSE(fd);
    }
    return -1;
}

bool film_there(void)
{
    int fd = find();
    if (fd >= 0) FILM_CLOSE(fd);
    return fd >= 0;
}

static void release(struct film *f, struct queue *q)
{
    if (q->streaming) FILM_IOCTL(f->fd, VIDIOC_STREAMOFF, &q->type);
    for (unsigned i = 0; i < q->count; ++i)
        if (q->buffer[i].data) munmap(q->buffer[i].data, q->buffer[i].bytes);
    struct v4l2_requestbuffers none = {.type = q->type, .memory = V4L2_MEMORY_MMAP};
    if (q->count) FILM_IOCTL(f->fd, VIDIOC_REQBUFS, &none);
    unsigned type = q->type;
    memset(q, 0, sizeof *q);
    q->type = type;
}

static bool allocate(struct film *f, struct queue *q, unsigned count)
{
    struct v4l2_requestbuffers request = {.type = q->type, .memory = V4L2_MEMORY_MMAP, .count = count};
    if (FILM_IOCTL(f->fd, VIDIOC_REQBUFS, &request)) return fail(f, "buffers");
    if (!request.count || request.count > MOST) return errno = EOVERFLOW, fail(f, "buffer count");
    q->count = request.count;
    for (unsigned i = 0; i < q->count; ++i) {
        struct v4l2_plane plane[VIDEO_MAX_PLANES] = {0};
        struct v4l2_buffer b = {.type = q->type, .memory = V4L2_MEMORY_MMAP, .index = i, .m.planes = plane, .length = VIDEO_MAX_PLANES};
        if (FILM_IOCTL(f->fd, VIDIOC_QUERYBUF, &b) || b.length != 1) return fail(f, "buffer layout");
        void *data = FILM_MMAP(NULL, plane[0].length, PROT_READ | PROT_WRITE, MAP_SHARED, f->fd, plane[0].m.mem_offset);
        if (data == MAP_FAILED) return fail(f, "buffer map");
        q->buffer[i].data = data;
        q->buffer[i].bytes = plane[0].length;
    }
    return true;
}

static bool enqueue(struct film *f, struct queue *q, unsigned index, unsigned used, int64_t when)
{
    struct v4l2_plane plane = {.bytesused = used, .length = q->buffer[index].bytes};
    struct v4l2_buffer b = {.type = q->type, .memory = V4L2_MEMORY_MMAP, .index = index, .m.planes = &plane, .length = 1,
                            .timestamp = {when / 1000000, when % 1000000}};
    if (FILM_IOCTL(f->fd, VIDIOC_QBUF, &b)) return fail(f, "queue");
    return q->buffer[index].queued = true;
}

static bool stream(struct film *f, struct queue *q)
{
    if (FILM_IOCTL(f->fd, VIDIOC_STREAMON, &q->type)) return fail(f, "start");
    return q->streaming = true;
}

// For the first size, and again when it changes.
static bool setup_pictures(struct film *f)
{
    release(f, &f->raw);
    struct v4l2_format format = {.type = RAW};
    if (FILM_IOCTL(f->fd, VIDIOC_G_FMT, &format)) return fail(f, "picture format");
    struct v4l2_pix_format_mplane *p = &format.fmt.pix_mp;
    if (p->pixelformat != V4L2_PIX_FMT_NV12) {
        p->pixelformat = V4L2_PIX_FMT_NV12;
        if (FILM_IOCTL(f->fd, VIDIOC_S_FMT, &format)) return fail(f, "choose NV12");
    }
    if (p->pixelformat != V4L2_PIX_FMT_NV12 || p->num_planes != 1) return errno = ENOTSUP, fail(f, "NV12 in one plane");
    f->stride = p->plane_fmt[0].bytesperline;
    f->rows = p->height;
    struct v4l2_selection visible = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .target = V4L2_SEL_TGT_COMPOSE};
    if (FILM_IOCTL(f->fd, VIDIOC_G_SELECTION, &visible) || visible.r.left < 0 || visible.r.top < 0) return fail(f, "visible part");
    f->left = visible.r.left, f->top = visible.r.top;
    f->width = visible.r.width, f->height = visible.r.height;
    struct v4l2_control least = {.id = V4L2_CID_MIN_BUFFERS_FOR_CAPTURE};
    if (FILM_IOCTL(f->fd, VIDIOC_G_CTRL, &least) || least.value < 1) least.value = 4;
    unsigned count = least.value + 3; // One is on its way to the screen.
    if (!allocate(f, &f->raw, count > MOST ? MOST : count)) return false;
    if (!f->width || !f->height || f->stride > 8192 || f->rows > 8192 || f->raw.buffer[0].bytes < f->stride * f->rows * 3 / 2 ||
        f->left + f->width > f->stride || f->top + f->height > f->rows || f->left & 1 || f->top & 1) return errno = ERANGE, fail(f, "picture size");
    for (unsigned i = 0; i < f->raw.count; ++i)
        if (!enqueue(f, &f->raw, i, 0, 0)) return false;
    return stream(f, &f->raw);
}

static bool changed(struct film *f)
{
    struct v4l2_event event;
    bool found = false;
    while (!FILM_IOCTL(f->fd, VIDIOC_DQEVENT, &event))
        if (event.type == V4L2_EVENT_SOURCE_CHANGE && event.u.src_change.changes & V4L2_EVENT_SRC_CH_RESOLUTION) found = true;
    return found;
}

struct film *film_open(int width, int height)
{
    if (width < 16 || height < 16 || width > 1920 || height > 1920 || width * height > 1920 * 1088) return NULL;
    struct film *f = calloc(1, sizeof *f);
    if (!f) return NULL;
    f->fd = find();
    f->coded.type = CODED, f->raw.type = RAW;
    struct v4l2_event_subscription changes = {.type = V4L2_EVENT_SOURCE_CHANGE};
    struct v4l2_format format = {.type = CODED};
    struct v4l2_pix_format_mplane *p = &format.fmt.pix_mp;
    p->pixelformat = V4L2_PIX_FMT_H264;
    p->width = width, p->height = height, p->num_planes = 1;
    unsigned most = width * height * 3 / 4;
    p->plane_fmt[0].sizeimage = most < 256 << 10 ? 256 << 10 : most;
    if (f->fd >= 0 && !FILM_IOCTL(f->fd, VIDIOC_SUBSCRIBE_EVENT, &changes) && !FILM_IOCTL(f->fd, VIDIOC_S_FMT, &format) &&
        p->pixelformat == V4L2_PIX_FMT_H264 && allocate(f, &f->coded, CODED_BUFFERS) && stream(f, &f->coded)) return f;
    if (f->fd >= 0) film_close(f); else free(f);
    return NULL;
}

void film_close(struct film *f)
{
    if (!f) return;
    release(f, &f->raw);
    release(f, &f->coded);
    FILM_CLOSE(f->fd);
    free(f);
}

static int dequeue(struct film *f, struct queue *q, struct v4l2_buffer *b, struct v4l2_plane *plane)
{
    *b = (struct v4l2_buffer){.type = q->type, .memory = V4L2_MEMORY_MMAP, .m.planes = plane, .length = VIDEO_MAX_PLANES};
    if (FILM_IOCTL(f->fd, VIDIOC_DQBUF, b)) {
        if (errno == EAGAIN || errno == EPIPE) return 0; // EPIPE: the last picture was taken already.
        return fail(f, "take"), -1;
    }
    if (b->index >= q->count) return errno = ERANGE, fail(f, "buffer number"), -1;
    q->buffer[b->index].queued = false;
    return 1;
}

static int free_buffer(struct film *f)
{
    struct v4l2_plane plane[VIDEO_MAX_PLANES];
    struct v4l2_buffer b;
    while (dequeue(f, &f->coded, &b, plane) > 0) { }
    for (unsigned i = 0; i < f->coded.count; ++i)
        if (!f->coded.buffer[i].queued) return i;
    return -1;
}

bool film_room(struct film *f) { return !f->failed && !f->ending && free_buffer(f) >= 0; }

bool film_put(struct film *f, const uint8_t *data, unsigned bytes, int64_t when)
{
    int i = free_buffer(f);
    if (i < 0 || f->failed) return false;
    if (bytes > f->coded.buffer[i].bytes) return errno = EFBIG, fail(f, "coded picture");
    memcpy(f->coded.buffer[i].data, data, bytes);
    return enqueue(f, &f->coded, i, bytes, when);
}

bool film_end(struct film *f)
{
    if (f->ending) return true;
    f->ending = true;
    if (!f->raw.streaming) return true; // So short that not even its size is known yet
    struct v4l2_decoder_cmd stop = {.cmd = V4L2_DEC_CMD_STOP};
    return !FILM_IOCTL(f->fd, VIDIOC_DECODER_CMD, &stop) || fail(f, "stop");
}

bool film_jump(struct film *f)
{
    if (f->failed) return false;
    if (FILM_IOCTL(f->fd, VIDIOC_STREAMOFF, &f->coded.type)) return fail(f, "jump");
    for (unsigned i = 0; i < f->coded.count; ++i) f->coded.buffer[i].queued = false;
    f->last = f->ending = false;
    if (f->raw.streaming) {
        if (FILM_IOCTL(f->fd, VIDIOC_STREAMOFF, &f->raw.type)) return fail(f, "jump");
        f->raw.streaming = false;
        if (f->resize || changed(f)) f->resize = false, setup_pictures(f);
        else {
            for (unsigned i = 0; i < f->raw.count; ++i)
                if (!enqueue(f, &f->raw, i, 0, 0)) return false;
            stream(f, &f->raw);
        }
    }
    return !f->failed && stream(f, &f->coded);
}

int film_take(struct film *f, int timeout, struct film_picture *out)
{
    if (f->failed) return -1;
    struct pollfd p = {.fd = f->fd, .events = POLLPRI | (f->raw.streaming ? POLLIN : 0)};
    if (FILM_POLL(&p, 1, timeout) < 0 && errno != EINTR) return fail(f, "poll"), -1;
    f->resize |= changed(f);
    if (f->resize && !f->raw.streaming) {
        f->resize = false;
        if (!setup_pictures(f)) return -1;
        if (f->ending) f->ending = false, film_end(f);
    }
    if (!f->raw.streaming) return 0;
    struct v4l2_plane plane[VIDEO_MAX_PLANES];
    struct v4l2_buffer b;
    int got = f->last ? 0 : dequeue(f, &f->raw, &b, plane);
    if (got < 0) return -1;
    if (got) {
        f->last = b.flags & V4L2_BUF_FLAG_LAST;
        if (plane[0].bytesused && !(b.flags & V4L2_BUF_FLAG_ERROR)) {
            const uint8_t *base = f->raw.buffer[b.index].data;
            *out = (struct film_picture){
                .luma = base + f->top * f->stride + f->left, .chroma = base + f->stride * f->rows + f->top / 2 * f->stride + f->left,
                .stride = f->stride, .width = f->width, .height = f->height, .index = b.index,
                .when = b.timestamp.tv_sec * 1000000LL + b.timestamp.tv_usec,
            };
            return 1;
        }
        if (!f->last && !enqueue(f, &f->raw, b.index, 0, 0)) return -1;
    }
    if (f->last) {
        // Either the end, or the last picture of the old size
        if (f->resize || changed(f)) {
            f->resize = f->last = false;
            return setup_pictures(f) ? 0 : -1;
        }
        if (f->ending) return 2;
    }
    return 0;
}

void film_give(struct film *f, int index)
{
    if (index < 0 || (unsigned)index >= f->raw.count || f->raw.buffer[index].queued || !f->raw.streaming || f->last) return;
    enqueue(f, &f->raw, index, 0, 0);
}

// ALSA tells its troubles to stderr, on a line for each step. Missing sound is no surprise.
void sound_quiet(const char *file, int line, const char *function, int error, const char *text, ...)
{
    (void)file, (void)line, (void)function, (void)error, (void)text;
}
