/* Silent, generated colour bars through the actual playback SDK codecs. */
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <string.h>

enum { WIDTH = 240, HEIGHT = 144, FPS = 12, FRAMES = 12 };
static const guint8 colours[][3] = {
    {81, 90, 240}, {145, 54, 34}, {41, 240, 110}, {235, 128, 128}
};

#ifdef OPENFLIP_TEST_H264
static const char decoder_name[] = "avdec_h264";
static const char pipeline_text[] =
    "appsrc name=source format=time ! video/x-h264,stream-format=byte-stream,alignment=au,"
    "width=240,height=144,framerate=12/1 ! h264parse ! avdec_h264 name=decoder max-threads=1 "
    "! appsink name=sink sync=false";

static GstBuffer *bars(unsigned index)
{
    char name[32];
    g_snprintf(name, sizeof name, "h264-%u.au", index);
    gchar *data = NULL;
    gsize size = 0;
    if (!g_file_get_contents(name, &data, &size, NULL)) return NULL;
    return gst_buffer_new_wrapped(data, size);
}
#else
static const char decoder_name[] = "avdec_vp8";
static const char pipeline_text[] =
    "appsrc name=source format=time ! video/x-raw,format=I420,width=240,height=144,framerate=12/1 "
    "! vp8enc threads=1 deadline=1 lag-in-frames=0 keyframe-max-dist=6 target-bitrate=300000 "
    "! video/x-vp8 ! avdec_vp8 name=decoder max-threads=1 ! appsink name=sink sync=false";

static GstBuffer *bars(unsigned index)
{
    GstBuffer *buffer = gst_buffer_new_allocate(NULL, WIDTH * HEIGHT * 3 / 2, NULL);
    GstMapInfo info;
    if (!buffer || !gst_buffer_map(buffer, &info, GST_MAP_WRITE)) {
        if (buffer) gst_buffer_unref(buffer);
        return NULL;
    }
    guint8 *dst = info.data;
    for (unsigned c = 0; c < 3; ++c) {
        unsigned width = c ? WIDTH / 2 : WIDTH;
        unsigned height = c ? HEIGHT / 2 : HEIGHT;
        for (unsigned y = 0; y < height; ++y)
            for (unsigned bar = 0; bar < 4; ++bar) {
                memset(dst, colours[(bar + index) % 4][c], width / 4);
                dst += width / 4;
            }
    }
    gst_buffer_unmap(buffer, &info);
    return buffer;
}
#endif

static gboolean check_frame(GstSample *sample, unsigned index)
{
    GstBuffer *buffer = gst_sample_get_buffer(sample);
    GstVideoInfo info;
    GstVideoFrame frame;
    if (!buffer || !gst_video_info_from_caps(&info, gst_sample_get_caps(sample)) ||
        GST_VIDEO_INFO_FORMAT(&info) != GST_VIDEO_FORMAT_I420 ||
        GST_VIDEO_INFO_WIDTH(&info) != WIDTH || GST_VIDEO_INFO_HEIGHT(&info) != HEIGHT ||
        GST_BUFFER_PTS(buffer) != gst_util_uint64_scale(index, GST_SECOND, FPS) ||
        !gst_video_frame_map(&frame, &info, buffer, GST_MAP_READ)) return FALSE;
    gboolean ok = TRUE;
    for (unsigned c = 0; c < 3; ++c) {
        int width = GST_VIDEO_FRAME_COMP_WIDTH(&frame, c);
        int y = GST_VIDEO_FRAME_COMP_HEIGHT(&frame, c) / 2;
        guint8 *row = GST_VIDEO_FRAME_COMP_DATA(&frame, c) +
                      y * GST_VIDEO_FRAME_COMP_STRIDE(&frame, c);
        for (unsigned bar = 0; bar < 4; ++bar) {
            int expected = colours[(bar + index) % 4][c];
            int actual = row[(2 * bar + 1) * width / 8];
            if (ABS(actual - expected) > 12) ok = FALSE;
        }
    }
    gst_video_frame_unmap(&frame);
    return ok;
}

static GstPadProbeReturn compressed(GstPad *pad, GstPadProbeInfo *info, gpointer data)
{
    (void)pad;
    GstBuffer *buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    if (buffer && gst_buffer_get_size(buffer)) g_atomic_int_inc((gint *)data);
    return GST_PAD_PROBE_OK;
}

int main(void)
{
    gst_init(NULL, NULL);
    GError *error = NULL;
    GstElement *pipeline = gst_parse_launch(pipeline_text, &error);
    if (!pipeline || error) {
        g_printerr("OPENFLIP_ARM_VIDEO_FAIL pipeline %s\n", error ? error->message : "missing");
        if (pipeline) gst_object_unref(pipeline);
        g_clear_error(&error);
        return 1;
    }
    GstElement *source = gst_bin_get_by_name(GST_BIN(pipeline), "source");
    GstElement *sink = gst_bin_get_by_name(GST_BIN(pipeline), "sink");
    GstElement *decoder = gst_bin_get_by_name(GST_BIN(pipeline), "decoder");
    GstPad *input = gst_element_get_static_pad(decoder, "sink");
    GstBus *bus = gst_element_get_bus(pipeline);
    gint encoded = 0;
    unsigned count = 0;
    gst_pad_add_probe(input, GST_PAD_PROBE_TYPE_BUFFER, compressed, &encoded, NULL);
    gboolean ok = gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
    for (unsigned i = 0; ok && i < FRAMES; ++i) {
        GstBuffer *buffer = bars(i);
        if (!buffer) {
            ok = FALSE;
            break;
        }
        GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(i, GST_SECOND, FPS);
        GST_BUFFER_DURATION(buffer) = gst_util_uint64_scale(i + 1, GST_SECOND, FPS) -
                                     GST_BUFFER_PTS(buffer);
        ok = gst_app_src_push_buffer(GST_APP_SRC(source), buffer) == GST_FLOW_OK;
    }
    if (ok) ok = gst_app_src_end_of_stream(GST_APP_SRC(source)) == GST_FLOW_OK;
    while (ok) {
        GstSample *sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 5 * GST_SECOND);
        if (!sample) break;
        ok = count < FRAMES && check_frame(sample, count);
        gst_sample_unref(sample);
        if (ok) ++count;
    }
    GstMessage *message = gst_bus_timed_pop_filtered(bus, ok ? GST_SECOND : 0,
                                                     GST_MESSAGE_ERROR | GST_MESSAGE_EOS);
    if (message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
        gst_message_parse_error(message, &error, NULL);
        g_printerr("GStreamer: %s\n", error->message);
        g_clear_error(&error);
    }
    ok = ok && message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS &&
         gst_app_sink_is_eos(GST_APP_SINK(sink)) && count == FRAMES &&
         g_atomic_int_get(&encoded) == FRAMES;
    if (message) gst_message_unref(message);
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(input);
    gst_object_unref(decoder);
    gst_object_unref(source);
    gst_object_unref(sink);
    gst_object_unref(bus);
    gst_object_unref(pipeline);
    gst_deinit();
    g_print("OPENFLIP_ARM_VIDEO_%s %s %dx%d encoded=%d verified=%u\n",
            ok ? "OK" : "FAIL", decoder_name, WIDTH, HEIGHT, encoded, count);
    return ok ? 0 : 1;
}
