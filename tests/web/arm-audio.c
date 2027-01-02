/* Offline playback inventory and conversion to the ALSA null PCM only. */
#include <gst/app/gstappsrc.h>
#include <gst/audio/audio.h>
#include <string.h>

enum { INPUT_RATE = 96000, OUTPUT_RATE = 48000, WINDOWS = 2,
       INPUT_WINDOW = INPUT_RATE / 20, OUTPUT_WINDOW = OUTPUT_RATE / 20 };

static gboolean factories(void)
{
    static const char *const required[] = {
        "playbin3", "uridecodebin3", "decodebin3", "typefind", "qtdemux", "matroskademux",
        "avdec_h264", "avdec_vp9", "avdec_vp8", "avdec_aac", "avdec_mp3float", "opusdec",
        "h264parse", "opusparse", "aacparse", "mpegaudioparse", "id3demux", "icydemux",
        "videoconvert", "autoaudiosink", "appsrc", "audioconvert", "audioresample", "volume", "alsasink"
    };
    gboolean ok = TRUE;
    for (unsigned i = 0; i < G_N_ELEMENTS(required); ++i) {
        /* Never change state here. In particular, autoaudiosink cannot
         * select a device and playbin3 never receives a URI. */
        GstElement *element = gst_element_factory_make(required[i], NULL);
        if (!element) {
            g_printerr("OPENFLIP_ARM_AUDIO_MISSING %s\n", required[i]);
            ok = FALSE;
        } else {
            gst_object_unref(element);
        }
    }
    return ok;
}

struct observed {
    unsigned frames, buffers, checked;
    gboolean invalid;
};

static GstPadProbeReturn inspect(GstPad *pad, GstPadProbeInfo *probe, gpointer user)
{
    struct observed *o = user;
    GstBuffer *buf = GST_PAD_PROBE_INFO_BUFFER(probe);
    GstCaps *caps = gst_pad_get_current_caps(pad);
    GstAudioInfo info;
    GstMapInfo map;
    gboolean ok = caps && gst_audio_info_from_caps(&info, caps) &&
                  GST_AUDIO_INFO_FORMAT(&info) == GST_AUDIO_FORMAT_S16LE &&
                  GST_AUDIO_INFO_LAYOUT(&info) == GST_AUDIO_LAYOUT_INTERLEAVED &&
                  GST_AUDIO_INFO_RATE(&info) == OUTPUT_RATE && GST_AUDIO_INFO_CHANNELS(&info) == 2;
    if (caps) gst_caps_unref(caps);
    if (!ok || !buf || !gst_buffer_map(buf, &map, GST_MAP_READ)) {
        o->invalid = TRUE;
        return GST_PAD_PROBE_OK;
    }
    if (!map.size || map.size % 4) o->invalid = TRUE;
    for (gsize i = 0; i + 4 <= map.size; i += 4, ++o->frames) {
        /* Ignore the resampling filter's transition at each pulse edge. */
        unsigned pos = o->frames % OUTPUT_WINDOW;
        if (pos < OUTPUT_WINDOW / 4 || pos >= 3 * OUTPUT_WINDOW / 4) continue;
        int expected = o->frames < OUTPUT_WINDOW ? 2048 : -2048;
        int left = (gint16)GST_READ_UINT16_LE(map.data + i);
        int right = (gint16)GST_READ_UINT16_LE(map.data + i + 2);
        if (ABS(left - expected) > 16 || ABS(right - expected) > 16) o->invalid = TRUE;
        ++o->checked;
    }
    ++o->buffers;
    gst_buffer_unmap(buf, &map);
    return GST_PAD_PROBE_OK;
}

