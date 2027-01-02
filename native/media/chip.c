// A V4L2 device that takes coded pictures on one side and gives decoded ones on the other.
// As in the kernel's "Memory-to-memory Stateful Video Decoder Interface": sizes come from
// its SOURCE_CHANGE event, and the end from V4L2_DEC_CMD_STOP. The order of the steps is
// that of native/probe/v4l2-decode.c, which the phone's decoder has passed.
#define _GNU_SOURCE
#include "chip.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

enum {
    CODED = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, RAW = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE,
    CODED_BUFFERS = 4, SPARE = 2, BUFFERS_MOST = 32,
    CODED_LEAST = 65536, CODED_MOST = 4 << 20,
    TIMES = 128,                            // More than it can have at once
    WRONG_MOST = 60                         // Pictures in a row that it says are damaged
};
static const unsigned formats[CHIP_CODECS] = { V4L2_PIX_FMT_H264, V4L2_PIX_FMT_VP8, V4L2_PIX_FMT_FWHT };
static const unsigned asks[] = {
    VIDIOC_S_FMT, VIDIOC_G_FMT, VIDIOC_G_SELECTION, VIDIOC_G_CTRL, VIDIOC_REQBUFS, VIDIOC_QUERYBUF, VIDIOC_QBUF, VIDIOC_DQBUF,
    VIDIOC_STREAMON, VIDIOC_STREAMOFF, VIDIOC_SUBSCRIBE_EVENT, VIDIOC_UNSUBSCRIBE_EVENT, VIDIOC_DQEVENT, VIDIOC_DECODER_CMD
};

struct queue {
    unsigned type;
    int count;
    struct { uint8_t *data; size_t size; bool queued; } buffer[BUFFERS_MOST];
    bool on;
};
static int device = -1;
static bool knows[CHIP_CODECS];
static struct queue coded = { .type = CODED }, raw = { .type = RAW };
static size_t stride, rows;                 // Of a picture's buffer
static int left, top, width, height;
static int held;                            // The buffer that the program looks at, or -1
static bool resize, last, ending, stopped;
static int wrong;
static unsigned serial;
static struct { int64_t when, lasts; } times[TIMES];

int chip_asks(const unsigned **numbers)
{
    *numbers = asks;
    return sizeof asks / sizeof *asks;
}

int chip_open(const char *name)
{
    for (int i = 0; i < 64 && device < 0; ++i) {
        char path[64], found[64] = "";
        snprintf(path, sizeof path, "/sys/class/video4linux/video%d/name", i);
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        ssize_t n = read(fd, found, sizeof found - 1);
        close(fd);
        found[n > 0 ? strcspn(found, "\n") : 0] = 0;
        if (strcmp(found, name)) continue;
        snprintf(path, sizeof path, "/dev/video%d", i);
        device = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    }
    for (unsigned i = 0; device >= 0 && i < 64; ++i) {
        struct v4l2_fmtdesc f = { .index = i, .type = CODED };
        if (ioctl(device, VIDIOC_ENUM_FMT, &f)) break;
        for (int k = 0; k < CHIP_CODECS; ++k) knows[k] |= f.pixelformat == formats[k];
    }
    return device;
}

static void release(struct queue *q)
{
    if (q->on) ioctl(device, VIDIOC_STREAMOFF, &q->type);
    for (int i = 0; i < q->count; ++i) if (q->buffer[i].data) munmap(q->buffer[i].data, q->buffer[i].size);
    struct v4l2_requestbuffers none = { .type = q->type, .memory = V4L2_MEMORY_MMAP };
    if (q->count) ioctl(device, VIDIOC_REQBUFS, &none);
    *q = (struct queue){ .type = q->type };
}

static bool allocate(struct queue *q, int count)
{
    struct v4l2_requestbuffers want = { .type = q->type, .memory = V4L2_MEMORY_MMAP, .count = (unsigned)count };
    if (ioctl(device, VIDIOC_REQBUFS, &want) || !want.count) return false;
    q->count = (int)want.count;
    for (int i = 0; i < q->count && i < BUFFERS_MOST; ++i) {
        struct v4l2_plane plane[VIDEO_MAX_PLANES] = {0};
        struct v4l2_buffer b = { .type = q->type, .memory = V4L2_MEMORY_MMAP, .index = (unsigned)i, .m.planes = plane, .length = VIDEO_MAX_PLANES };
        void *at = ioctl(device, VIDIOC_QUERYBUF, &b) || b.length != 1 ? MAP_FAILED :
            mmap(NULL, plane[0].length, q->type == RAW ? PROT_READ : PROT_READ | PROT_WRITE, MAP_SHARED, device, (off_t)plane[0].m.mem_offset);
        if (at == MAP_FAILED) break;
        q->buffer[i].data = at;
        q->buffer[i].size = plane[0].length;
    }
    if (q->count <= BUFFERS_MOST && q->buffer[q->count - 1].data) return true;
    if (q->count > BUFFERS_MOST) q->count = BUFFERS_MOST;
    release(q);
    return false;
}

