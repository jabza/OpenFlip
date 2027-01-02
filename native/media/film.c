#define _GNU_SOURCE
#include "film.h"
#include "chip.h"
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
#include <libavutil/avstring.h>
#include <libavutil/cpu.h>
#include <libavutil/display.h>
#include <libavutil/imgutils.h>
#include <libavutil/time.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum {
    BUFFER = 32768,
    BAD_MOST = 2000,                        // Packets in a row that give nothing
    SIDE_MOST = 4096, PIXELS_MOST = 4096 * 2304,   // Of a film
    STILL_MOST = 50 << 20,
    LATE = 250, VERY_LATE = 1500,           // ms behind. Then it leaves out pictures
    TILES_MOST = 400, GO_MOST = 1000,       // ms
    CHIP_MS = 3000                          // Without a picture it's stuck
};

// The sound and the pictures are each read for themselves, as if from two files. So
// neither waits for the other, however far apart they lie in the file.
struct way {
    AVFormatContext *in;
    AVCodecContext *decoder;
    AVPacket *packet;
    AVFrame *frame;
    AVStream *stream;
    int64_t at;                             // Where the next byte is read
    bool ended;
};
static struct way sound, sight;
static int file;
static int64_t file_size;
static const volatile int *stop;
static SwrContext *even;                    // To one rate and two channels
static AVChannelLayout from_layout;
static int from_rate, from_format;
static int64_t heard;                       // Samples since `heard_from`
static int64_t heard_from = AV_NOPTS_VALUE;
static int64_t skip_to = AV_NOPTS_VALUE;    // Sound before it isn't wanted
static SwsContext *smaller;
static bool waiting;                        // sight.frame holds a picture that wasn't shown yet
static uint16_t *lying;                     // A picture before it's turned
static bool by_chip;                        // The phone's decoder does the pictures
static AVBSFContext *plain;                 // H.264 as that one wants it
static bool torn;                           // Pictures that later ones need were left out
static int64_t chip_at;                     // Where it is, in the stream's time
static int64_t seen = AV_NOPTS_VALUE;       // Its last picture. The processor goes on after that
static int64_t chip_until;                  // It gets stuck if there's nothing new by then
static AVFrame *near_by;                    // A copy of one in memory that is fast to read

static int64_t clamped(int64_t v, int64_t low, int64_t high) { return v < low ? low : v > high ? high : v; }

// --- Reading ---

static int next_bytes(void *from, uint8_t *to, int most)
{
    struct way *w = from;
    ssize_t n = *stop ? 0 : pread(file, to, (size_t)most, w->at);
    if (n <= 0) return AVERROR_EOF;
    w->at += n;
    return (int)n;
}

static int64_t move(void *from, int64_t to, int whence)
{
    struct way *w = from;
    if (whence & AVSEEK_SIZE) return file_size;
    whence &= ~AVSEEK_FORCE;
    if (whence == SEEK_CUR) to += w->at;
    else if (whence == SEEK_END) to += file_size;
    return to < 0 ? AVERROR(EINVAL) : (w->at = to);
}

static int stopped(void *unused) { (void)unused; return *stop; }

static void way_close(struct way *w)
{
    avcodec_free_context(&w->decoder);
    av_packet_free(&w->packet);
    av_frame_free(&w->frame);
    if (w->in) {
        AVIOContext *bytes = w->in->pb;
        avformat_close_input(&w->in);
        if (bytes) av_freep(&bytes->buffer);
        avio_context_free(&bytes);
    }
    memset(w, 0, sizeof *w);
}

