// A video decoder like the phone's for tests/media.py, made from FFmpeg's. It holds four
// coded pictures, gives the first one late, keeps what it gives in memory with edges
// around it, and forgets all that at a jump. OPENFLIP_CHIP=fail:N breaks it after N
// pictures, stuck:N leaves it without an answer, and jump breaks it at a jump. With
// confined it also looks whether the program may ask its device for the numbers below,
// and for nothing else.
#define _GNU_SOURCE
#include "media/chip.h"
#include <errno.h>
#include <fcntl.h>
#include <libavcodec/avcodec.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>

enum { ROOM = 4, EDGE = 32 };
static const unsigned asks[] = { 0x5601, 0xC0CC5604, 0xC0445609 };
static int device = -1;
static AVCodecContext *decoder;
static AVPacket *waiting[ROOM];
static AVFrame *frame;
static uint8_t *picture;
static int given, fail_at = -1, stuck_at = -1;
static bool here, fail_jump, confined, ending, out;

int chip_asks(const unsigned **numbers)
{
    *numbers = asks;
    return sizeof asks / sizeof *asks;
}

int chip_open(const char *name)
{
    const char *how = getenv("OPENFLIP_CHIP");
    here = how && *name;
    if (here && !strncmp(how, "fail:", 5)) fail_at = atoi(how + 5);
    if (here && !strncmp(how, "stuck:", 6)) stuck_at = atoi(how + 6);
    fail_jump = here && !strcmp(how, "jump");
    confined = here && !strcmp(how, "confined");
    return device = here ? open("/dev/null", O_RDWR | O_CLOEXEC) : -1;
}

// The device itself knows none of them, and the filter says that there's no such call.
static void look_out(void)
{
    for (size_t i = 0; i < sizeof asks / sizeof *asks; ++i)
        if (ioctl(device, asks[i], 0) != -1 || errno != ENOTTY || ioctl(0, asks[i], 0) != -1 || errno != ENOSYS) abort();
    if (ioctl(device, 0x5602, 0) != -1 || errno != ENOSYS || ioctl(device, 0x5401, 0) != -1 || errno != ENOSYS) abort();
    if (open("/dev/null", O_RDONLY) != -1 || errno != ENOSYS) abort();
}

static void forget(void)
{
    for (int i = 0; i < ROOM; ++i) av_packet_free(&waiting[i]);
    ending = out = false;
}

void chip_stop(void)
{
    forget();
    avcodec_free_context(&decoder);
    av_frame_free(&frame);
    free(picture);
    picture = NULL;
}

bool chip_start(enum chip_codec codec, int w, int h)
{
    const AVCodec *c = avcodec_find_decoder(codec == CHIP_H264 ? AV_CODEC_ID_H264 : AV_CODEC_ID_VP8);
    if (!here || w < 96 || h < 96) return false;
    if (confined) look_out();
    decoder = avcodec_alloc_context3(c);
    frame = av_frame_alloc();
    decoder->pkt_timebase = (AVRational){ 1, 1 };
    return !avcodec_open2(decoder, c, NULL);
}

static int count(void)
{
    int n = 0;
    while (n < ROOM && waiting[n]) ++n;
    return n;
}

bool chip_room(void) { return count() < ROOM; }

bool chip_give(const void *data, size_t size, int64_t when, int64_t lasts)
{
    AVPacket *p = av_packet_alloc();
    // It wants start codes, as the phone's does.
    static const uint8_t start[] = { 0, 0, 1 };
    bool h264 = decoder->codec_id == AV_CODEC_ID_H264;
    if (!chip_room() || (h264 && memcmp(data, start, 3) && memcmp((const uint8_t *)data + 1, start, 3)) || av_new_packet(p, (int)size)) abort();
    memcpy(p->data, data, size);
    p->pts = when;
    p->duration = lasts;
    waiting[count()] = p;
    return true;
}

bool chip_end(void) { return ending = true; }
void chip_back(void) { if (out && picture) memset(picture, 0x55, 64); out = false; }
void chip_wait(int ms) { (void)ms; }

bool chip_jump(void)
{
    forget();
    avcodec_flush_buffers(decoder);
    return !fail_jump;
}

enum chip_said chip_take(struct chip_picture *p)
{
    chip_back();
    if (given == fail_at) return CHIP_FAILED;
    if (given == stuck_at) return CHIP_NOTHING;
    int r = avcodec_receive_frame(decoder, frame);
    if (r == AVERROR_EOF) return CHIP_OVER;
    if (r < 0) {
        if (count() < ROOM && !ending) return CHIP_NOTHING;
        avcodec_send_packet(decoder, waiting[0]);
        av_packet_free(&waiting[0]);
        memmove(waiting, waiting + 1, sizeof waiting - sizeof *waiting);
        waiting[ROOM - 1] = NULL;
        return chip_take(p);
    }
    int w = frame->width, h = frame->height, stride = (w + 2 * EDGE + 127) & ~127, rows = h + EDGE;
    picture = realloc(picture, (size_t)(stride * rows * 2));
    memset(picture, 0x55, (size_t)(stride * rows * 2));
    uint8_t *luma = picture + EDGE, *chroma = luma + stride * rows;
    for (int y = 0; y < h; ++y) memcpy(luma + y * stride, frame->data[0] + y * frame->linesize[0], (size_t)w);
    for (int y = 0; y < (h + 1) / 2; ++y)
        for (int x = 0; x < (w + 1) / 2; ++x)
            for (int k = 0; k < 2; ++k) chroma[y * stride + 2 * x + k] = frame->data[1 + k][y * frame->linesize[1 + k] + x];
    *p = (struct chip_picture){ .luma = luma, .chroma = chroma, .stride = stride, .w = w, .h = h, .when = frame->pts, .lasts = frame->duration };
    ++given;
    return out = true, CHIP_PICTURE;
}
