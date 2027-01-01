// Synthetic V4L2 stream. No camera nodes, real credentials or payload logs.
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/types.h>

static int fake_ioctl(int fd, unsigned long request, void *arg);
static int fake_poll(struct pollfd *fds, nfds_t n, int timeout);
static void *fake_mmap(void *p, size_t size, int prot, int flags, int fd, off_t offset);
static int fake_munmap(void *p, size_t size);
#define QR_VIDEO_CLASS "fake-class"
#define QR_VIDEO_DEV "fake-dev"
#define ioctl fake_ioctl
#define poll fake_poll
#define mmap fake_mmap
#define munmap fake_munmap
#include "../native/qr/camera.c"
#include "../native/qr/wifi.h"
#include "src/libs/qrcode/qrcodegen.h"

enum { SIDE = 320, PAD = 16, STRIDE = SIDE + PAD, OFFSET = 8 };
static uint8_t pixels[SIDE][STRIDE];
static uint8_t flat[SIDE][SIDE];
static uint8_t dma[OFFSET + SIDE * (2 * SIDE + PAD)];
static unsigned stride, fourcc, used, queued;
static bool running, mapped, ready;

static int fake_ioctl(int fd, unsigned long request, void *arg)
{
    assert(fd == -1);
    struct v4l2_buffer *b = arg;
    switch (request) {
    case VIDIOC_G_FMT: {
        struct v4l2_format *fmt = arg;
        if (V4L2_TYPE_IS_MULTIPLANAR(fmt->type)) {
            fmt->fmt.pix_mp.width = fmt->fmt.pix_mp.height = SIDE;
            fmt->fmt.pix_mp.num_planes = 1;
            fmt->fmt.pix_mp.pixelformat = fourcc;
            fmt->fmt.pix_mp.plane_fmt[0].bytesperline = stride;
        } else {
            fmt->fmt.pix.width = fmt->fmt.pix.height = SIDE;
            fmt->fmt.pix.pixelformat = fourcc;
            fmt->fmt.pix.bytesperline = stride;
        }
        return 0;
    }
    case VIDIOC_REQBUFS:
        ((struct v4l2_requestbuffers *)arg)->count = 1;
        return 0;
    case VIDIOC_QUERYBUF:
        if (V4L2_TYPE_IS_MULTIPLANAR(b->type)) {
            assert(b->length == 1);
            b->m.planes->length = sizeof dma;
        } else b->length = sizeof dma;
        return 0;
    case VIDIOC_QBUF:
        assert(!b->index && mapped);
        ++queued;
        return 0;
    case VIDIOC_STREAMON:
        assert(queued == 1 && !running);
        running = true;
        return 0;
    case VIDIOC_DQBUF:
        assert(running && queued == 1);
        --queued;
        if (V4L2_TYPE_IS_MULTIPLANAR(b->type)) {
            assert(b->length == 1);
            b->m.planes->bytesused = used;
            b->m.planes->data_offset = OFFSET;
        } else b->bytesused = used;
        return 0;
    case VIDIOC_STREAMOFF:
        assert(running && queued == 1);
        running = false;
        queued = 0;
        return 0;
    default:
        assert(0);
        return -1;
    }
}

static int fake_poll(struct pollfd *fds, nfds_t n, int timeout)
{
    assert(n == 1 && fds->fd == -1 && fds->events == POLLIN);
    assert(timeout == 100);
    fds->revents = ready ? POLLIN : 0;
    return ready;
}

static void *fake_mmap(void *p, size_t size, int prot, int flags, int fd, off_t offset)
{
    assert(!mapped && !p && size == sizeof dma && prot == (PROT_READ | PROT_WRITE));
    assert(flags == MAP_SHARED && fd == -1 && !offset);
    mapped = true;
    return dma;
}

static int fake_munmap(void *p, size_t size)
{
    assert(mapped && !running && p == dma && size == sizeof dma);
    mapped = false;
    return 0;
}

static void symbol(const uint8_t *payload, size_t n, bool rotate)
{
    uint8_t temp[qrcodegen_BUFFER_LEN_MAX], qr[qrcodegen_BUFFER_LEN_MAX];
    assert(n <= sizeof temp);
    memcpy(temp, payload, n);
    assert(qrcodegen_encodeBinary(temp, n, qr, qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN,
                                  qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true));
    int size = qrcodegen_getSize(qr), scale = SIDE / (size + 8);
    int border = (SIDE - scale * size) / 2;
    memset(pixels, 0, sizeof pixels); // Distinct padding to catch stride errors.
    for (int y = 0; y < SIDE; ++y) {
        for (int x = 0; x < SIDE; ++x) {
            int u = (rotate ? y : x) - border;
            int v = (rotate ? SIDE - x - 1 : y) - border;
            bool black = u >= 0 && v >= 0 && u < size * scale && v < size * scale &&
                         qrcodegen_getModule(qr, u / scale, v / scale);
            flat[y][x] = pixels[y][x] = black ? 16 : 235;
        }
    }
}