static bool way_open(struct way *w)
{
    memset(w, 0, sizeof *w);
    uint8_t *buffer = av_malloc(BUFFER);
    AVIOContext *bytes = buffer ? avio_alloc_context(buffer, BUFFER, 0, w, next_bytes, NULL, move) : NULL;
    w->in = bytes ? avformat_alloc_context() : NULL;
    if (!w->in) {
        if (bytes) av_freep(&bytes->buffer);
        else av_free(buffer);
        avio_context_free(&bytes);
        return false;
    }
    w->in->pb = bytes;
    w->in->interrupt_callback = (AVIOInterruptCB){ stopped, NULL };
    w->in->probesize = 1 << 20;
    w->in->max_analyze_duration = 2 * AV_TIME_BASE;
    w->in->max_streams = TILES_MOST + 8;
    w->in->flags |= AVFMT_FLAG_CUSTOM_IO;
    if (avformat_open_input(&w->in, NULL, NULL, NULL) < 0) { // Which also frees it, but not our bytes
        av_freep(&bytes->buffer);
        avio_context_free(&bytes);
        w->in = NULL;
        return false;
    }
    return true;
}

static AVCodecContext *decoder_for(const AVStream *stream, int threads, int64_t pixels)
{
    const AVCodec *codec = avcodec_find_decoder(stream->codecpar->codec_id);
    AVCodecContext *d = codec ? avcodec_alloc_context3(codec) : NULL;
    if (d) {
        d->pkt_timebase = stream->time_base;
        d->thread_count = threads;
        d->max_pixels = pixels;
        if (avcodec_parameters_to_context(d, stream->codecpar) < 0 || avcodec_open2(d, codec, NULL) < 0) avcodec_free_context(&d);
    }
    return d;
}

static bool way_choose(struct way *w, enum AVMediaType type, int threads)
{
    int i = av_find_best_stream(w->in, type, -1, -1, NULL, 0);
    if (i < 0 || w->in->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC) return false;
    w->stream = w->in->streams[i];
    if (type == AVMEDIA_TYPE_VIDEO && (w->stream->codecpar->width > SIDE_MOST || w->stream->codecpar->height > SIDE_MOST)) return false;
    for (unsigned k = 0; k < w->in->nb_streams; ++k) if ((int)k != i) w->in->streams[k]->discard = AVDISCARD_ALL;
    w->decoder = decoder_for(w->stream, threads, PIXELS_MOST);
    w->packet = av_packet_alloc();
    w->frame = av_frame_alloc();
    return w->decoder && w->packet && w->frame;
}

static int64_t begin_of(const struct way *w) { return w->in->start_time == AV_NOPTS_VALUE ? 0 : w->in->start_time; }
// ms since the film began
static int64_t when_of(const struct way *w, int64_t pts)
{
    return pts == AV_NOPTS_VALUE ? pts : (av_rescale_q(pts, w->stream->time_base, AV_TIME_BASE_Q) - begin_of(w)) / 1000;
}

// --- The phone's own decoder ---

static void chip_leave(void)
{
    if (by_chip) chip_stop();
    by_chip = torn = false;
    av_bsf_free(&plain);
    av_frame_free(&near_by);
}

static void chip_join(void)
{
    const AVStream *s = sight.stream;
    const AVCodecParameters *p = s->codecpar;
    bool h264 = p->codec_id == AV_CODEC_ID_H264;
    if ((!h264 && p->codec_id != AV_CODEC_ID_VP8) || (p->format != AV_PIX_FMT_YUV420P && p->format != AV_PIX_FMT_YUVJ420P) ||
        p->field_order > AV_FIELD_PROGRESSIVE) return;
    const AVBitStreamFilter *how = h264 ? av_bsf_get_by_name("h264_mp4toannexb") : NULL;
    by_chip = true;
    chip_at = s->start_time == AV_NOPTS_VALUE ? 0 : s->start_time;
    if (!chip_start(h264 ? CHIP_H264 : CHIP_VP8, p->width, p->height) ||
        (h264 && (av_bsf_alloc(how, &plain) < 0 || avcodec_parameters_copy(plain->par_in, p) < 0 || av_bsf_init(plain) < 0))) chip_leave();
}

// Whether no other picture is made from this one
static bool alone(const AVPacket *p)
{
    const uint8_t *d = p->data;
    for (int i = 0; plain && i + 3 < p->size; ++i)
        if (!d[i] && !d[i + 1] && d[i + 2] == 1 && (d[i + 3] & 31) >= 1 && (d[i + 3] & 31) <= 5) return !(d[i + 3] & 0x60);
    return false;
}

static void chip_hope(void) { chip_until = av_gettime_relative() + CHIP_MS * 1000; }

