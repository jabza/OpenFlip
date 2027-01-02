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
#define QR_NOKIA_DEVICE "fake-platform/msm8905-cam"
#define ioctl fake_ioctl
#define poll fake_poll
#define mmap fake_mmap
#define munmap fake_munmap
#include "../native/qr/camera.c"
#include <time.h>
#include "../native/qr/wifi.h"
#include "src/libs/qrcode/qrcodegen.h"

enum { SIDE = 320, PAD = 16, STRIDE = SIDE + PAD, OFFSET = 8 };
static uint8_t pixels[SIDE][STRIDE];
static uint8_t flat[SIDE][SIDE];
static uint8_t dma[RGB_BYTES], rear[RGB_BYTES];
static unsigned stride, fourcc, used, queued;
static bool running, mapped, ready, nokia, fail_dq;
static bool quick, grey_too; // the handset's driver, which makes the view itself
static unsigned taken; // pictures
static pthread_t ui;
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;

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
            fmt->fmt.pix.width = nokia ? RAW_W : SIDE;
            fmt->fmt.pix.height = nokia ? RAW_H : SIDE;
            fmt->fmt.pix.pixelformat = fourcc;
            fmt->fmt.pix.bytesperline = stride;
            fmt->fmt.pix.sizeimage = sizeof dma;
        }
        return 0;
    }
    case VIDIOC_S_FMT: {
        struct v4l2_pix_format *pix = &((struct v4l2_format *)arg)->fmt.pix;
        assert(nokia && !mapped && pix->pixelformat == V4L2_PIX_FMT_RGB565);
        *pix = (struct v4l2_pix_format){ .width = quick ? VIEW_W : RAW_W, .height = quick ? VIEW_H : RAW_H,
            .pixelformat = quick ? V4L2_PIX_FMT_RGB565 : V4L2_PIX_FMT_RGB24, .bytesperline = quick ? VIEW_W * 2 : RAW_W * 3,
            .sizeimage = quick ? VIEW_BYTES + GREY_BYTES : RGB_BYTES };
        return 0;
    }
    case VIDIOC_S_PARM:
        assert(nokia && quick && !pthread_equal(ui, pthread_self()));
        grey_too = ((struct v4l2_streamparm *)arg)->parm.capture.capturemode == V4L2_MODE_HIGHQUALITY;
        return 0;
    case VIDIOC_REQBUFS:
        if (nokia) assert(((struct v4l2_requestbuffers *)arg)->count == 1);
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
        if (nokia && running) assert(!dma[0] && !dma[sizeof dma - 1]);
        ++queued;
        return 0;
    case VIDIOC_STREAMON:
        assert(queued == 1 && !running);
        if (nokia) {
            assert(!pthread_equal(ui, pthread_self()));
            pthread_mutex_lock(&gate);
            pthread_mutex_unlock(&gate);
        }
        running = true;
        return 0;
    case VIDIOC_DQBUF:
        assert(running && queued == 1);
        if (nokia) {
            assert(!pthread_equal(ui, pthread_self()));
            if (fail_dq) { errno = ETIMEDOUT; return -1; }
            if (quick) {
                uint16_t *view = (uint16_t *)dma;
                portrait_color(rear, view, NULL);
                if (grey_too) for (unsigned i = 0; i < GREY_BYTES; ++i) dma[VIEW_BYTES + i] = rear[(GREY_BYTES - 1 - i) * 3 + 1];
                used = VIEW_BYTES + (grey_too ? GREY_BYTES : 0);
            } else memcpy(dma, rear, sizeof dma);
            __atomic_add_fetch(&taken, 1, __ATOMIC_SEQ_CST);
        }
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
    assert(!nokia);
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

