/* Follows "Memory-to-memory Stateful Video Decoder Interface" of the kernel:
 * sizes come from the SOURCE_CHANGE event, an end from V4L2_DEC_CMD_STOP. */
#define _GNU_SOURCE
#include "v4l2-decode.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

enum { CODED = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, RAW = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE };
enum { MAX_BUFFERS = 32, CODED_BUFFERS = 4, QUIET_MS = 3000 };

struct queue {
    unsigned type, count;
    struct { uint8_t *data; unsigned bytes; bool queued; } buffer[MAX_BUFFERS];
    bool streaming;
};

struct decoder {
    int fd;
    struct queue coded, raw;
    unsigned stride, rows;          /* of the buffer */
    unsigned left, top, width, height;
    unsigned buffers;               /* at least so many for pictures */
    struct decode_result result;
};

static int64_t now_us(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000000LL + now.tv_nsec / 1000;
}

uint32_t crc32_update(uint32_t crc, const void *data, unsigned bytes)
{
    static uint32_t table[256];
    if (!table[1])
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t value = i;
            for (int bit = 0; bit < 8; ++bit) value = value >> 1 ^ (value & 1 ? 0xedb88320 : 0);
            table[i] = value;
        }
    crc = ~crc;
    for (const uint8_t *p = data, *end = p + bytes; p < end; ++p) crc = crc >> 8 ^ table[(crc ^ *p) & 255];
    return ~crc;
}