// Hands on the next coded picture. False if it didn't take that.
static bool chip_feed(void)
{
    AVPacket *p = sight.packet;
    int r = av_read_frame(sight.in, p);
    if (r < 0) {
        if (r != AVERROR_EOF && r != AVERROR_INVALIDDATA && !avio_feof(sight.in->pb)) return true;
        sight.ended = true;
        return chip_end();
    }
    enum AVDiscard leave = sight.decoder->skip_frame;
    int64_t when = p->pts, lasts = p->duration;
    bool good = true, mine = p->stream_index == sight.stream->index && p->size;
    if (mine && p->flags & AV_PKT_FLAG_KEY) torn = false;
    else if (mine && leave == AVDISCARD_NONKEY) torn = true;
    if (mine && !torn && (!plain || (av_bsf_send_packet(plain, p) >= 0 && av_bsf_receive_packet(plain, p) >= 0)) &&
        !(leave == AVDISCARD_NONREF && alone(p))) {
        // Some files don't say when a picture comes. FFmpeg's own decoder can work that out.
        good = when != AV_NOPTS_VALUE && chip_give(p->data, (size_t)p->size, when, lasts);
        chip_hope();
    }
    av_packet_unref(p);
    return good;
}

static bool chip_next(void)
{
    const AVCodecParameters *c = sight.stream->codecpar;
    AVFrame *f = sight.frame;
    struct chip_picture p;
    for (chip_hope(); !*stop;) {
        enum chip_said said = chip_take(&p);
        if (said == CHIP_OVER) return false;
        if (said == CHIP_PICTURE) {
            av_frame_unref(f);
            f->format = AV_PIX_FMT_NV12;
            f->width = p.w, f->height = p.h;
            f->data[0] = (uint8_t *)p.luma, f->data[1] = (uint8_t *)p.chroma;
            f->linesize[0] = f->linesize[1] = p.stride;
            f->best_effort_timestamp = chip_at = seen = p.when;
            f->duration = p.lasts;
            f->colorspace = c->color_space;
            f->color_range = c->color_range;
            return true;
        }
        if (said == CHIP_FAILED || av_gettime_relative() > chip_until) break;
        if (sight.ended || !chip_room()) chip_wait(50);
        else if (!chip_feed()) break;
    }
    if (*stop) return false;
    // The processor goes on, from the last picture before this place that stands for itself.
    chip_leave();
    avformat_seek_file(sight.in, sight.stream->index, INT64_MIN, chip_at, chip_at, 0);
    avcodec_flush_buffers(sight.decoder);
    sight.ended = false;
    return false;
}

// Out of the decoder's memory, where each look at a few bytes takes long
static const AVFrame *chip_copy(const AVFrame *f)
{
    if (!near_by || near_by->width != f->width || near_by->height != f->height) {
        av_frame_free(&near_by);
        if (!(near_by = av_frame_alloc())) return NULL;
        near_by->format = f->format;
        near_by->width = f->width, near_by->height = f->height;
        if (av_frame_get_buffer(near_by, 0) < 0) return NULL;
        near_by->colorspace = f->colorspace;
        near_by->color_range = f->color_range;
    }
    return av_frame_copy(near_by, f) < 0 ? NULL : near_by;
}

bool film_by_chip(void) { return by_chip; }

// The next frame that can be decoded. What can't is left out.
static bool way_next(struct way *w)
{
    if (w == &sight && by_chip) {
        bool any = chip_next();
        if (any || by_chip) return any;
    }
    for (int bad = 0; bad < BAD_MOST && !*stop;) {
        int r = avcodec_receive_frame(w->decoder, w->frame);
        if (!r && w == &sight && seen != AV_NOPTS_VALUE && w->frame->best_effort_timestamp <= seen) continue;
        if (!r) return true;
        if (r == AVERROR_EOF) return false;
        if (r != AVERROR(EAGAIN)) ++bad;
        else if (w->ended) return false;
        r = av_read_frame(w->in, w->packet);
        if (r < 0) {
            if (r != AVERROR_EOF && r != AVERROR_INVALIDDATA && ++bad < BAD_MOST && !avio_feof(w->in->pb)) continue;
            w->ended = true;
            avcodec_send_packet(w->decoder, NULL);
            continue;
        }
        if (w->packet->stream_index == w->stream->index && avcodec_send_packet(w->decoder, w->packet) < 0) ++bad;
        av_packet_unref(w->packet);
    }
    return false;
}

