/* Self-contained one-second WebM round trip. Only in-memory sources and sinks. */
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <gst/audio/audio.h>
#include <gst/video/video.h>
#include <stdio.h>
#include <string.h>

enum { WIDTH = 240, HEIGHT = 144, FRAMES = 10, RATE = 48000,
       PACKET = RATE / 50, WINDOW = RATE / FRAMES, LIMIT = 1024 * 1024 };
static const guint8 colours[][3] = {
    {81, 90, 240}, {145, 54, 34}, {41, 240, 110}, {235, 128, 128}
};

static GstElement *start(const char *text)
{
    GError *error = NULL;
    GstElement *p = gst_parse_launch(text, &error);
    if (p && !error && gst_element_set_state(p, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE)
        return p;
    g_printerr("OpenFlip AV setup failed: %s\n", error ? error->message : "state change");
    g_clear_error(&error);
    if (p) {
        gst_element_set_state(p, GST_STATE_NULL);
        gst_object_unref(p);
    }
    return NULL;
}

/* Both pipelines have a bounded, known input and retain samples through EOS. */
static gboolean finish(GstElement *p)
{
    GstBus *bus = gst_element_get_bus(p);
    GstMessage *m = gst_bus_timed_pop_filtered(bus, 12 * GST_SECOND,
                                                GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
    gboolean ok = m && GST_MESSAGE_TYPE(m) == GST_MESSAGE_EOS;
    if (!ok) {
        GError *error = NULL;
        if (m) gst_message_parse_error(m, &error, NULL);
        g_printerr("OpenFlip AV pipeline failed: %s\n", error ? error->message : "timeout");
        g_clear_error(&error);
    }
    if (m) gst_message_unref(m);
    gst_object_unref(bus);
    return ok;
}

static gboolean push(GstElement *src, GstBuffer *buf, unsigned start, unsigned n, unsigned rate)
{
    GST_BUFFER_PTS(buf) = gst_util_uint64_scale(start, GST_SECOND, rate);
    GST_BUFFER_DURATION(buf) = gst_util_uint64_scale(start + n, GST_SECOND, rate) - GST_BUFFER_PTS(buf);
    return gst_app_src_push_buffer(GST_APP_SRC(src), buf) == GST_FLOW_OK;
}

static gboolean generate(GstElement *p)
{
    GstElement *video = gst_bin_get_by_name(GST_BIN(p), "video");
    GstElement *audio = gst_bin_get_by_name(GST_BIN(p), "audio");
    gboolean ok = TRUE;
    guint32 seed = 17;
    for (unsigned i = 0; i < FRAMES && ok; ++i) {
        guint8 *frame = g_malloc(WIDTH * HEIGHT * 3 / 2);
        guint8 *out = frame;
        for (unsigned c = 0; c < 3; ++c) {
            unsigned width = c ? WIDTH / 2 : WIDTH;
            unsigned height = c ? HEIGHT / 2 : HEIGHT;
            for (unsigned y = 0; y < height; ++y)
                for (unsigned bar = 0; bar < 4; ++bar) {
                    memset(out, colours[(i + bar) % 4][c], width / 4);
                    out += width / 4;
                }
        }
        ok = push(video, gst_buffer_new_wrapped(frame, out - frame), i, 1, FRAMES);
        /* Alternate 100 ms windows of deterministic test noise and silence.
         * The leftmost colour changes at exactly the same boundaries. */
        for (unsigned j = 0; j < WINDOW && ok; j += PACKET) {
            guint8 *pcm = g_malloc(PACKET * 2);
            for (unsigned k = 0; k < PACKET; ++k) {
                seed = seed * 1664525u + 1013904223u;
                int value = (i & 1) ? 0 : (int)(seed >> 18) - 8192;
                GST_WRITE_UINT16_LE(pcm + k * 2, (guint16)value);
            }
            ok = push(audio, gst_buffer_new_wrapped(pcm, PACKET * 2), i * WINDOW + j, PACKET, RATE);
        }
    }
    ok = ok && gst_app_src_end_of_stream(GST_APP_SRC(video)) == GST_FLOW_OK &&
         gst_app_src_end_of_stream(GST_APP_SRC(audio)) == GST_FLOW_OK;
    gst_object_unref(video);
    gst_object_unref(audio);
    return ok;
}

/* Our byte array supports offset writes. Let webmmux finalize the duration
 * and cue table so the same bytes can be used as a finite browser clip. */
static GstPadProbeReturn byte_seek(GstPad *pad, GstPadProbeInfo *info, gpointer data)
{
    (void)pad;
    (void)data;
    GstQuery *query = GST_PAD_PROBE_INFO_QUERY(info);
    if (GST_QUERY_TYPE(query) == GST_QUERY_SEEKING) {
        GstFormat format;
        gst_query_parse_seeking(query, &format, NULL, NULL, NULL);
        if (format == GST_FORMAT_BYTES) {
            gst_query_set_seeking(query, format, TRUE, 0, -1);
            return GST_PAD_PROBE_HANDLED;
        }
    }
    return GST_PAD_PROBE_OK;
}

static GstBuffer *encode(void)
{
    GstElement *p = start(
        "webmmux name=mux streamable=false ! appsink name=stream sync=false wait-on-eos=false "
        "appsrc name=video format=time ! video/x-raw,format=I420,width=240,height=144,framerate=10/1 "
        "! vp8enc threads=1 deadline=1 lag-in-frames=0 keyframe-max-dist=5 target-bitrate=300000 "
        "! queue ! mux.video_0 "
        "appsrc name=audio format=time ! audio/x-raw,format=S16LE,rate=48000,channels=1,layout=interleaved "
        "! opusenc bitrate=64000 frame-size=20 ! queue ! mux.audio_0");
    if (!p) return NULL;
    GstElement *sink = gst_bin_get_by_name(GST_BIN(p), "stream");
    GstPad *pad = gst_element_get_static_pad(sink, "sink");
    gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_QUERY_DOWNSTREAM, byte_seek, NULL, NULL);
    gst_object_unref(pad);
    GByteArray *bytes = g_byte_array_new();
    gboolean updated = FALSE;
    gboolean ok = generate(p) && finish(p);
    GstSample *sample;
    while (ok && (sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 0))) {
        GstMapInfo info;
        GstBuffer *buf = gst_sample_get_buffer(sample);
        ok = buf && gst_buffer_map(buf, &info, GST_MAP_READ);
        if (ok) {
            guint64 pos = GST_BUFFER_OFFSET(buf);
            ok = pos <= bytes->len && info.size <= LIMIT - pos;
            if (ok && info.size) {
                if (pos < bytes->len) updated = TRUE;
                if (pos + info.size > bytes->len) g_byte_array_set_size(bytes, pos + info.size);
                memcpy(bytes->data + pos, info.data, info.size);
            }
            gst_buffer_unmap(buf, &info);
        }
        gst_sample_unref(sample);
    }
    gst_element_set_state(p, GST_STATE_NULL);
    gst_object_unref(sink);
    gst_object_unref(p);
    /* The second pipeline receives serialized bytes only, no upstream
     * timestamps, caps or frames can bypass the demuxer. */
    gsize size = bytes->len;
    if (!ok || !updated || size < 4 || memcmp(bytes->data, "\x1a\x45\xdf\xa3", 4)) {
        g_byte_array_unref(bytes);
        return NULL;
    }
    return gst_buffer_new_wrapped(g_byte_array_free(bytes, FALSE), size);
}