static bool put(struct queue *q, int i, size_t used, struct timeval when)
{
    struct v4l2_plane plane = { .bytesused = (unsigned)used, .length = (unsigned)q->buffer[i].size };
    struct v4l2_buffer b = { .type = q->type, .memory = V4L2_MEMORY_MMAP, .index = (unsigned)i, .m.planes = &plane, .length = 1, .timestamp = when };
    return q->buffer[i].queued = !ioctl(device, VIDIOC_QBUF, &b);
}

static bool put_all(void)
{
    for (int i = 0; i < raw.count; ++i) if (!raw.buffer[i].queued && !put(&raw, i, 0, (struct timeval){0})) return false;
    return raw.on || (raw.on = !ioctl(device, VIDIOC_STREAMON, &raw.type));
}

// 1 and the buffer's number, 0 if there is none yet, or -1
static int get(struct queue *q, struct v4l2_buffer *b, struct v4l2_plane *plane)
{
    *b = (struct v4l2_buffer){ .type = q->type, .memory = V4L2_MEMORY_MMAP, .m.planes = plane, .length = VIDEO_MAX_PLANES };
    // EPIPE: the last picture was taken already.
    if (ioctl(device, VIDIOC_DQBUF, b)) return errno == EAGAIN || errno == EPIPE || errno == EINTR ? 0 : -1;
    if (b->index >= (unsigned)q->count) return -1;
    q->buffer[b->index].queued = false;
    return 1;
}

static bool changed(void)
{
    struct v4l2_event event;
    bool found = false;
    while (!ioctl(device, VIDIOC_DQEVENT, &event))
        found |= event.type == V4L2_EVENT_SOURCE_CHANGE && event.u.src_change.changes & V4L2_EVENT_SRC_CH_RESOLUTION;
    return found;
}

// For the first size, and again when it changes
static bool make_room(void)
{
    release(&raw);
    held = -1;
    struct v4l2_format f = { .type = RAW };
    struct v4l2_pix_format_mplane *p = &f.fmt.pix_mp;
    if (ioctl(device, VIDIOC_G_FMT, &f)) return false;
    if (p->pixelformat != V4L2_PIX_FMT_NV12) {
        p->pixelformat = V4L2_PIX_FMT_NV12;
        if (ioctl(device, VIDIOC_S_FMT, &f)) return false;
    }
    if (p->pixelformat != V4L2_PIX_FMT_NV12 || p->num_planes != 1) return false;
    // This one takes the single-plane type for both kinds of decoder.
    struct v4l2_selection seen = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .target = V4L2_SEL_TGT_COMPOSE };
    if (ioctl(device, VIDIOC_G_SELECTION, &seen)) return false;
    struct v4l2_control least = { .id = V4L2_CID_MIN_BUFFERS_FOR_CAPTURE };
    if (ioctl(device, VIDIOC_G_CTRL, &least) || least.value < 1) least.value = 4;
    if (least.value > BUFFERS_MOST - SPARE) return false;
    stride = p->plane_fmt[0].bytesperline;
    rows = p->height;
    left = seen.r.left, top = seen.r.top, width = (int)seen.r.width, height = (int)seen.r.height;
    if (left < 0 || top < 0 || width < 2 || height < 2 || left & 1 || top & 1 || width > 4096 || height > 4096 ||
        (size_t)(left + width) > stride || (size_t)(top + height) > rows || stride > 8192 || rows > 8192 ||
        !allocate(&raw, least.value + SPARE)) return false;
    for (int i = 0; i < raw.count; ++i) if (raw.buffer[i].size < stride * rows * 3 / 2) return false;
    return put_all();
}

bool chip_start(enum chip_codec codec, int w, int h)
{
    if (device < 0 || !knows[codec]) return false;
    chip_stop();
    struct v4l2_event_subscription changes = { .type = V4L2_EVENT_SOURCE_CHANGE };
    struct v4l2_format f = { .type = CODED };
    struct v4l2_pix_format_mplane *p = &f.fmt.pix_mp;
    int64_t room = (int64_t)w * h * 3 / 4;
    p->pixelformat = formats[codec];
    p->width = (unsigned)w;
    p->height = (unsigned)h;
    p->num_planes = 1;
    p->plane_fmt[0].sizeimage = room < CODED_LEAST ? CODED_LEAST : room > CODED_MOST ? CODED_MOST : (unsigned)room;
    // It answers with the nearest size that it can do. Some round that up a little.
    return !ioctl(device, VIDIOC_SUBSCRIBE_EVENT, &changes) && !ioctl(device, VIDIOC_S_FMT, &f) && p->pixelformat == formats[codec] &&
        p->width >= (unsigned)w && p->width < (unsigned)w + 32 && p->height >= (unsigned)h && p->height < (unsigned)h + 32 &&
        allocate(&coded, CODED_BUFFERS);
}