// --- Opening ---

static void copy_tag(char *out, size_t size, const AVDictionary *from, const char *name)
{
    const AVDictionaryEntry *e = av_dict_get(from, name, NULL, 0);
    if (e && !*out) av_strlcpy(out, e->value, size);
}

static int turned(const AVPacketSideData *data, int count)
{
    const AVPacketSideData *m = av_packet_side_data_get(data, count, AV_PKT_DATA_DISPLAYMATRIX);
    double angle = m && m->size >= 9 * sizeof(int32_t) ? av_display_rotation_get((const int32_t *)(const void *)m->data) : 0;
    if (!(angle >= -360 && angle <= 360)) return 0;
    return (int)((-angle + 360 + 45) / 90) & 3; // Quarters to the right
}
// As wide as it's meant to be seen, since some have oblong dots
static int wide(int w, AVFrame *f)
{
    AVRational shape = av_guess_sample_aspect_ratio(sight.in, sight.stream, f);
    return shape.num > 0 && shape.den > 0 ? (int)clamped(av_rescale(w, shape.num, shape.den), 1, 1 << 20) : w;
}
static int upright(void) { return turned(sight.stream->codecpar->coded_side_data, sight.stream->codecpar->nb_coded_side_data); }

void film_close(void)
{
    chip_leave();
    way_close(&sound);
    way_close(&sight);
    swr_free(&even);
    sws_freeContext(smaller);
    smaller = NULL;
    av_freep(&lying);
    av_channel_layout_uninit(&from_layout);
    from_rate = from_format = 0;
    heard_from = skip_to = seen = AV_NOPTS_VALUE;
    heard = 0;
    waiting = false;
}

int film_begin(bool chip)
{
    av_log_set_level(AV_LOG_QUIET);
    av_get_cpu_flags();
    return chip ? chip_open("qcom-venus-decoder") : -1;
}

static void begin(int fd, int64_t size, const volatile int *stop_when)
{
    film_close();
    file = fd;
    file_size = size;
    stop = stop_when;
}

bool film_open(int fd, int64_t size, const volatile int *stop_when, struct film_facts *facts)
{
    begin(fd, size, stop_when);
    *facts = (struct film_facts){0};
    if (!way_open(&sound)) return false;
    avformat_find_stream_info(sound.in, NULL);
    for (unsigned i = 0; i < sound.in->nb_streams; ++i) {
        const AVStream *s = sound.in->streams[i];
        if (!(s->disposition & AV_DISPOSITION_ATTACHED_PIC) || facts->cover) continue;
        facts->cover = s->attached_pic.data;
        facts->cover_size = (size_t)s->attached_pic.size;
    }
    copy_tag(facts->title, sizeof facts->title, sound.in->metadata, "title");
    copy_tag(facts->by, sizeof facts->by, sound.in->metadata, "artist");
    copy_tag(facts->by, sizeof facts->by, sound.in->metadata, "album_artist");
    // An Ogg file has them at its stream.
    for (unsigned i = 0; i < sound.in->nb_streams; ++i) {
        copy_tag(facts->title, sizeof facts->title, sound.in->streams[i]->metadata, "title");
        copy_tag(facts->by, sizeof facts->by, sound.in->streams[i]->metadata, "artist");
    }
    if (sound.in->duration > 0) facts->length = sound.in->duration / 1000;
    bool any = false;
    for (unsigned i = 0; i < sound.in->nb_streams; ++i) {
        const AVStream *s = sound.in->streams[i];
        any |= s->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !(s->disposition & AV_DISPOSITION_ATTACHED_PIC);
    }
    facts->sound = way_choose(&sound, AVMEDIA_TYPE_AUDIO, 1);
    if (any && !*stop && way_open(&sight)) {
        avformat_find_stream_info(sight.in, NULL);
        facts->sight = way_choose(&sight, AVMEDIA_TYPE_VIDEO, 2);
    }
    if (facts->sight) {
        const AVCodecParameters *p = sight.stream->codecpar;
        int w = wide(p->width, NULL);
        bool across = upright() & 1;
        facts->w = across ? p->height : w;
        facts->h = across ? w : p->height;
        chip_join();
    } else way_close(&sight);
    if (!facts->sound && !facts->cover) way_close(&sound);
    return facts->sound || facts->sight;
}