int decoder_open(const char *name, char node[32])
{
    for (int i = 0; i < 64; ++i) {
        char path[64], found[64] = "";
        snprintf(path, sizeof path, "/sys/class/video4linux/video%d/name", i);
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        ssize_t n = read(fd, found, sizeof found - 1);
        close(fd);
        if (n <= 0) continue;
        found[strcspn(found, "\n")] = 0;
        if (strcmp(found, name)) continue;
        snprintf(node, 32, "/dev/video%d", i);
        return open(node, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    }
    errno = ENODEV;
    return -1;
}

void decoder_formats(int fd, bool coded, char *line, unsigned size)
{
    unsigned used = 0;
    line[0] = 0;
    for (unsigned i = 0; i < 64 && used + 6 < size; ++i) {
        struct v4l2_fmtdesc format = {.index = i, .type = coded ? CODED : RAW};
        if (ioctl(fd, VIDIOC_ENUM_FMT, &format)) break;
        uint32_t c = format.pixelformat;
        used += snprintf(line + used, size - used, "%s%c%c%c%c", i ? " " : "", c & 127, c >> 8 & 127,
                         c >> 16 & 127, c >> 24 & 127);
    }
}

bool decoder_has(int fd, uint32_t codec)
{
    for (unsigned i = 0; i < 64; ++i) {
        struct v4l2_fmtdesc format = {.index = i, .type = CODED};
        if (ioctl(fd, VIDIOC_ENUM_FMT, &format)) return false;
        if (format.pixelformat == codec) return true;
    }
    return false;
}

static bool fail(struct decoder *d, const char *what)
{
    if (!d->result.failed[0]) snprintf(d->result.failed, sizeof d->result.failed, "%s: %s", what, strerror(errno));
    return false;
}

static void release(struct decoder *d, struct queue *q)
{
    if (q->streaming) ioctl(d->fd, VIDIOC_STREAMOFF, &q->type);
    for (unsigned i = 0; i < q->count; ++i)
        if (q->buffer[i].data) munmap(q->buffer[i].data, q->buffer[i].bytes);
    struct v4l2_requestbuffers none = {.type = q->type, .memory = V4L2_MEMORY_MMAP};
    if (q->count) ioctl(d->fd, VIDIOC_REQBUFS, &none);
    unsigned type = q->type;
    memset(q, 0, sizeof *q);
    q->type = type;
}

static bool allocate(struct decoder *d, struct queue *q, unsigned count)
{
    struct v4l2_requestbuffers request = {.type = q->type, .memory = V4L2_MEMORY_MMAP, .count = count};
    if (ioctl(d->fd, VIDIOC_REQBUFS, &request)) return fail(d, q->type == RAW ? "picture buffers" : "data buffers");
    q->count = request.count;
    if (!q->count || q->count > MAX_BUFFERS) {
        q->count = 0;
        errno = EOVERFLOW;
        return fail(d, "buffer count");
    }
    for (unsigned i = 0; i < q->count; ++i) {
        struct v4l2_plane plane[VIDEO_MAX_PLANES] = {0};
        struct v4l2_buffer b = {.type = q->type, .memory = V4L2_MEMORY_MMAP, .index = i,
                                .m.planes = plane, .length = VIDEO_MAX_PLANES};
        if (ioctl(d->fd, VIDIOC_QUERYBUF, &b) || b.length != 1) return fail(d, "buffer layout");
        void *data = mmap(NULL, plane[0].length, PROT_READ | PROT_WRITE, MAP_SHARED, d->fd, plane[0].m.mem_offset);
        if (data == MAP_FAILED) return fail(d, "buffer map");
        q->buffer[i].data = data;
        q->buffer[i].bytes = plane[0].length;
    }
    return true;
}

static bool enqueue(struct decoder *d, struct queue *q, unsigned index, unsigned used)
{
    struct v4l2_plane plane = {.bytesused = used, .length = q->buffer[index].bytes};
    struct v4l2_buffer b = {.type = q->type, .memory = V4L2_MEMORY_MMAP, .index = index,
                            .m.planes = &plane, .length = 1};
    if (ioctl(d->fd, VIDIOC_QBUF, &b)) return fail(d, q->type == RAW ? "queue picture" : "queue data");
    return q->buffer[index].queued = true;
}

static bool stream(struct decoder *d, struct queue *q)
{
    if (ioctl(d->fd, VIDIOC_STREAMON, &q->type)) return fail(d, q->type == RAW ? "start pictures" : "start data");
    return q->streaming = true;
}

/* Called for the first size and again when it changes. */
static bool setup_pictures(struct decoder *d)
{
    release(d, &d->raw);
    struct v4l2_format format = {.type = RAW};
    if (ioctl(d->fd, VIDIOC_G_FMT, &format)) return fail(d, "picture format");
    struct v4l2_pix_format_mplane *p = &format.fmt.pix_mp;
    if (p->pixelformat != V4L2_PIX_FMT_NV12) {
        p->pixelformat = V4L2_PIX_FMT_NV12;
        if (ioctl(d->fd, VIDIOC_S_FMT, &format)) return fail(d, "choose NV12");
    }
    if (p->pixelformat != V4L2_PIX_FMT_NV12 || p->num_planes != 1) {
        errno = ENOTSUP;
        return fail(d, "NV12 in one plane");
    }
    d->stride = p->plane_fmt[0].bytesperline;
    d->rows = p->height;
    d->result.coded_width = p->width;
    d->result.coded_height = p->height;
    d->result.stride = d->stride;
    /* This call takes the single-plane type for both kinds of decoder. */
    struct v4l2_selection visible = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .target = V4L2_SEL_TGT_COMPOSE};
    if (ioctl(d->fd, VIDIOC_G_SELECTION, &visible)) return fail(d, "visible part");
    d->left = visible.r.left;
    d->top = visible.r.top;
    d->width = visible.r.width;
    d->height = visible.r.height;
    struct v4l2_control least = {.id = V4L2_CID_MIN_BUFFERS_FOR_CAPTURE};
    if (ioctl(d->fd, VIDIOC_G_CTRL, &least) || least.value < 1) least.value = 4;
    unsigned count = least.value + 2;
    if (count < d->buffers) count = d->buffers;
    if (!allocate(d, &d->raw, count > MAX_BUFFERS ? MAX_BUFFERS : count)) return false;
    d->result.buffers = d->raw.count;
    unsigned need = d->stride * d->rows * 3 / 2;
    if (d->raw.buffer[0].bytes < need || d->left + d->width > d->stride || d->top + d->height > d->rows ||
        d->left & 1 || d->top & 1) {
        errno = ERANGE;
        return fail(d, "picture size");
    }
    for (unsigned i = 0; i < d->raw.count; ++i)
        if (!enqueue(d, &d->raw, i, 0)) return false;
    return stream(d, &d->raw);
}

/* Over the size from the clip, which has to fit into the buffer. */
static bool same(const struct decoder *d, const struct picture *p, const struct clip_unit *want)
{
    uint32_t crc = 0;
    if (d->left + want->width > d->stride || d->top + want->height > d->rows) return false;
    for (unsigned y = 0; y < want->height; ++y) crc = crc32_update(crc, p->luma + y * p->stride, want->width);
    for (unsigned y = 0; y < want->height / 2U; ++y) crc = crc32_update(crc, p->chroma + y * p->stride, want->width);
    return crc == want->crc;
}

