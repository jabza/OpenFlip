// User-initiated, local-only capture. Never probe arbitrary /dev/video* nodes.
#define _POSIX_C_SOURCE 200809L
#include "internal.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

enum { BUFFERS = 4, MAX_NODE = 64, MAX_BUFFER = 4 * 1024 * 1024 };
struct qr_camera {
    int fd;
    enum v4l2_buf_type type;
    bool streaming, preview;
    unsigned width, height, stride, step, offset, count;
    struct { void *base; size_t size; } maps[BUFFERS];
    uint8_t *luma;
    struct quirc *reader;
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
    if (lstat(path, &st) || !S_ISCHR(st.st_mode)) return false;
    char expected[64];
    snprintf(expected, sizeof expected, "%u:%u", major(st.st_rdev), minor(st.st_rdev));
    if (strcmp(dev, expected)) return false;
    c->fd = open(path, O_RDWR | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
    struct stat opened;
    struct v4l2_capability caps = {0};
    if (c->fd < 0 || fstat(c->fd, &opened) || !S_ISCHR(opened.st_mode) ||
        opened.st_rdev != st.st_rdev || ioctl(c->fd, VIDIOC_QUERYCAP, &caps) ||
        strncmp((const char *)caps.driver, driver, sizeof caps.driver)) return false;
    unsigned flags = caps.capabilities & V4L2_CAP_DEVICE_CAPS ? caps.device_caps : caps.capabilities;
    if (!(flags & V4L2_CAP_STREAMING) || flags & (V4L2_CAP_VIDEO_M2M | V4L2_CAP_VIDEO_M2M_MPLANE |
        V4L2_CAP_VIDEO_OUTPUT | V4L2_CAP_VIDEO_OUTPUT_MPLANE | V4L2_CAP_META_CAPTURE)) return false;
    if (flags & V4L2_CAP_VIDEO_CAPTURE) c->type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    else if (flags & V4L2_CAP_VIDEO_CAPTURE_MPLANE) c->type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    else return false;
    return true;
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

static struct v4l2_buffer buffer(const struct qr_camera *c, struct v4l2_plane *plane)
{
    struct v4l2_buffer b = { .type = c->type, .memory = V4L2_MEMORY_MMAP };
    if (V4L2_TYPE_IS_MULTIPLANAR(c->type)) {
        b.length = 1;
        b.m.planes = plane;
    }
    return b;
}

static bool start(struct qr_camera *c)
{
    // Preserve an already configured media graph where possible.
    if (!set_format(c, 0) && !set_format(c, V4L2_PIX_FMT_YUYV) &&
        !set_format(c, V4L2_PIX_FMT_NV12) && !set_format(c, V4L2_PIX_FMT_GREY)) return false;
    c->reader = quirc_new();
    c->luma = malloc(c->width * c->height);
    if (!c->reader || !c->luma || quirc_resize(c->reader, c->width, c->height) < 0) return false;
    struct v4l2_requestbuffers req = { .count = BUFFERS, .type = c->type, .memory = V4L2_MEMORY_MMAP };
    if (ioctl(c->fd, VIDIOC_REQBUFS, &req) || !req.count || req.count > BUFFERS) return false;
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
    c->streaming = ioctl(c->fd, VIDIOC_STREAMON, &c->type) == 0;
    return c->streaming;
}

void qr_camera_close(struct qr_camera *c)
{
    if (!c) return;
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
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    if (!c || !c->streaming || timeout_ms < 0) return -1;
    struct pollfd pfd = { .fd = c->fd, .events = POLLIN };
    int ready = poll(&pfd, 1, timeout_ms > 100 ? 100 : timeout_ms);
    if (!ready || (ready < 0 && errno == EINTR)) return 0;
    if (ready < 0 || !(pfd.revents & POLLIN)) return -1;
    struct v4l2_plane p = {0};
    struct v4l2_buffer b = buffer(c, &p);
    if (ioctl(c->fd, VIDIOC_DQBUF, &b)) return errno == EAGAIN || errno == EINTR ? 0 : -1;
    bool multi = V4L2_TYPE_IS_MULTIPLANAR(c->type);
    bool usable = !(b.flags & V4L2_BUF_FLAG_ERROR) &&
        copy_frame(c, b.index, multi ? p.data_offset : 0, multi ? p.bytesused : b.bytesused);
    if (ioctl(c->fd, VIDIOC_QBUF, &b)) return -1;
    return usable ? qr_process(c->reader, c->luma, c->width, out) : 0;
}

const uint8_t *qr_camera_preview(const struct qr_camera *c, unsigned *width, unsigned *height)
{
    if (!c || !c->preview || !width || !height) return NULL;
    *width = c->width;
    *height = c->height;
    return c->luma;
}