// --- Moving ---

static void restart(struct way *w)
{
    if (w == &sight && by_chip) {
        if (plain) av_bsf_flush(plain);
        torn = false;
        if (!chip_jump()) chip_leave();
    }
    if (w == &sight) seen = AV_NOPTS_VALUE;
    avcodec_flush_buffers(w->decoder);
    w->ended = false;
}

int64_t film_go(int64_t to, bool onward)
{
    if (to < 0) to = 0;
    if (sight.decoder) {
        int64_t at = to * 1000 + begin_of(&sight);
        chip_at = av_rescale_q(at, AV_TIME_BASE_Q, sight.stream->time_base);
        // To a picture that stands for itself: the one before, or when going on the next one
        // if it's the one that we have already passed.
        if (avformat_seek_file(sight.in, -1, INT64_MIN, at, at, 0) < 0) avformat_seek_file(sight.in, -1, INT64_MIN, at, INT64_MAX, 0);
        restart(&sight);
        sight.decoder->skip_frame = AVDISCARD_DEFAULT;
        sight.decoder->skip_loop_filter = AVDISCARD_DEFAULT;
        waiting = way_next(&sight);
        int64_t here = waiting ? when_of(&sight, sight.frame->best_effort_timestamp) : to;
        if (onward && here != AV_NOPTS_VALUE && here + 1000 < to) {
            // Too far back. What lies between goes by unseen. If that takes too long it's
            // the next one that stands for itself.
            sight.decoder->skip_loop_filter = AVDISCARD_ALL;
            sight.decoder->skip_frame = AVDISCARD_NONREF;
            int64_t until = av_gettime_relative() + GO_MOST * 1000;
            while (here != AV_NOPTS_VALUE && here < to && av_gettime_relative() < until && (waiting = way_next(&sight)))
                here = when_of(&sight, sight.frame->best_effort_timestamp);
            if (waiting && here < to && avformat_seek_file(sight.in, -1, at, at, INT64_MAX, 0) >= 0) {
                restart(&sight);
                waiting = way_next(&sight);
                here = waiting ? when_of(&sight, sight.frame->best_effort_timestamp) : to;
            }
            sight.decoder->skip_frame = AVDISCARD_DEFAULT;
            sight.decoder->skip_loop_filter = AVDISCARD_DEFAULT;
        }
        if (here != AV_NOPTS_VALUE && waiting) to = here > 0 ? here : 0;
    }
    if (sound.decoder) {
        int64_t at = to * 1000 + begin_of(&sound);
        if (avformat_seek_file(sound.in, -1, INT64_MIN, at, at, 0) < 0) avformat_seek_file(sound.in, -1, INT64_MIN, at, INT64_MAX, 0);
        restart(&sound);
        if (even) swr_close(even), swr_init(even);
        heard_from = AV_NOPTS_VALUE;
        skip_to = to;
    }
    return to;
}

// --- Sound ---

static bool fit_sound(const AVFrame *f)
{
    if (even && from_rate == f->sample_rate && from_format == f->format && !av_channel_layout_compare(&from_layout, &f->ch_layout)) return true;
    swr_free(&even);
    AVChannelLayout two = AV_CHANNEL_LAYOUT_STEREO;
    if (swr_alloc_set_opts2(&even, &two, AV_SAMPLE_FMT_S16, FILM_RATE, &f->ch_layout, f->format, f->sample_rate, 0, NULL) < 0 || swr_init(even) < 0) {
        swr_free(&even);
        return false;
    }
    from_rate = f->sample_rate;
    from_format = f->format;
    return av_channel_layout_copy(&from_layout, &f->ch_layout) >= 0;
}