static bool changed(struct decoder *d)
{
    struct v4l2_event event;
    bool found = false;
    while (!ioctl(d->fd, VIDIOC_DQEVENT, &event))
        if (event.type == V4L2_EVENT_SOURCE_CHANGE && event.u.src_change.changes & V4L2_EVENT_SRC_CH_RESOLUTION)
            found = true;
    return found;
}

/* After a jump some decoders announce the size once more, and then their old
 * format is void. Venus doesn't. */
static bool resume_pictures(struct decoder *d, bool first)
{
    struct pollfd p = {.fd = d->fd, .events = POLLPRI};
    if (!first) poll(&p, 1, 100);
    if (changed(d)) return setup_pictures(d);
    for (unsigned i = 0; i < d->raw.count; ++i)
        if (!enqueue(d, &d->raw, i, 0)) return false;
    return stream(d, &d->raw);
}

struct position { unsigned unit, shown; const uint8_t *data; bool stopped; };

static bool feed(struct decoder *d, const struct clip_head *head, const struct clip_unit *unit, struct position *at)
{
    for (unsigned i = 0; i < d->coded.count && at->unit < head->units; ++i) {
        if (d->coded.buffer[i].queued) continue;
        unsigned bytes = unit[at->unit].bytes;
        if (bytes > d->coded.buffer[i].bytes) {
            errno = EFBIG;
            return fail(d, "coded picture");
        }
        memcpy(d->coded.buffer[i].data, at->data, bytes);
        if (!enqueue(d, &d->coded, i, bytes)) return false;
        at->data += bytes;
        ++at->unit;
    }
    if (at->unit < head->units || at->stopped || !d->raw.streaming) return true;
    struct v4l2_decoder_cmd stop = {.cmd = V4L2_DEC_CMD_STOP};
    if (ioctl(d->fd, VIDIOC_DECODER_CMD, &stop)) return fail(d, "stop");
    return at->stopped = true;
}

/* 1 for a buffer, 0 for none, -1 for a failure. */
static int dequeue(struct decoder *d, struct queue *q, struct v4l2_buffer *b, struct v4l2_plane *plane)
{
    *b = (struct v4l2_buffer){.type = q->type, .memory = V4L2_MEMORY_MMAP, .m.planes = plane,
                              .length = VIDEO_MAX_PLANES};
    if (ioctl(d->fd, VIDIOC_DQBUF, b)) {
        /* EPIPE: the last picture was taken already. */
        if (errno == EAGAIN || errno == EPIPE) return 0;
        fail(d, q->type == RAW ? "take picture" : "take data");
        return -1;
    }
    q->buffer[b->index].queued = false;
    return 1;
}

struct decode_result decode_clip(int fd, const void *clip, uint64_t bytes, const struct decode_options *o)
{
    struct decoder d = {.fd = fd, .coded.type = CODED, .raw.type = RAW, .buffers = o->buffers};
    const struct clip_head *head = clip;
    const struct clip_unit *unit = (const void *)(head + 1);
    uint64_t need = sizeof *head;
    unsigned largest = 0;
    bool valid = bytes >= sizeof *head && !memcmp(head->magic, "OFV1", 4) && head->units && head->units < 10000 &&
                 bytes >= (need += head->units * sizeof *unit);
    for (unsigned i = 0; valid && i < head->units; ++i) {
        need += unit[i].bytes;
        if (unit[i].bytes > largest) largest = unit[i].bytes;
    }
    if (!valid || need != bytes) {
        errno = EBADMSG;
        fail(&d, "clip");
        return d.result;
    }
    const uint8_t *data = (const void *)(unit + head->units);
    struct position at = {.data = data};
    bool resize = false, last = false, done = false;
    unsigned restarted = 0, restarts = !o->restart_at ? 0 : o->restarts ? o->restarts : 1;
    int64_t start = now_us(), quiet = start + QUIET_MS * 1000LL;

