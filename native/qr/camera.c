// User-initiated, local-only capture. Never probe arbitrary /dev/video* nodes.
#define _POSIX_C_SOURCE 200809L
#include "internal.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>
#include <linux/videodev2.h>

#ifndef QR_VIDEO_CLASS
#define QR_VIDEO_CLASS "/sys/class/video4linux"
#endif
#ifndef QR_VIDEO_DEV
#define QR_VIDEO_DEV "/dev"
#endif
#ifndef QR_NOKIA_DEVICE
#define QR_NOKIA_DEVICE "/sys/devices/platform/msm8905-cam"
#endif

enum { BUFFERS = 4, MAX_NODE = 64, MAX_BUFFER = 4 * 1024 * 1024,
       LOOK_MS = 250, // from one look for a code to the next. The view goes on meanwhile
       RAW_W = 800, RAW_H = 600, GREY_BYTES = RAW_W * RAW_H, RGB_BYTES = GREY_BYTES * 3,
       VIEW_W = 240, VIEW_H = 320, VIEW_BYTES = VIEW_W * VIEW_H * 2 };
struct qr_camera {
    int fd;
    enum v4l2_buf_type type;
    bool streaming, preview, nokia, quick;
    unsigned width, height, stride, step, offset, count;
    struct { void *base; size_t size; } maps[BUFFERS];
    uint8_t *luma;
    struct quirc *reader;
    struct nokia_worker *worker;
};

static bool attr(int dir, const char *name, char value[64])
{
    int fd = openat(dir, name, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0) return false;
    ssize_t n = read(fd, value, 64);
    close(fd);
    if (n < 2 || n >= 64 || value[n - 1] != '\n' || memchr(value, 0, n)) return false;
    value[n - 1] = 0;
    return true;
}

// Match the driver in sysfs before opening a device. The camera subsystem
// publishes VFE capture and raw interfaces. USB metadata is a separate node.
static const char *camera_driver(int dir)
{
    char path[PATH_MAX], value[64];
    ssize_t size = readlinkat(dir, "device/driver", path, sizeof path);
    // The Nokia module creates a platform device without binding a driver.
    // Require its exact sysfs parent, regardless of relative symlink spelling.
    if (size < 0 && errno == ENOENT && attr(dir, "name", value) &&
        !strcmp(value, "msm8905-cam") && attr(dir, "index", value) && !strcmp(value, "0")) {
        struct stat node, expected;
        if (!fstatat(dir, "device", &node, 0) && !stat(QR_NOKIA_DEVICE, &expected) &&
            S_ISDIR(node.st_mode) && node.st_dev == expected.st_dev &&
            node.st_ino == expected.st_ino) return "msm8905-cam";
    }
    if (size <= 0 || size >= (ssize_t)sizeof path) return NULL;
    path[size] = 0;
    const char *name = strrchr(path, '/');
    if (!name) return NULL;
    if (!strcmp(name, "/qcom-camss") && attr(dir, "name", value) &&
        !strncmp(value, "msm_vfe", 7)) {
        const char *p = value + 7;
        size_t n = strspn(p, "0123456789");
        if (!n || strncmp(p + n, "_video", 6)) return NULL;
        p += n + 6;
        if (*p && !p[strspn(p, "0123456789")]) return "qcom-camss";
    }
    if (!strcmp(name, "/uvcvideo") && attr(dir, "index", value) && !strcmp(value, "0"))
        return "uvcvideo";
    return NULL;
}

static bool capture_caps(struct qr_camera *c, const char *driver, const struct v4l2_capability *caps)
{
    if (strncmp((const char *)caps->driver, driver, sizeof caps->driver)) return false;
    unsigned flags = caps->capabilities & V4L2_CAP_DEVICE_CAPS ? caps->device_caps : caps->capabilities;
    if (!(flags & V4L2_CAP_STREAMING) || flags & (V4L2_CAP_VIDEO_M2M | V4L2_CAP_VIDEO_M2M_MPLANE |
        V4L2_CAP_VIDEO_OUTPUT | V4L2_CAP_VIDEO_OUTPUT_MPLANE | V4L2_CAP_META_CAPTURE)) return false;
    if (flags & V4L2_CAP_VIDEO_CAPTURE) c->type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    else if (flags & V4L2_CAP_VIDEO_CAPTURE_MPLANE) c->type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    else return false;
    c->nokia = !strcmp(driver, "msm8905-cam");
    return !c->nokia || (c->type == V4L2_BUF_TYPE_VIDEO_CAPTURE &&
        !strncmp((const char *)caps->bus_info, "platform:msm8905-cam", sizeof caps->bus_info));
}