static struct qr_camera *rear_open(void)
{
    struct qr_camera *c = calloc(1, sizeof *c);
    assert(c);
    c->fd = -1;
    struct v4l2_capability caps = {
        .driver = "msm8905-cam", .bus_info = "platform:msm8905-cam",
        .capabilities = V4L2_CAP_DEVICE_CAPS,
        .device_caps = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING
    };
    assert(!capture_caps(c, "uvcvideo", &caps));
    caps.bus_info[0] = 'x';
    assert(!capture_caps(c, "msm8905-cam", &caps));
    caps.bus_info[0] = 'p';
    caps.device_caps |= V4L2_CAP_VIDEO_M2M;
    assert(!capture_caps(c, "msm8905-cam", &caps));
    caps.device_caps &= ~V4L2_CAP_VIDEO_M2M;
    assert(capture_caps(c, "msm8905-cam", &caps));
    assert(start(c) && c->worker && !running && c->quick == quick);
    assert(qr_camera_fd(c) == c->worker->event && qr_camera_fd(c) >= 0);
    return c;
}

#undef poll
static bool news(const struct qr_camera *c, int ms)
{
    struct pollfd p = { .fd = qr_camera_fd(c), .events = POLLIN };
    return poll(&p, 1, ms) == 1;
}

static void rear_test(void)
{
    nokia = true;
    ui = pthread_self();
    grey_too = false;
    fourcc = V4L2_PIX_FMT_RGB24;
    stride = RAW_W * 3;
    used = sizeof rear;
    memset(rear, 0, sizeof rear);
    for (unsigned y = 0; y < RAW_H; ++y) {
        for (unsigned x = 0; x < RAW_W; ++x) {
            uint8_t *p = rear + (y * RAW_W + x) * 3;
            if (y < RAW_H / 2) p[x < RAW_W / 2 ? 0 : 1] = 255;
            else if (x < RAW_W / 2) p[2] = 255;
            else memset(p, 255, 3);
        }
    }
    struct qr_camera *c = rear_open();
    static uint16_t view[VIEW_H][VIEW_W];
    pthread_mutex_lock(&gate); // Hold fake STREAMON while the UI keeps stepping.
    assert(!qr_camera_step(c, 0, NULL));
    assert(!qr_camera_step(c, 0, NULL));
    assert(!qr_camera_color(c, *view, VIEW_W, VIEW_H));
    pthread_mutex_unlock(&gate);
    // Sleeping until the camera says so brings every picture without a clock.
    for (int i = 0; i < 5; ++i) {
        assert(news(c, 5000) && !qr_camera_step(c, 0, NULL) && c->preview);
        if (news(c, 0)) assert(c->worker->fresh); // else the next one isn't there yet
    }
    assert(!c->worker->full && !grey_too && qr_camera_color(c, *view, VIEW_W, VIEW_H));
    assert(view[0][0] == 0x001f && view[0][VIEW_W - 1] == 0xf800);
    assert(view[VIEW_H - 1][0] == 0xffff && view[VIEW_H - 1][VIEW_W - 1] == 0x07e0);
    uint16_t tiny[4];
    assert(qr_camera_color(c, tiny, 2, 2) && tiny[0] == 0x001f && tiny[3] == 0x07e0);
    qr_camera_close(c);
    assert(!running && !mapped);

    memset(rear, 255, sizeof rear);
    rear[1] = rear[2] = 0;
    symbol(wifi, sizeof wifi - 1, false);
    for (unsigned y = 0; y < SIDE; ++y)
        for (unsigned x = 0; x < SIDE; ++x)
            memset(rear + ((y + 140) * RAW_W + x + 240) * 3, pixels[y][x], 3);
    // A dark, tinted scene still decodes, and the scanner shows it in colour,
    // brighter than the sensor's own levels. The Camera view stays as captured.
    static uint8_t bright[RGB_BYTES];
    memcpy(bright, rear, sizeof bright);
    for (size_t i = 0; i < sizeof rear; i += 3) {
        rear[i] = rear[i] / 5;
        rear[i + 1] = rear[i + 1] / 8;
        rear[i + 2] = rear[i + 2] / 10;
    }
    for (int scan = 0; scan < 2; ++scan) {
        c = rear_open();
        struct qr_result dark;
        int rc = 0;
        for (int i = 0; i < 300 && !rc && !(c->preview && !scan); ++i)
            rc = qr_camera_step(c, 100, scan ? &dark : NULL);
        unsigned w, h;
        const uint16_t *p = qr_camera_view(c, &w, &h);
        assert(rc == scan && p && w == VIEW_W && h == VIEW_H);
        unsigned v = p[10 * VIEW_W + 10], r = v >> 11, g = v >> 5 & 63, b = v & 31;
        // The handset's driver has lit it already.
        if (scan && !quick) assert(r > 14 && r > g / 2 && g / 2 > b && b > 7 && r < 31);
        else assert(r == 51 >> 3 && g == 31 >> 2 && b == 25 >> 3);
        qr_camera_close(c);
    }
    memcpy(rear, bright, sizeof rear);
    for (int test = 0; test < 3; test++) {
        fail_dq = test == 2;
        if (quick && test == 1) continue; // the fake driver counts by itself there
        used = test == 1 ? RGB_BYTES - 1 : RGB_BYTES;
        c = rear_open();
        struct qr_result out;
        int rc = 0;
        for (int i = 0; i < 300 && !rc; ++i) rc = qr_camera_step(c, 100, &out);
        unsigned w, h;
        assert(!qr_camera_preview(c, &w, &h));
        if (!test) {
            assert(rc == 1 && qr_camera_view(c, &w, &h));
            expect(&out, wifi, sizeof wifi - 1);
        } else {
            assert(rc == -1 && !qr_camera_view(c, &w, &h));
            expect(&out, wifi, 0);
        }
        qr_camera_close(c);
        assert(!running && !mapped);
    }
}

