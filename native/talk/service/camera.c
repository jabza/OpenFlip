// Takes pictures from the phone's own camera and no other device: the kernel says
// which one that is. One buffer is enough, since the driver keeps the newest picture.
#define _GNU_SOURCE
#include "camera.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#ifndef CAMERA_DEVICES
#define CAMERA_DEVICES "/sys/devices/platform/msm8905-cam/video4linux"
#endif
#ifndef CAMERA_IOCTL
#define CAMERA_IOCTL ioctl
#endif

struct talk_camera {
    int fd;
    unsigned char *map;
    size_t size;      // of the map
    size_t used;      // of a picture
    int held, runs;   // The buffer is ours just now. The camera was started.
};

static int device(void)
{
    DIR *all = opendir(CAMERA_DEVICES);
    char path[64] = "";
    for (struct dirent *d; all && (d = readdir(all));) if (!strncmp(d->d_name, "video", 5) && strlen(d->d_name) < 12) snprintf(path, sizeof path, "/dev/%.12s", d->d_name);
    if (all) closedir(all);
    return *path ? open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW) : -1;
}

static int ask(int fd, unsigned long what, void *about)
{
    int said;
    do said = CAMERA_IOCTL(fd, what, about); while (said < 0 && errno == EINTR);
    return said;
}

struct talk_camera *talk_camera_open(int large)
{
    unsigned wide = large ? CAMERA_LARGE_W : CAMERA_VIEW_W, high = large ? CAMERA_LARGE_H : CAMERA_VIEW_H, each = large ? 3 : 2;
    struct v4l2_format format = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};
    struct v4l2_requestbuffers want = {.count = 1, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
    struct v4l2_buffer b = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
    struct talk_camera *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->used = (size_t)wide * high * each;
    c->fd = device();
    format.fmt.pix.width = wide;
    format.fmt.pix.height = high;
    format.fmt.pix.pixelformat = large ? V4L2_PIX_FMT_RGB24 : V4L2_PIX_FMT_RGB565;
    if (c->fd < 0 || ask(c->fd, VIDIOC_S_FMT, &format) || format.fmt.pix.width != wide || format.fmt.pix.height != high ||
        format.fmt.pix.pixelformat != (large ? V4L2_PIX_FMT_RGB24 : V4L2_PIX_FMT_RGB565) || format.fmt.pix.bytesperline != wide * each ||
        ask(c->fd, VIDIOC_REQBUFS, &want) || want.count != 1 || ask(c->fd, VIDIOC_QUERYBUF, &b) || b.length < c->used) goto failed;
    c->size = b.length;
    c->map = mmap(NULL, c->size, PROT_READ | PROT_WRITE, MAP_SHARED, c->fd, b.m.offset);
    if (c->map == MAP_FAILED) c->map = NULL;
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (!c->map || ask(c->fd, VIDIOC_QBUF, &b) || ask(c->fd, VIDIOC_STREAMON, &type)) goto failed;
    c->runs = 1;
    return c;
failed:
    talk_camera_close(c);
    return NULL;
}

const void *talk_camera_next(struct talk_camera *c)
{
    // A picture with a fault in it is left out, but not for ever.
    for (int tries = 0; tries < 20; ++tries) {
        struct v4l2_buffer b = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
        if (c->held && ask(c->fd, VIDIOC_QBUF, &b)) return NULL;
        c->held = 0;
        if (ask(c->fd, VIDIOC_DQBUF, &b)) return NULL;
        c->held = 1;
        if (!b.index && !(b.flags & V4L2_BUF_FLAG_ERROR) && b.bytesused >= c->used) return c->map;
    }
    return NULL;
}

void talk_camera_close(struct talk_camera *c)
{
    if (!c) return;
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (c->runs) ask(c->fd, VIDIOC_STREAMOFF, &type);
    // The last picture would otherwise wait there for whoever comes next.
    if (c->map) {
        explicit_bzero(c->map, c->size);
        munmap(c->map, c->size);
    }
    if (c->fd >= 0) close(c->fd);
    free(c);
}