int film_hear(int16_t *out, int most, int64_t *when)
{
    int have = 0;
    *when = 0;
    while (sound.decoder && have < most && !*stop) {
        uint8_t *to = (uint8_t *)(out + 2 * have);
        // What the last frame left over comes first.
        int n = even ? swr_convert(even, &to, most - have, NULL, 0) : 0;
        if (n <= 0) {
            if (!way_next(&sound)) break;
            AVFrame *f = sound.frame;
            int64_t at = when_of(&sound, f->best_effort_timestamp);
            if (f->sample_rate < 1000 || f->sample_rate > 768000 || !fit_sound(f)) continue;
            if (skip_to != AV_NOPTS_VALUE && at != AV_NOPTS_VALUE) {
                if (at + (int64_t)f->nb_samples * 1000 / f->sample_rate <= skip_to) continue;
                skip_to = AV_NOPTS_VALUE;
            }
            // A gap in the file, or its first sound: this is where the count begins.
            int64_t due = heard_from == AV_NOPTS_VALUE ? AV_NOPTS_VALUE : heard_from + heard * 1000 / FILM_RATE;
            if (at != AV_NOPTS_VALUE && (due == AV_NOPTS_VALUE || at > due + 200 || at < due - 200)) {
                heard_from = at;
                heard = 0;
                if (have) {               // Its first sound waits for the next call, which then says when.
                    swr_convert(even, NULL, 0, (const uint8_t **)f->extended_data, f->nb_samples);
                    break;
                }
            } else if (due == AV_NOPTS_VALUE) heard_from = heard = 0;
            n = swr_convert(even, &to, most - have, (const uint8_t **)f->extended_data, f->nb_samples);
            if (n <= 0) continue;
        }
        if (!have) *when = heard_from + heard * 1000 / FILM_RATE;
        have += n;
        heard += n;
    }
    return have;
}

// --- Pictures ---

static enum AVPixelFormat plain_format(enum AVPixelFormat f, bool *full)
{
    // The old names for pictures that use all values
    *full |= f == AV_PIX_FMT_YUVJ420P || f == AV_PIX_FMT_YUVJ422P || f == AV_PIX_FMT_YUVJ444P || f == AV_PIX_FMT_YUVJ440P;
    return f == AV_PIX_FMT_YUVJ420P ? AV_PIX_FMT_YUV420P : f == AV_PIX_FMT_YUVJ422P ? AV_PIX_FMT_YUV422P :
        f == AV_PIX_FMT_YUVJ444P ? AV_PIX_FMT_YUV444P : f == AV_PIX_FMT_YUVJ440P ? AV_PIX_FMT_YUV440P : f;
}

// Draws a frame w by h in that format
static bool scale(SwsContext **with, const AVFrame *f, enum AVPixelFormat format, int how, int w, int h, uint8_t *out, int stride)
{
    bool full = f->color_range == AVCOL_RANGE_JPEG;
    enum AVPixelFormat from = plain_format(f->format, &full);
    SwsContext *last = *with;
    *with = sws_getCachedContext(last, f->width, f->height, from, w, h, format, how, NULL, NULL, NULL);
    if (!*with) return false;
    int space = f->colorspace == AVCOL_SPC_BT709 || (f->colorspace == AVCOL_SPC_UNSPECIFIED && f->height >= 720) ? SWS_CS_ITU709 :
        f->colorspace == AVCOL_SPC_BT2020_NCL ? SWS_CS_BT2020 : SWS_CS_ITU601;
    if (*with != last) sws_setColorspaceDetails(*with, sws_getCoefficients(space), full, sws_getCoefficients(SWS_CS_ITU601), 1, 0, 1 << 16, 1 << 16);
    uint8_t *const to[4] = { out };
    const int strides[4] = { stride };
    return sws_scale(*with, (const uint8_t *const *)f->data, f->linesize, 0, f->height, to, strides) > 0;
}