// The camera goes on after a code. While that stays in view it's told again, each
// time with a new picture, but not with every one: a look costs more than the view.
static void again(void)
{
    fail_dq = false;
    used = RGB_BYTES;
    struct qr_camera *c = rear_open();
    struct qr_result out;
    const uint16_t *last = NULL;
    int64_t from = now_ms();
    for (int told = 0; told < 3; ) {
        unsigned w, h;
        assert(!last || news(c, 5000));
        int found = qr_camera_step(c, 0, &out);
        const uint16_t *now = qr_camera_view(c, &w, &h);
        assert(found >= 0 && (!found || now != last) && now_ms() - from < 20000);
        if (found) expect(&out, wifi, sizeof wifi - 1);
        told += found;
        last = now;
        poll(NULL, 0, 5); // the made-up camera takes no time
    }
    assert(now_ms() - from >= 2 * LOOK_MS);
    qr_camera_close(c);
}

// The view goes on while the reader is busy.
static void parallel(void)
{
    fail_dq = false;
    used = RGB_BYTES;
    memset(rear, 128, sizeof rear);
    for (unsigned i = 0; i < GREY_BYTES / 2; ++i) memset(rear + (i * 7919u % GREY_BYTES) * 3, 20, 3); // hard to read
    struct qr_camera *c = rear_open();
    struct qr_result out;
    const uint16_t *last = NULL;
    int64_t from = now_ms();
    for (int i = 0, busy = 0; busy < 3; ++i) { // So many in a row during one look
        assert(!i || news(c, 5000)); // The first step asks for the first picture
        assert(!qr_camera_step(c, 0, &out) && now_ms() - from < 20000);
        unsigned w, h;
        const uint16_t *now = qr_camera_view(c, &w, &h);
        assert(!i || now != last); // Each time it's another one
        last = now;
        pthread_mutex_lock(&c->worker->lock);
        busy = c->worker->state == READER_GIVEN ? busy + 1 : 0;
        pthread_mutex_unlock(&c->worker->lock);
    }
    qr_camera_close(c);
    assert(!running && !mapped && qr_camera_fd(NULL) == -1);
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
    driver("fake-class/video4", "msm8905-cam");
    driver("fake-class/video5", NULL);
    driver("fake-class/video6", NULL);
    driver("fake-class/video7", NULL);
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
    assert(qr_camera_step(NULL, 0, &out) == -1 && !qr_camera_view(NULL, NULL, NULL));
    stream(V4L2_PIX_FMT_YUYV, 2, 0, false);
    stream(V4L2_PIX_FMT_UYVY, 2, 1, true);
    stream(V4L2_PIX_FMT_NV12, 1, 0, true);
    stream(V4L2_PIX_FMT_GREY, 1, 0, false);
    for (int i = 0; i < 2; ++i) {
        quick = i;
        rear_test();
        again();
        parallel();
    }
    puts("OPENFLIP_QR_DECODER_OK");
    return 0;
}