static gboolean process(void)
{
    GError *error = NULL;
    GstElement *p = gst_parse_launch(
        "appsrc name=source format=time "
        "! audio/x-raw,format=S32LE,rate=96000,channels=1,layout=interleaved "
        "! audioconvert dithering=none ! audioresample "
        "! audio/x-raw,format=S16LE,rate=48000,channels=2,layout=interleaved "
        "! volume volume=0.5 ! alsasink name=discard device=null sync=false provide-clock=false",
        &error);
    if (!p || error) {
        g_printerr("Audio setup failed: %s\n", error ? error->message : "missing pipeline");
        g_clear_error(&error);
        if (p) gst_object_unref(p);
        return FALSE;
    }
    GstElement *src = gst_bin_get_by_name(GST_BIN(p), "source");
    GstElement *sink = gst_bin_get_by_name(GST_BIN(p), "discard");
    GstPad *pad = gst_element_get_static_pad(sink, "sink");
    struct observed o = {0};
    gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, inspect, &o, NULL);
    char *device = NULL;
    g_object_get(sink, "device", &device, NULL);
    gboolean ok = device && !strcmp(device, "null") &&
                  gst_element_set_state(p, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
    g_free(device);
    for (unsigned w = 0; ok && w < WINDOWS; ++w) {
        /* Two opposite, nonperiodic DC pulses. Half gain converts the
         * S32LE amplitude 2^28 to S16LE amplitude 2048 on both channels. */
        guint8 *pcm = g_malloc(INPUT_WINDOW * 4);
        for (unsigned i = 0; i < INPUT_WINDOW; ++i)
            GST_WRITE_UINT32_LE(pcm + 4 * i, w ? 0xf0000000u : 0x10000000u);
        GstBuffer *buffer = gst_buffer_new_wrapped(pcm, INPUT_WINDOW * 4);
        GST_BUFFER_PTS(buffer) = w * (GST_SECOND / 20);
        GST_BUFFER_DURATION(buffer) = GST_SECOND / 20;
        ok = gst_app_src_push_buffer(GST_APP_SRC(src), buffer) == GST_FLOW_OK;
    }
    if (ok) ok = gst_app_src_end_of_stream(GST_APP_SRC(src)) == GST_FLOW_OK;
    GstBus *bus = gst_element_get_bus(p);
    GstMessage *m = gst_bus_timed_pop_filtered(bus, ok ? 5 * GST_SECOND : 0,
                                                GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
    ok = ok && m && GST_MESSAGE_TYPE(m) == GST_MESSAGE_EOS;
    if (m && GST_MESSAGE_TYPE(m) == GST_MESSAGE_ERROR) {
        gst_message_parse_error(m, &error, NULL);
        g_printerr("Audio pipeline failed: %s\n", error->message);
        g_clear_error(&error);
    }
    if (m) gst_message_unref(m);
    GstStructure *stats = NULL;
    guint64 rendered = 0, dropped = 0;
    g_object_get(sink, "stats", &stats, NULL);
    ok = ok && stats && gst_structure_get_uint64(stats, "rendered", &rendered) &&
         gst_structure_get_uint64(stats, "dropped", &dropped);
    if (stats) gst_structure_free(stats);
    gst_element_set_state(p, GST_STATE_NULL);
    gst_object_unref(bus);
    gst_object_unref(pad);
    gst_object_unref(src);
    gst_object_unref(sink);
    gst_object_unref(p);
    g_print("OPENFLIP_ARM_AUDIO_NULL S16LE stereo 48000 frames=%u checked=%u"
            " buffers=%u rendered=%" G_GUINT64_FORMAT " dropped=%" G_GUINT64_FORMAT "\n",
            o.frames, o.checked, o.buffers, rendered, dropped);
    return ok && !o.invalid && o.frames == WINDOWS * OUTPUT_WINDOW &&
           o.checked == WINDOWS * OUTPUT_WINDOW / 2 && rendered == o.buffers && !dropped;
}

int main(void)
{
    gst_init(NULL, NULL);
    gboolean ok = factories() && process();
    gst_deinit();
    g_print("OPENFLIP_ARM_AUDIO_%s\n", ok ? "OK" : "FAIL");
    return ok ? 0 : 1;
}