// Two bytes of each pixel, turned to the right by quarters
static void turn_to(uint16_t *out, const uint16_t *from, int w, int h, int turn)
{
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int i = turn == 1 ? x * h + h - 1 - y : turn == 2 ? (h - 1 - y) * w + w - 1 - x : (w - 1 - x) * h + y;
            out[i] = from[y * w + x];
        }
}

static void hurry(int64_t late)
{
    AVCodecContext *d = sight.decoder;
    if (late > VERY_LATE) d->skip_frame = AVDISCARD_NONKEY;
    else if (late > LATE) d->skip_frame = d->skip_frame == AVDISCARD_NONKEY ? AVDISCARD_NONKEY : AVDISCARD_NONREF;
    else if (late <= 0) d->skip_frame = AVDISCARD_DEFAULT;
    if (late > LATE) d->skip_loop_filter = AVDISCARD_ALL; // It stays off. Most of its work wouldn't be seen on this screen
}

bool film_see(uint16_t *out, int *w, int *h, int turn, int64_t at, int64_t *when)
{
    AVFrame *f = sight.frame;
    if (!sight.decoder) return false;
    for (;; waiting = false) {
        if (!waiting && !way_next(&sight)) return false;
        waiting = true;
        int64_t here = when_of(&sight, f->best_effort_timestamp), lasts = av_rescale_q(f->duration, sight.stream->time_base, (AVRational){ 1, 1000 });
        *when = here == AV_NOPTS_VALUE ? at : here;
        if (here == AV_NOPTS_VALUE) break;
        hurry(at - here);
        if (here + clamped(lasts, 1, 1000) > at) break;
        if (*stop) return false;
    }
    waiting = false;
    double across = wide(f->width, f), high = f->height;
    turn = (turn + upright()) & 3;
    int room_w = turn & 1 ? *h : *w, room_h = turn & 1 ? *w : *h;
    double fit = room_w / across < room_h / high ? room_w / across : room_h / high;
    int to_w = (int)clamped((int64_t)(across * fit + .5), 2, room_w), to_h = (int)clamped((int64_t)(high * fit + .5), 2, room_h);
    if (turn && !lying && !(lying = av_malloc(320 * 320 * 2))) return false;
    uint16_t *to = turn ? lying : out;
    const AVFrame *from = by_chip ? chip_copy(f) : f;
    if (!from || !scale(&smaller, from, AV_PIX_FMT_RGB565, SWS_FAST_BILINEAR, to_w, to_h, (uint8_t *)to, to_w * 2)) return false;
    if (turn) turn_to(out, lying, to_w, to_h, turn);
    *w = turn & 1 ? to_h : to_w;
    *h = turn & 1 ? to_w : to_h;
    return true;
}

// --- Pictures of phones ---

// A large one comes in tiles. Each lies in a stream of its own.
struct canvas { uint8_t *out; int w, h, step; };     // Every `step`th pixel, 1, 2, 4 or 8

static bool lay(struct canvas *c, AVCodecContext *d, AVPacket *packet, AVFrame *f, int x, int y)
{
    if (avcodec_send_packet(d, packet) < 0) return false;
    avcodec_send_packet(d, NULL);
    if (avcodec_receive_frame(d, f) < 0) return false;
    int w = f->width / c->step, h = f->height / c->step, left = x / c->step, top = y / c->step;
    SwsContext *with = NULL;
    bool good = false;
    if (w < 1 || h < 1 || left < 0 || top < 0 || left >= c->w || top >= c->h) return true;
    // The last ones may reach over the edge.
    uint8_t *tile = left + w > c->w || top + h > c->h ? av_malloc((size_t)w * 3 * (size_t)h) : NULL;
    uint8_t *at = c->out + ((size_t)top * (size_t)c->w + (size_t)left) * 3;
    if (tile) {
        good = scale(&with, f, AV_PIX_FMT_RGB24, SWS_AREA, w, h, tile, w * 3);
        int across = left + w > c->w ? c->w - left : w;
        for (int i = 0; good && i < h && top + i < c->h; ++i) memcpy(at + (size_t)i * (size_t)c->w * 3, tile + (size_t)i * (size_t)w * 3, (size_t)across * 3);
        av_free(tile);
    } else if (left + w <= c->w && top + h <= c->h) good = scale(&with, f, AV_PIX_FMT_RGB24, SWS_AREA, w, h, at, c->w * 3);
    sws_freeContext(with);
    return good;
}