static GstClockTime running_time(GstSample *sample)
{
    GstBuffer *buf = gst_sample_get_buffer(sample);
    const GstSegment *seg = gst_sample_get_segment(sample);
    if (!buf || !seg || seg->format != GST_FORMAT_TIME || !GST_BUFFER_PTS_IS_VALID(buf))
        return GST_CLOCK_TIME_NONE;
    return gst_segment_to_running_time(seg, GST_FORMAT_TIME, GST_BUFFER_PTS(buf));
}

static gboolean video_frame(GstSample *sample, unsigned i)
{
    GstVideoInfo info;
    GstVideoFrame frame;
    if (!gst_video_info_from_caps(&info, gst_sample_get_caps(sample)) ||
        GST_VIDEO_INFO_FORMAT(&info) != GST_VIDEO_FORMAT_I420 ||
        GST_VIDEO_INFO_WIDTH(&info) != WIDTH || GST_VIDEO_INFO_HEIGHT(&info) != HEIGHT ||
        !gst_video_frame_map(&frame, &info, gst_sample_get_buffer(sample), GST_MAP_READ)) return FALSE;
    gboolean ok = TRUE;
    for (unsigned c = 0; c < 3; ++c) {
        unsigned w = GST_VIDEO_FRAME_COMP_WIDTH(&frame, c);
        int y = GST_VIDEO_FRAME_COMP_HEIGHT(&frame, c) / 2;
        guint8 *row = GST_VIDEO_FRAME_COMP_DATA(&frame, c) + y * GST_VIDEO_FRAME_COMP_STRIDE(&frame, c);
        for (unsigned bar = 0; bar < 4; ++bar) {
            int actual = row[(2 * bar + 1) * w / 8];
            int expected = colours[(bar + i) % 4][c];
            if (ABS(actual - expected) > 12) ok = FALSE;
        }
    }
    gst_video_frame_unmap(&frame);
    return ok;
}

struct decoded {
    unsigned frames, samples;
    GstClockTime pts[FRAMES], max_skew;
    guint64 energy[FRAMES];
};

