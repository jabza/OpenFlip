// Read-only V4L2 inventory for the pinned Qualcomm drivers. No format changes,
// buffer allocation or streaming. An advertised codec is not a decode test.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#ifndef PROBE_ROOT
#define PROBE_ROOT ""
#endif

enum { H264 = 1, VP8 = 2, NV12 = 4 };

static int formats(int fd, enum v4l2_buf_type type)
{
    int found = 0;
    for (unsigned i = 0; i < 64; i++) {
        struct v4l2_fmtdesc f = { .type = type, .index = i };
        if (ioctl(fd, VIDIOC_ENUM_FMT, &f) < 0) return errno == EINVAL ? found : -1;
        if (f.flags & V4L2_FMT_FLAG_EMULATED) continue;
        if (type == V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE) {
            if (f.pixelformat == V4L2_PIX_FMT_H264) found |= H264;
            if (f.pixelformat == V4L2_PIX_FMT_VP8) found |= VP8;
        } else if (f.pixelformat == V4L2_PIX_FMT_NV12 && !(f.flags & V4L2_FMT_FLAG_COMPRESSED))
            found |= NV12;
    }
    errno = EOVERFLOW;
    return -1;
}

static int inspect(int fd, bool venus)
{
    struct v4l2_capability c = {0};
    if (ioctl(fd, VIDIOC_QUERYCAP, &c) < 0) return -1;
    unsigned caps = c.capabilities & V4L2_CAP_DEVICE_CAPS ? c.device_caps : c.capabilities;
    unsigned required = V4L2_CAP_VIDEO_M2M_MPLANE | V4L2_CAP_STREAMING;
    // Linux 6.18.71 venus/vdec.c and iris/iris_vidc.c. The encoder shares
    // the driver string, so require the decoder card and both queue directions.
    if ((caps & required) != required ||
        strncmp((char *)c.driver, venus ? "qcom-venus" : "iris_driver", sizeof c.driver) ||
        strncmp((char *)c.card, venus ? "Qualcomm Venus video decoder" : "Iris Decoder", sizeof c.card) ||
        strncmp((char *)c.bus_info, "platform:", 9)) return 0;
    int input = formats(fd, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE);
    if (input <= 0) return input;
    int raw = formats(fd, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE);
    return raw > 0 ? input : raw;
}

int main(void)
{
    bool seen = false, incomplete = false;
    for (int i = 0; i < 256; i++) {
        char node[sizeof PROBE_ROOT + 32], path[sizeof PROBE_ROOT + 64], name[64];
        snprintf(node, sizeof node, PROBE_ROOT "/dev/video%d", i);
        struct stat st;
        if (lstat(node, &st) < 0) {
            if (errno == ENOENT) continue;
            goto unavailable;
        }
        if (!S_ISCHR(st.st_mode) || major(st.st_rdev) != 81) continue;
        seen = true;
        // Avoid opening cameras, encoders or unrelated software devices.
        snprintf(path, sizeof path, PROBE_ROOT "/sys/class/video4linux/video%d/name", i);
        FILE *f = fopen(path, "re");
        if (!f) goto unavailable;
        bool read_name = fgets(name, sizeof name, f) != NULL;
        fclose(f);
        if (!read_name) { errno = EIO; goto unavailable; }
        name[strcspn(name, "\n")] = 0;
        bool venus = !strcmp(name, "qcom-venus-decoder");
        if (!venus && strcmp(name, "qcom-iris-decoder")) continue;
        int fd = open(node, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) goto unavailable;
        int codecs = inspect(fd, venus);
        int saved = errno;
        close(fd);
        if (codecs < 0) { errno = saved; goto unavailable; }
        if (!codecs) continue;
        printf("OPENFLIP_DECODER_POTENTIAL video%d %s h264=%d vp8=%d capture=NV12 decode=untested\n",
               i, name, !!(codecs & H264), !!(codecs & VP8));
        return 0;
unavailable:
        fprintf(stderr, "OPENFLIP_DECODER_UNAVAILABLE video%d: %s\n", i, strerror(errno));
        incomplete = true;
    }
    if (incomplete) return 2;
    printf("OPENFLIP_DECODER_NONE reason=%s\n", seen ? "no-match" : "no-node");
    return 1;
}