static uint8_t *turn_still(uint8_t *from, int *w, int *h, int turn)
{
    int across = *w, down = *h;
    uint8_t *out = turn ? malloc((size_t)across * (size_t)down * 3) : NULL;
    if (!out) return from;
    for (int y = 0; y < down; ++y)
        for (int x = 0; x < across; ++x) {
            size_t i = turn == 1 ? (size_t)x * (size_t)down + (size_t)(down - 1 - y) : turn == 2 ? (size_t)(down - 1 - y) * (size_t)across + (size_t)(across - 1 - x) :
                (size_t)(across - 1 - x) * (size_t)down + (size_t)y;
            memcpy(out + i * 3, from + ((size_t)y * (size_t)across + (size_t)x) * 3, 3);
        }
    free(from);
    if (turn & 1) *w = down, *h = across;
    return out;
}

uint8_t *still_read(int fd, int64_t size, int most, const volatile int *stop_when, int *w, int *h)
{
    begin(fd, size, stop_when);
    struct way *in = &sight;
    uint8_t *out = NULL;
    AVPacket *packet = NULL;
    AVFrame *f = NULL;
    if (!way_open(in)) return NULL;
    // The first grid. Without one it's the first picture.
    const AVStreamGroup *group = NULL;
    const AVStreamGroupTileGrid *grid = NULL;
    for (unsigned i = 0; i < in->in->nb_stream_groups && !grid; ++i) {
        const AVStreamGroup *g = in->in->stream_groups[i];
        if (g->type == AV_STREAM_GROUP_PARAMS_TILE_GRID) group = g, grid = g->params.tile_grid;
    }
    int turn = 0, left = 0, top = 0, only = -1;
    if (grid) {
        *w = grid->width, *h = grid->height, left = grid->horizontal_offset, top = grid->vertical_offset;
        turn = turned(grid->coded_side_data, grid->nb_coded_side_data);
    } else {
        for (unsigned i = 0; i < in->in->nb_streams && only < 0; ++i)
            if (in->in->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) only = (int)i;
        if (only < 0) goto done;
        const AVCodecParameters *p = in->in->streams[only]->codecpar;
        *w = p->width, *h = p->height;
        turn = turned(p->coded_side_data, p->nb_coded_side_data);
    }
    struct canvas c = { .step = 1 };
    while (c.step < 16 && (*w / c.step > most || *h / c.step > most)) c.step *= 2;
    c.w = *w / c.step, c.h = *h / c.step;
    if (c.w < 1 || c.h < 1 || c.w > most || c.h > most || (grid && grid->nb_tiles > TILES_MOST)) goto done;
    out = c.out = calloc((size_t)c.w * (size_t)c.h, 3);
    packet = av_packet_alloc();
    f = av_frame_alloc();
    int laid = 0;
    while (out && packet && f && !*stop && av_read_frame(in->in, packet) >= 0) {
        // One packet is a whole picture, and may be in more than one place.
        AVStream *s = in->in->streams[packet->stream_index];
        for (unsigned i = 0; i < (grid ? grid->nb_tiles : 1); ++i) {
            if (grid ? grid->offsets[i].idx >= group->nb_streams || group->streams[grid->offsets[i].idx] != s : packet->stream_index != only) continue;
            AVCodecContext *d = decoder_for(s, 1, STILL_MOST);
            laid += d && lay(&c, d, packet, f, grid ? grid->offsets[i].horizontal - left : 0, grid ? grid->offsets[i].vertical - top : 0);
            av_frame_unref(f);
            avcodec_free_context(&d);
        }
        av_packet_unref(packet);
        if (!grid && laid) break;
    }
    if (!laid) {
        free(out);
        out = NULL;
    }
    *w = c.w, *h = c.h;
    if (out) out = turn_still(out, w, h, turn);
done:
    av_packet_free(&packet);
    av_frame_free(&f);
    film_close();
    return out;
}