    struct v4l2_event_subscription changes = {.type = V4L2_EVENT_SOURCE_CHANGE};
    struct v4l2_format format = {.type = CODED};
    struct v4l2_pix_format_mplane *p = &format.fmt.pix_mp;
    p->pixelformat = head->codec;
    p->width = head->width;
    p->height = head->height;
    p->num_planes = 1;
    p->plane_fmt[0].sizeimage = largest > 65536 ? largest : 65536;
    if (ioctl(fd, VIDIOC_SUBSCRIBE_EVENT, &changes)) fail(&d, "events");
    else if (ioctl(fd, VIDIOC_S_FMT, &format)) fail(&d, "codec");
    else if (p->pixelformat != head->codec) {
        errno = ENOTSUP;
        fail(&d, "codec");
    } else if (allocate(&d, &d.coded, CODED_BUFFERS) && feed(&d, head, unit, &at)) stream(&d, &d.coded);

    while (!done && !d.result.failed[0]) {
        struct pollfd p = {.fd = fd, .events = POLLPRI | (d.raw.streaming ? POLLIN : 0) |
                                               (at.unit < head->units ? POLLOUT : 0)};
        int rc = poll(&p, 1, 200);
        if (rc < 0 && errno != EINTR) { fail(&d, "poll"); break; }
        if (o->alive) o->alive();
        if (now_us() > quiet) {
            errno = ETIMEDOUT;
            fail(&d, "no picture");
            break;
        }
        if (rc <= 0) continue;
        if (p.revents & POLLPRI) {
            resize |= changed(&d);
            if (resize && !d.raw.streaming) {
                resize = false;
                if (!setup_pictures(&d)) break;
            }
        }
        struct v4l2_plane plane[VIDEO_MAX_PLANES];
        struct v4l2_buffer b;
        while ((rc = dequeue(&d, &d.coded, &b, plane)) > 0) quiet = now_us() + QUIET_MS * 1000LL;
        if (rc < 0) break;
        while (d.raw.streaming && !last && (rc = dequeue(&d, &d.raw, &b, plane)) > 0) {
            quiet = now_us() + QUIET_MS * 1000LL;
            last = b.flags & V4L2_BUF_FLAG_LAST;
            if (plane[0].bytesused) {
                const uint8_t *base = d.raw.buffer[b.index].data;
                struct picture shown = {
                    .luma = base + d.top * d.stride + d.left,
                    .chroma = base + d.stride * d.rows + d.top / 2 * d.stride + d.left,
                    .stride = d.stride, .width = d.width, .height = d.height, .number = at.shown,
                };
                if (!at.shown && !restarted) d.result.first_ms = (now_us() - start) / 1000;
                const struct clip_unit *want = at.shown < head->units ? unit + at.shown : NULL;
                if (!want || b.flags & V4L2_BUF_FLAG_ERROR || (o->verify && !same(&d, &shown, want))) {
                    if (!d.result.wrong++) d.result.first_wrong = at.shown;
                }
                if (want && (want->width != d.width || want->height != d.height)) ++d.result.other_size;
                if (o->show) o->show(o->context, &shown);
                ++at.shown;
                ++d.result.pictures;
            }
            if (restarted < restarts && at.shown + restarted >= o->restart_at) {
                /* A jump in the player: throw everything away and begin with a key picture. */
                ++restarted;
                last = resize = d.raw.streaming = false;
                if (ioctl(fd, VIDIOC_STREAMOFF, &d.coded.type) || ioctl(fd, VIDIOC_STREAMOFF, &d.raw.type)) {
                    fail(&d, "jump");
                    break;
                }
                for (unsigned i = 0; i < d.coded.count; ++i) d.coded.buffer[i].queued = false;
                at = (struct position){.data = data};
                if (o->pictures_first && !resume_pictures(&d, true)) break;
                if (!feed(&d, head, unit, &at) || !stream(&d, &d.coded)) break;
                if (!o->pictures_first && !resume_pictures(&d, false)) break;
                continue;
            }
            if (!last && !enqueue(&d, &d.raw, b.index, 0)) break;
        }
        if (rc < 0 || d.result.failed[0]) break;
        if (last) {
            /* Either the end or the last picture of the old size. The event
             * may come just after it. */
            if (resize || changed(&d)) {
                resize = last = false;
                ++d.result.changes;
                if (!setup_pictures(&d)) break;
            } else if (at.stopped || at.unit == head->units) done = true;
        }
        if (!done && !feed(&d, head, unit, &at)) break;
    }
    d.result.total_ms = (now_us() - start) / 1000;
    release(&d, &d.raw);
    release(&d, &d.coded);
    ioctl(fd, VIDIOC_UNSUBSCRIBE_EVENT, &changes);
    return d.result;
}