static bool open_node(struct qr_camera *c, unsigned index)
{
    char path[256], dev[64];
    snprintf(path, sizeof path, QR_VIDEO_CLASS "/video%u", index);
    int dir = open(path, O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    if (dir < 0) return false;
    const char *driver = camera_driver(dir);
    bool eligible = driver && attr(dir, "dev", dev);
    close(dir);
    if (!eligible) return false;
    snprintf(path, sizeof path, QR_VIDEO_DEV "/video%u", index);
    struct stat st;
    if (lstat(path, &st) || !S_ISCHR(st.st_mode) || major(st.st_rdev) != 81) return false;
    char expected[64];
    snprintf(expected, sizeof expected, "%u:%u", major(st.st_rdev), minor(st.st_rdev));
    if (strcmp(dev, expected)) return false;
    c->fd = open(path, O_RDWR | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
    struct stat opened;
    struct v4l2_capability caps = {0};
    return c->fd >= 0 && !fstat(c->fd, &opened) && S_ISCHR(opened.st_mode) &&
        opened.st_rdev == st.st_rdev && !ioctl(c->fd, VIDIOC_QUERYCAP, &caps) &&
        capture_caps(c, driver, &caps);
}

static bool set_format(struct qr_camera *c, unsigned fourcc)
{
    struct v4l2_format fmt = { .type = c->type };
    bool multi = V4L2_TYPE_IS_MULTIPLANAR(c->type);
    if (multi) {
        fmt.fmt.pix_mp.width = 640;
        fmt.fmt.pix_mp.height = 480;
        fmt.fmt.pix_mp.pixelformat = fourcc;
    } else {
        fmt.fmt.pix.width = 640;
        fmt.fmt.pix.height = 480;
        fmt.fmt.pix.pixelformat = fourcc;
    }
    if (ioctl(c->fd, fourcc ? VIDIOC_S_FMT : VIDIOC_G_FMT, &fmt)) return false;
    if (multi && fmt.fmt.pix_mp.num_planes != 1) return false;
    c->width = multi ? fmt.fmt.pix_mp.width : fmt.fmt.pix.width;
    c->height = multi ? fmt.fmt.pix_mp.height : fmt.fmt.pix.height;
    c->stride = multi ? fmt.fmt.pix_mp.plane_fmt[0].bytesperline : fmt.fmt.pix.bytesperline;
    if (!qr_dimensions(c->width, c->height)) return false;
    fourcc = multi ? fmt.fmt.pix_mp.pixelformat : fmt.fmt.pix.pixelformat;
    if (c->nokia)
        return !multi && fourcc == V4L2_PIX_FMT_RGB24 && c->width == RAW_W &&
               c->height == RAW_H && c->stride == RAW_W * 3 && fmt.fmt.pix.sizeimage == RGB_BYTES;
    switch (fourcc) {
    case V4L2_PIX_FMT_GREY: case V4L2_PIX_FMT_NV12: case V4L2_PIX_FMT_NV21:
    case V4L2_PIX_FMT_NV16: case V4L2_PIX_FMT_NV61: case V4L2_PIX_FMT_YUV420:
        c->step = 1; c->offset = 0; break;
    case V4L2_PIX_FMT_YUYV: case V4L2_PIX_FMT_YVYU:
        c->step = 2; c->offset = 0; break;
    case V4L2_PIX_FMT_UYVY: case V4L2_PIX_FMT_VYUY:
        c->step = 2; c->offset = 1; break;
    default: return false;
    }
    return c->stride >= c->width * c->step && c->stride <= MAX_BUFFER / c->height;
}

// The handset's driver makes the upright view itself, with room behind it for
// a grey picture. The one for the RAM tests answers with its RGB24.
static bool quick_format(struct qr_camera *c)
{
    struct v4l2_format fmt = { .type = c->type };
    struct v4l2_pix_format *pix = &fmt.fmt.pix;
    pix->width = VIEW_W;
    pix->height = VIEW_H;
    pix->pixelformat = V4L2_PIX_FMT_RGB565;
    if (ioctl(c->fd, VIDIOC_S_FMT, &fmt) || pix->pixelformat != V4L2_PIX_FMT_RGB565 || pix->width != VIEW_W ||
        pix->height != VIEW_H || pix->bytesperline != VIEW_W * 2 || pix->sizeimage != VIEW_BYTES + GREY_BYTES) return false;
    c->width = VIEW_W;
    c->height = VIEW_H;
    c->stride = VIEW_W * 2;
    return true;
}

static struct v4l2_buffer buffer(const struct qr_camera *c, struct v4l2_plane *plane)
{
    struct v4l2_buffer b = { .type = c->type, .memory = V4L2_MEMORY_MMAP };
    if (V4L2_TYPE_IS_MULTIPLANAR(c->type)) {
        b.length = 1;
        b.m.planes = plane;
    }
    return b;
}

static struct quirc *reader_new(unsigned w, unsigned h)
{
    struct quirc *reader = quirc_new();
    if (!reader || !quirc_resize(reader, w, h)) return reader;
    quirc_destroy(reader);
    return NULL;
}

// Nokia's poll always reports ready. Both STREAMON and DQBUF sleep, even with
// O_NONBLOCK. So one thread owns the camera, and takes the next picture when
// the UI has taken the last. Another one looks for a code in the newest
// picture, on the other processor, while the view goes on.
struct nokia_worker {
    pthread_t camera, reader;
    pthread_mutex_t lock;
    pthread_cond_t changed;
    int event; // readable when there's something for the UI
    bool stop, requested, fresh, failed, decode, grey;
    // The camera thread fills `full` while IDLE, the reader has it after that.
    enum { READER_IDLE, READER_GIVEN, READER_FOUND } state;
    struct quirc *full, *half;
    uint16_t *back_color, *color;
    unsigned gain;
    uint8_t tone[256];
    int64_t look; // when the reader may have another picture. Only for the camera thread
    struct qr_result result;
};

// A quarter of the pixels is enough for most codes, and takes a fifth of the
// time. What can't be read in there gets a second look at full size.
static int nokia_read(struct nokia_worker *n, struct qr_result *out)
{
    const uint8_t *from = quirc_begin(n->full, NULL, NULL);
    uint8_t *to = quirc_begin(n->half, NULL, NULL);
    for (unsigned y = 0; y < RAW_H; y += 2, from += RAW_W)
        for (unsigned x = 0; x < RAW_W; x += 2, from += 2)
            *to++ = (uint8_t)((from[0] + from[1] + from[RAW_W] + from[RAW_W + 1] + 2) >> 2);
    int found = qr_read(n->half, out);
    if (!found) return qr_read(n->full, out);
    qr_erase(quirc_begin(n->full, NULL, NULL), GREY_BYTES);
    return found;
}

// In the order of the camera's rows. A code may stand any way up.
static void grey_from_rgb(const uint8_t *rgb, uint8_t *grey)
{
    for (unsigned i = GREY_BYTES; i--; rgb += 3)
        *grey++ = (uint8_t)((77u * rgb[0] + 150u * rgb[1] + 29u * rgb[2] + 128u) >> 8);
}

// Lift a dim scanner view towards a fairly dark average, over a few frames so
// it doesn't flicker. Black and white stay put, so nothing clips. Only what is
// shown changes. Decoding reads the camera's own levels.
static void scanner_tone(struct nokia_worker *n, const uint8_t *rgb)
{
    enum { TARGET = 95, MOST = 4 * 256, STEP = 8 };
    unsigned sum = 0;
    for (unsigned y = 0; y < RAW_H; y += STEP)
        for (unsigned x = 0; x < RAW_W; x += STEP) {
            const uint8_t *p = rgb + (y * RAW_W + x) * 3;
            sum += (77u * p[0] + 150u * p[1] + 29u * p[2] + 128u) >> 8;
        }
    unsigned mean = sum / ((RAW_H / STEP) * (RAW_W / STEP));
    unsigned want = mean ? 256u * TARGET * (255 - mean) / (mean * (255 - TARGET)) : MOST;
    want = want < 256 ? 256 : want > MOST ? MOST : want;
    n->gain = n->gain ? (n->gain * 3 + want + 2) / 4 : want;
    for (unsigned i = 0; i < 256; ++i)
        n->tone[i] = (uint8_t)(i * n->gain / (256 + i * (n->gain - 256) / 255));
}

static void portrait_color(const uint8_t *rgb, uint16_t *view, const uint8_t *tone)
{
    for (unsigned y = 0; y < VIEW_H; ++y) {
        unsigned sx = (y * RAW_W + RAW_W / 2) / VIEW_H;
        for (unsigned x = 0; x < VIEW_W; ++x) {
            unsigned sy = RAW_H - 1 - (x * RAW_H + RAW_H / 2) / VIEW_W;
            const uint8_t *p = rgb + (sy * RAW_W + sx) * 3;
            unsigned r = tone ? tone[p[0]] : p[0], g = tone ? tone[p[1]] : p[1],
                     b = tone ? tone[p[2]] : p[2];
            *view++ = ((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3);
        }
    }
}

// One picture as a view, and with `scan` also as the reader's.
static bool nokia_frame(struct qr_camera *c, bool decode, bool scan)
{
    struct nokia_worker *n = c->worker;
    if (scan && !n->full) n->full = reader_new(RAW_W, RAW_H);
    if (scan && !n->half) n->half = reader_new(RAW_W / 2, RAW_H / 2);
    if (!n->back_color) n->back_color = malloc(VIEW_BYTES);
    if (!n->back_color || (scan && (!n->full || !n->half))) return false;
    if (c->quick && scan != n->grey) {
        struct v4l2_streamparm parm = { .type = c->type };
        parm.parm.capture.capturemode = scan ? V4L2_MODE_HIGHQUALITY : 0;
        if (ioctl(c->fd, VIDIOC_S_PARM, &parm)) return false;
        n->grey = scan;
    }
    if (!c->streaming) {
        if (ioctl(c->fd, VIDIOC_STREAMON, &c->type)) return false;
        c->streaming = true;
    }
    struct v4l2_buffer b = { .type = c->type, .memory = V4L2_MEMORY_MMAP };
    if (ioctl(c->fd, VIDIOC_DQBUF, &b)) return false;
    uint8_t *from = c->maps[0].base;
    bool valid = !b.index && !(b.flags & V4L2_BUF_FLAG_ERROR) &&
        b.bytesused == (!c->quick ? RGB_BYTES : scan ? VIEW_BYTES + GREY_BYTES : VIEW_BYTES);
    if (valid) {
        uint8_t *grey = scan ? quirc_begin(n->full, NULL, NULL) : NULL;
        if (c->quick) {
            memcpy(n->back_color, from, VIEW_BYTES);
            if (scan) memcpy(grey, from + VIEW_BYTES, GREY_BYTES);
        } else {
            if (scan) grey_from_rgb(from, grey);
            if (decode) scanner_tone(n, from);
            portrait_color(from, n->back_color, decode ? n->tone : NULL);
        }
    }
    // An older driver's buffer survives close. Wipe while owned.
    qr_erase(from, c->quick ? VIEW_BYTES + GREY_BYTES : RGB_BYTES);
    return !b.index && !ioctl(c->fd, VIDIOC_QBUF, &b) && valid;
}

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void *nokia_camera(void *arg)
{
    struct qr_camera *c = arg;
    struct nokia_worker *n = c->worker;
    pthread_mutex_lock(&n->lock);
    for (;;) {
        while (!n->stop && !n->requested) pthread_cond_wait(&n->changed, &n->lock);
        if (n->stop) break;
        int64_t now = now_ms();
        bool decode = n->decode, scan = decode && n->state == READER_IDLE && now >= n->look;
        if (scan) n->look = now + LOOK_MS;
        pthread_mutex_unlock(&n->lock);
        bool ok = nokia_frame(c, decode, scan);
        pthread_mutex_lock(&n->lock);
        n->requested = false;
        n->fresh = ok;
        n->failed = !ok;
        if (ok && scan) n->state = READER_GIVEN;
        pthread_cond_broadcast(&n->changed);
        if (n->event >= 0) eventfd_write(n->event, 1);
    }
    pthread_mutex_unlock(&n->lock);
    return NULL;
}

// The UI hears of a code with the next picture, so it never draws one twice.
static void *nokia_reader(void *arg)
{
    struct nokia_worker *n = arg;
    struct qr_result result = {0};
    pthread_mutex_lock(&n->lock);
    for (;;) {
        while (!n->stop && n->state != READER_GIVEN) pthread_cond_wait(&n->changed, &n->lock);
        if (n->stop) break;
        pthread_mutex_unlock(&n->lock);
        int found = nokia_read(n, &result);
        pthread_mutex_lock(&n->lock);
        n->state = found > 0 && n->decode ? READER_FOUND : READER_IDLE;
        if (n->state == READER_FOUND) {
            n->result = result;
            pthread_cond_broadcast(&n->changed);
        }
        qr_erase(&result, sizeof result);
    }
    pthread_mutex_unlock(&n->lock);
    return NULL;
}

static void nokia_free(struct nokia_worker *n)
{
    if (n->event >= 0) close(n->event);
    pthread_cond_destroy(&n->changed);
    pthread_mutex_destroy(&n->lock);
    if (n->color) qr_erase(n->color, VIEW_BYTES);
    if (n->back_color) qr_erase(n->back_color, VIEW_BYTES);
    free(n->color);
    free(n->back_color);
    if (n->full) {
        qr_erase(quirc_begin(n->full, NULL, NULL), GREY_BYTES);
        quirc_destroy(n->full);
    }
    if (n->half) quirc_destroy(n->half);
    qr_erase(&n->result, sizeof n->result);
    free(n);
}

static void nokia_stop(struct nokia_worker *n)
{
    pthread_mutex_lock(&n->lock);
    n->stop = true;
    pthread_cond_broadcast(&n->changed);
    pthread_mutex_unlock(&n->lock);
    pthread_join(n->camera, NULL);
    pthread_join(n->reader, NULL);
    nokia_free(n);
}

static bool nokia_start(struct qr_camera *c)
{
    struct nokia_worker *n = calloc(1, sizeof *n);
    pthread_attr_t attr;
    if (!n) return false;
    if (pthread_mutex_init(&n->lock, NULL)) {
        free(n);
        return false;
    }
    if (pthread_cond_init(&n->changed, NULL)) {
        pthread_mutex_destroy(&n->lock);
        free(n);
        return false;
    }
    n->event = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK); // without one the UI asks by the clock
    if (pthread_attr_init(&attr)) {
        nokia_free(n);
        return false;
    }
    c->worker = n;
    bool ok = !pthread_attr_setstacksize(&attr, 128 * 1024) &&
              !pthread_create(&n->reader, &attr, nokia_reader, n);
    if (ok && pthread_create(&n->camera, &attr, nokia_camera, c)) {
        pthread_mutex_lock(&n->lock);
        n->stop = true;
        pthread_cond_broadcast(&n->changed);
        pthread_mutex_unlock(&n->lock);
        pthread_join(n->reader, NULL);
        ok = false;
    }
    pthread_attr_destroy(&attr);
    if (ok) return true;
    c->worker = NULL;
    nokia_free(n);
    return false;
}

static int nokia_step(struct qr_camera *c, int timeout_ms, struct qr_result *out)
{
    struct nokia_worker *n = c->worker;
    int status = 0;
    eventfd_t count;
    pthread_mutex_lock(&n->lock);
    n->decode = out != NULL;
    if (!n->requested && !n->fresh && !n->failed) {
        n->requested = true;
        pthread_cond_broadcast(&n->changed);
    }
    if (!n->fresh && !n->failed && n->state != READER_FOUND && timeout_ms) {
        struct timespec until;
        if (!clock_gettime(CLOCK_REALTIME, &until)) {
            until.tv_nsec += timeout_ms * 1000000L;
            if (until.tv_nsec >= 1000000000L) {
                until.tv_nsec -= 1000000000L;
                ++until.tv_sec;
            }
            while (!n->fresh && !n->failed && n->state != READER_FOUND &&
                   !pthread_cond_timedwait(&n->changed, &n->lock, &until)) {}
        }
    }
    if (n->event >= 0) eventfd_read(n->event, &count);
    if (n->failed) {
        n->failed = false;
        status = -1;
    } else if (n->fresh) {
        uint16_t *old = n->color;
        n->color = n->back_color;
        n->back_color = old;
        n->fresh = false;
        c->preview = true;
        n->requested = true;
        pthread_cond_broadcast(&n->changed);
    }
    if (n->state == READER_FOUND) {
        if (out && !status) {
            *out = n->result;
            status = 1;
        }
        qr_erase(&n->result, sizeof n->result);
        n->state = READER_IDLE;
    }
    pthread_mutex_unlock(&n->lock);
    return status;
}

static bool start(struct qr_camera *c)
{
    // Preserve an already configured media graph where possible.
    c->quick = c->nokia && quick_format(c);
    if (!c->quick && !set_format(c, 0) && (c->nokia || (!set_format(c, V4L2_PIX_FMT_YUYV) &&
        !set_format(c, V4L2_PIX_FMT_NV12) && !set_format(c, V4L2_PIX_FMT_GREY)))) return false;
    if (!c->nokia) {
        c->luma = malloc(c->width * c->height);
        if (!c->luma) return false;
    }
    unsigned limit = c->nokia ? 1 : BUFFERS;
    struct v4l2_requestbuffers req = { .count = limit, .type = c->type, .memory = V4L2_MEMORY_MMAP };
    if (ioctl(c->fd, VIDIOC_REQBUFS, &req) || !req.count || req.count > limit) return false;
    for (unsigned i = 0; i < req.count; ++i) {
        struct v4l2_plane p = {0};
        struct v4l2_buffer b = buffer(c, &p);
        b.index = i;
        if (ioctl(c->fd, VIDIOC_QUERYBUF, &b)) return false;
        bool multi = V4L2_TYPE_IS_MULTIPLANAR(c->type);
        unsigned size = multi ? p.length : b.length;
        unsigned offset = multi ? p.m.mem_offset : b.m.offset;
        if (size < c->stride * c->height || size > MAX_BUFFER || offset > INT_MAX) return false;
        void *map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, c->fd, offset);
        if (map == MAP_FAILED) return false;
        c->maps[i].base = map;
        c->maps[i].size = size;
        c->count++;
        if (ioctl(c->fd, VIDIOC_QBUF, &b)) return false;
    }
    if (c->nokia) return nokia_start(c);
    c->streaming = ioctl(c->fd, VIDIOC_STREAMON, &c->type) == 0;
    return c->streaming;
}

void qr_camera_close(struct qr_camera *c)
{
    if (!c) return;
    if (c->worker) nokia_stop(c->worker);
    if (c->streaming) ioctl(c->fd, VIDIOC_STREAMOFF, &c->type);
    for (unsigned i = 0; i < c->count; ++i) munmap(c->maps[i].base, c->maps[i].size);
    if (c->fd >= 0) close(c->fd);
    if (c->reader) quirc_destroy(c->reader);
    if (c->luma) qr_erase(c->luma, c->width * c->height);
    free(c->luma);
    free(c);
}

struct qr_camera *qr_camera_open(void)
{
    for (unsigned index = 0; index < MAX_NODE; ++index) {
        struct qr_camera *c = calloc(1, sizeof *c);
        if (!c) break;
        c->fd = -1;
        if (open_node(c, index) && start(c)) return c;
        qr_camera_close(c);
    }
    return NULL;
}

static bool copy_frame(struct qr_camera *c, unsigned index, unsigned offset, unsigned used)
{
    if (index >= c->count || used > c->maps[index].size || offset > used ||
        used - offset < (c->height - 1) * c->stride + c->width * c->step) return false;
    const uint8_t *src = (const uint8_t *)c->maps[index].base + offset;
    for (unsigned y = 0; y < c->height; ++y) {
        const uint8_t *line = src + y * c->stride + c->offset;
        uint8_t *out = c->luma + y * c->width;
        if (c->step == 1) memcpy(out, line, c->width);
        else for (unsigned x = 0; x < c->width; ++x) out[x] = line[x * 2];
    }
    c->preview = true;
    return true;
}

int qr_camera_step(struct qr_camera *c, int timeout_ms, struct qr_result *out)
{
    if (out) memset(out, 0, sizeof *out);
    if (!c || timeout_ms < 0) return -1;
    if (timeout_ms > 100) timeout_ms = 100;
    if (c->worker) return nokia_step(c, timeout_ms, out);
    if (!c->streaming) return -1;
    struct pollfd pfd = { .fd = c->fd, .events = POLLIN };
    int ready = poll(&pfd, 1, timeout_ms);
    if (!ready || (ready < 0 && errno == EINTR)) return 0;
    if (ready < 0 || !(pfd.revents & POLLIN)) return -1;
    struct v4l2_plane p = {0};
    struct v4l2_buffer b = buffer(c, &p);
    if (ioctl(c->fd, VIDIOC_DQBUF, &b)) return errno == EAGAIN || errno == EINTR ? 0 : -1;
    bool multi = V4L2_TYPE_IS_MULTIPLANAR(c->type);
    bool usable = !(b.flags & V4L2_BUF_FLAG_ERROR) &&
        copy_frame(c, b.index, multi ? p.data_offset : 0, multi ? p.bytesused : b.bytesused);
    if (ioctl(c->fd, VIDIOC_QBUF, &b)) return -1;
    if (!usable || !out) return 0;
    if (!c->reader && !(c->reader = reader_new(c->width, c->height))) return -1;
    return qr_process(c->reader, c->luma, c->width, out);
}

const uint8_t *qr_camera_preview(const struct qr_camera *c, unsigned *width, unsigned *height)
{
    if (!c || !c->preview || c->worker || !width || !height) return NULL;
    *width = c->width;
    *height = c->height;
    return c->luma;
}

const uint16_t *qr_camera_view(const struct qr_camera *c, unsigned *width, unsigned *height)
{
    if (!c || !c->preview || !c->worker || !width || !height) return NULL;
    *width = VIEW_W;
    *height = VIEW_H;
    return c->worker->color;
}

bool qr_camera_color(const struct qr_camera *c, uint16_t *dest, unsigned width, unsigned height)
{
    if (!c || !c->preview || !dest || !width || !height || width > 1280 || height > 1280)
        return false;
    const uint16_t *color = c->worker ? c->worker->color : NULL;
    if (color && width == VIEW_W && height == VIEW_H) {
        memcpy(dest, color, VIEW_BYTES);
        return true;
    }
    unsigned w = VIEW_W, h = VIEW_H;
    const uint8_t *gray = color ? NULL : qr_camera_preview(c, &w, &h);
    if (!color && !gray) return false;
    unsigned crop_w = w, crop_h = h;
    if (w * height > h * width) crop_w = h * width / height;
    else crop_h = w * height / width;
    for (unsigned y = 0; y < height; y++) {
        unsigned sy = (h - crop_h) / 2 + (y * crop_h + crop_h / 2) / height;
        for (unsigned x = 0; x < width; x++) {
            unsigned sx = (w - crop_w) / 2 + (x * crop_w + crop_w / 2) / width;
            unsigned i = sy * w + sx;
            if (color) *dest++ = color[i];
            else {
                unsigned v = gray[i];
                *dest++ = ((v & 0xf8) << 8) | ((v & 0xfc) << 3) | (v >> 3);
            }
        }
    }
    return true;
}

int qr_camera_fd(const struct qr_camera *c)
{
    return !c ? -1 : c->worker ? c->worker->event : c->fd;
}