static gboolean audio_packet(GstSample *sample, struct decoded *d)
{
    GstAudioInfo info;
    GstBuffer *buf = gst_sample_get_buffer(sample);
    GstMapInfo map;
    GstClockTime pts = running_time(sample);
    if (!GST_CLOCK_TIME_IS_VALID(pts) ||
        !gst_audio_info_from_caps(&info, gst_sample_get_caps(sample)) ||
        GST_AUDIO_INFO_FORMAT(&info) != GST_AUDIO_FORMAT_S16LE ||
        GST_AUDIO_INFO_CHANNELS(&info) != 1 || GST_AUDIO_INFO_RATE(&info) != RATE ||
        !gst_buffer_map(buf, &map, GST_MAP_READ)) return FALSE;
    gboolean ok = map.size && !(map.size % 2) && map.size / 2 <= RATE - d->samples;
    for (unsigned j = 0; ok && j < map.size / 2; ++j, ++d->samples) {
        unsigned i = d->samples / WINDOW;
        unsigned offset = d->samples % WINDOW;
        /* Compare actual decoded audio timestamps against each video
         * boundary, including inside packets split by Opus pre-skip. */
        if (!j || !offset) {
            GstClockTime at = pts + gst_util_uint64_scale(j, GST_SECOND, RATE);
            GstClockTime ref = d->pts[i] + gst_util_uint64_scale(offset, GST_SECOND, RATE);
            GstClockTime skew = at > ref ? at - ref : ref - at;
            d->max_skew = MAX(d->max_skew, skew);
        }
        if (offset >= WINDOW / 4 && offset < 3 * WINDOW / 4) {
            int value = (gint16)GST_READ_UINT16_LE(map.data + 2 * j);
            d->energy[i] += ABS(value);
        }
    }
    gst_buffer_unmap(buf, &map);
    return ok;
}

static gboolean decode(GstBuffer *stream, struct decoded *d)
{
    GstElement *p = start(
        "appsrc name=source format=bytes ! video/webm ! matroskademux name=d "
        "d.video_0 ! queue ! avdec_vp8 max-threads=1 ! appsink name=video sync=false wait-on-eos=false "
        "d.audio_0 ! queue ! opusdec ! appsink name=audio sync=false wait-on-eos=false");
    if (!p) {
        gst_buffer_unref(stream);
        return FALSE;
    }
    GstElement *src = gst_bin_get_by_name(GST_BIN(p), "source");
    GstElement *video = gst_bin_get_by_name(GST_BIN(p), "video");
    GstElement *audio = gst_bin_get_by_name(GST_BIN(p), "audio");
    gboolean ok = gst_app_src_push_buffer(GST_APP_SRC(src), stream) == GST_FLOW_OK &&
                  gst_app_src_end_of_stream(GST_APP_SRC(src)) == GST_FLOW_OK && finish(p);
    GstSample *sample;
    while (ok && (sample = gst_app_sink_try_pull_sample(GST_APP_SINK(video), 0))) {
        unsigned i = d->frames;
        ok = i < FRAMES && running_time(sample) == gst_util_uint64_scale(i, GST_SECOND, FRAMES) &&
             video_frame(sample, i);
        if (ok) d->pts[d->frames++] = running_time(sample);
        gst_sample_unref(sample);
    }
    ok = ok && d->frames == FRAMES;
    while (ok && (sample = gst_app_sink_try_pull_sample(GST_APP_SINK(audio), 0))) {
        ok = audio_packet(sample, d);
        gst_sample_unref(sample);
    }
    ok = ok && d->samples == RATE && d->max_skew <= GST_MSECOND;
    for (unsigned i = 0; ok && i < FRAMES; ++i) {
        guint64 mean = d->energy[i] / (WINDOW / 2);
        ok = (i & 1) ? mean < 100 : mean > 500;
    }
    gst_element_set_state(p, GST_STATE_NULL);
    gst_object_unref(src);
    gst_object_unref(video);
    gst_object_unref(audio);
    gst_object_unref(p);
    return ok;
}

int main(int argc, char **argv)
{
    gboolean export = argc == 2 && !strcmp(argv[1], "--webm-stdout");
    if (argc != 1 && !export) {
        g_printerr("Usage: arm-av [--webm-stdout]\n");
        return 2;
    }
    gst_init(NULL, NULL);
    GstBuffer *stream = encode();
    struct decoded d = {0};
    gboolean ok = stream && decode(gst_buffer_ref(stream), &d);
    if (ok && export) {
        GstMapInfo map;
        ok = gst_buffer_map(stream, &map, GST_MAP_READ);
        if (ok) {
            ok = fwrite(map.data, 1, map.size, stdout) == map.size && !fflush(stdout);
            gst_buffer_unmap(stream, &map);
        }
    }
    if (stream) gst_buffer_unref(stream);
    gst_deinit();
    fprintf(export ? stderr : stdout,
            "OPENFLIP_ARM_AV_%s webm vp8+opus 240x144 frames=%u samples=%u max_skew_us=%" G_GUINT64_FORMAT "\n",
            ok ? "OK" : "FAIL", d.frames, d.samples, d.max_skew / GST_USECOND);
    return ok ? 0 : 1;
}