static void expect(const struct qr_result *out, const uint8_t *data, size_t length)
{
    assert(out->length == length && !memcmp(out->data, data, length));
    for (size_t i = length; i < sizeof out->data; ++i) assert(!out->data[i]);
}

static const uint8_t wifi[] = "WIFI:T:WPA;S:offline-test;P:fake-only-123;;";
static void stream(unsigned format, unsigned step, unsigned luma, bool multi)
{
    symbol(wifi, sizeof wifi - 1, true);
    unsigned offset = multi ? OFFSET : 0;
    fourcc = format;
    stride = SIDE * step + PAD;
    used = offset + SIDE * stride;
    memset(dma, 127, sizeof dma);
    for (unsigned y = 0; y < SIDE; ++y)
        for (unsigned x = 0; x < SIDE; ++x)
            dma[offset + y * stride + x * step + luma] = pixels[y][x];
    struct qr_camera *c = calloc(1, sizeof *c);
    assert(c);
    c->fd = -1;
    c->type = multi ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_CAPTURE;
    assert(start(c));
    struct qr_result out;
    memset(&out, 0xff, sizeof out);
    unsigned w, h;
    ready = false;
    assert(!qr_camera_step(c, 10000, &out));
    assert(!qr_camera_preview(c, &w, &h));
    expect(&out, wifi, 0);
    ready = true;
    assert(qr_camera_step(c, 10000, &out) == 1);
    expect(&out, wifi, sizeof wifi - 1);
    char name[33], password[64];
    assert(qr_wifi_parse(out.data, out.length, name, password));
    assert(!strcmp(name, "offline-test") && !strcmp(password, "fake-only-123"));
    const uint8_t *preview = qr_camera_preview(c, &w, &h);
    assert(preview && w == SIDE && h == SIDE && !memcmp(preview, flat, sizeof flat));
    used -= PAD + 1;
    assert(!qr_camera_step(c, 10000, &out)); // Truncated luma plane.
    expect(&out, wifi, 0);
    used = sizeof dma + 1;
    assert(!qr_camera_step(c, 10000, &out));
    used = offset + SIDE * stride;
    memset(dma, 0, sizeof dma);
    assert(!qr_camera_step(c, 10000, &out));
    expect(&out, wifi, 0);
    qr_camera_close(c);
    assert(!running && !mapped);
}

static void driver(const char *dir, const char *expected)
{
    int fd = open(dir, O_RDONLY | O_DIRECTORY);
    assert(fd >= 0);
    const char *name = camera_driver(fd);
    if (expected) assert(name && !strcmp(name, expected));
    else assert(!name);
    close(fd);
}

int main(void)
{
    driver("fake-class/video0", NULL); // Codec.
    driver("fake-class/video1", NULL); // UVC metadata.
    driver("fake-class/video2", "uvcvideo");
    driver("fake-class/video3", "qcom-camss");
    assert(!qr_camera_open());
    qr_camera_close(NULL);
    struct qr_result out;
    static const uint8_t url[] = "https://example.test/openflip";
    static const uint8_t binary[] = { 0xab, 0, 0x66, 0xff };
    symbol(url, sizeof url - 1, false);
    assert(qr_decode_gray(*pixels, SIDE, SIDE, STRIDE, &out) == 1);
    expect(&out, url, sizeof url - 1);
    static uint8_t pair[SIDE][SIDE * 2];
    for (int y = 0; y < SIDE; ++y) {
        memcpy(pair[y], pixels[y], SIDE);
        memcpy(pair[y] + SIDE, pixels[y], SIDE);
    }
    assert(!qr_decode_gray(*pair, SIDE * 2, SIDE, SIDE * 2, &out));
    expect(&out, url, 0);
    symbol(binary, sizeof binary, true);
    assert(qr_decode_gray(*pixels, SIDE, SIDE, STRIDE, &out) == 1);
    expect(&out, binary, sizeof binary);
    assert(qr_decode_gray(*pixels, SIDE, SIDE, SIDE - 1, &out) == -1);
    expect(&out, url, 0);
    assert(qr_decode_gray(*pixels, SIDE, SIDE, UINT_MAX, &out) == -1);
    assert(qr_decode_gray(*pixels, UINT_MAX, SIDE, STRIDE, &out) == -1);
    assert(qr_decode_gray(NULL, SIDE, SIDE, STRIDE, &out) == -1);
    assert(qr_decode_gray(*pixels, SIDE, SIDE, STRIDE, NULL) == -1);
    assert(qr_camera_step(NULL, 0, &out) == -1);
    stream(V4L2_PIX_FMT_YUYV, 2, 0, false);
    stream(V4L2_PIX_FMT_UYVY, 2, 1, true);
    stream(V4L2_PIX_FMT_NV12, 1, 0, true);
    stream(V4L2_PIX_FMT_GREY, 1, 0, false);
    puts("OPENFLIP_QR_DECODER_OK");
    return 0;
}