static int empty(void)
{
    for (int i = 0; i < coded.count; ++i) if (!coded.buffer[i].queued) return i;
    return -1;
}

bool chip_room(void)
{
    struct v4l2_plane plane[VIDEO_MAX_PLANES];
    struct v4l2_buffer b;
    while (coded.on && get(&coded, &b, plane) > 0) {}
    return empty() >= 0;
}

bool chip_give(const void *data, size_t size, int64_t when, int64_t lasts)
{
    int i = empty();
    if (i < 0 || !size || size > coded.buffer[i].size) return false;
    memcpy(coded.buffer[i].data, data, size);
    // The device only hands this number on to the picture. GStreamer counts seconds too.
    serial = serial % 1000000 + 1;
    times[serial % TIMES].when = when;
    times[serial % TIMES].lasts = lasts;
    if (!put(&coded, i, size, (struct timeval){ .tv_sec = (time_t)serial })) return false;
    return coded.on || (coded.on = !ioctl(device, VIDIOC_STREAMON, &coded.type));
}

// It only hears this once its pictures have room.
static bool tell_end(void)
{
    struct v4l2_decoder_cmd stop = { .cmd = V4L2_DEC_CMD_STOP };
    if (!ending || stopped || !raw.on) return true;
    return stopped = !ioctl(device, VIDIOC_DECODER_CMD, &stop);
}

bool chip_end(void)
{
    ending = true;
    return tell_end();
}

void chip_back(void)
{
    if (held >= 0 && !last) put(&raw, held, 0, (struct timeval){0});
    held = -1;
}

enum chip_said chip_take(struct chip_picture *p)
{
    chip_back();
    for (;;) {
        resize |= changed();
        // At a new size the pictures of the old one come first, and the last of them is marked.
        if (resize && (!raw.on || last)) {
            resize = last = false;
            if (!make_room() || !tell_end()) return CHIP_FAILED;
        }
        if (last) return stopped ? CHIP_OVER : CHIP_NOTHING;
        // After a jump some decoders announce their size again with the first data, and
        // then their old pictures are of no use. So these only go on after that.
        if (!raw.on && (!raw.count || !coded.on)) return CHIP_NOTHING;
        if (!raw.on && (!put_all() || !tell_end())) return CHIP_FAILED;
        struct v4l2_plane plane[VIDEO_MAX_PLANES];
        struct v4l2_buffer b;
        int got = get(&raw, &b, plane);
        if (got <= 0) return got ? CHIP_FAILED : CHIP_NOTHING;
        int i = (int)b.index;
        last = b.flags & V4L2_BUF_FLAG_LAST;
        if (!plane[0].bytesused) {
            if (!last && !put(&raw, i, 0, (struct timeval){0})) return CHIP_FAILED;
            continue;
        }
        if (b.flags & V4L2_BUF_FLAG_ERROR) {
            if (++wrong > WRONG_MOST || (!last && !put(&raw, i, 0, (struct timeval){0}))) return CHIP_FAILED;
            continue;
        }
        wrong = 0;
        held = i;
        const uint8_t *at = raw.buffer[i].data;
        unsigned number = (unsigned)b.timestamp.tv_sec % TIMES;
        *p = (struct chip_picture){
            .luma = at + (size_t)top * stride + (size_t)left, .chroma = at + stride * rows + (size_t)(top / 2) * stride + (size_t)left,
            .stride = (int)stride, .w = width, .h = height, .when = times[number].when, .lasts = times[number].lasts
        };
        return CHIP_PICTURE;
    }
}

void chip_wait(int ms)
{
    struct pollfd p = { .fd = device, .events = (short)(POLLPRI | (raw.on && !last ? POLLIN : 0) | (coded.on && !ending ? POLLOUT : 0)) };
    // It says so at once if nothing is on its way.
    if (poll(&p, 1, ms) > 0 && p.revents & POLLERR) poll(NULL, 0, ms < 5 ? ms : 5);
}

bool chip_jump(void)
{
    if ((coded.on && ioctl(device, VIDIOC_STREAMOFF, &coded.type)) || (raw.on && ioctl(device, VIDIOC_STREAMOFF, &raw.type))) return false;
    for (int i = 0; i < coded.count; ++i) coded.buffer[i].queued = false;
    for (int i = 0; i < raw.count; ++i) raw.buffer[i].queued = false;
    coded.on = raw.on = last = ending = stopped = false;
    held = -1;
    wrong = 0;
    return true;
}

void chip_stop(void)
{
    if (device < 0) return;
    release(&raw);
    release(&coded);
    struct v4l2_event_subscription changes = { .type = V4L2_EVENT_SOURCE_CHANGE };
    ioctl(device, VIDIOC_UNSUBSCRIBE_EVENT, &changes);
    resize = last = ending = stopped = false;
    held = -1;
    wrong = 0;
}
