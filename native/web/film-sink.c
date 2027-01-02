// The last part of the film's way through GStreamer: see film.h. WebKit uses a
// sink of this name instead of its own if WEBKIT_GST_HOLE_PUNCH_QUIRK is westeros,
// and leaves the video's box empty. The name is all that this has in common with
// that set-top box software.
#include <fcntl.h>
#include <gst/video/video.h>
#include <gst/video/gstvideosink.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>
#include "film.h"
#include "film-scale.h"

typedef struct {
    GstVideoSink parent;
    struct film *film;
    int wake;
    uint32_t id;
    GstVideoInfo info;
    struct film_scaler *scaler;             // for what decoders give
    GstVideoConverter *converter;           // for everything else
    uint32_t size;                          // that either of them makes, as asked for
    GstVideoInfo scaled;
    gint64 idle;                            // when nobody looked and it last made a picture
    gfloat zorder;
} FilmSink;
typedef struct { GstVideoSinkClass parent; } FilmSinkClass;
G_DEFINE_TYPE(FilmSink, film_sink, GST_TYPE_VIDEO_SINK)
#define FILM_SINK(object) G_TYPE_CHECK_INSTANCE_CAST(object, film_sink_get_type(), FilmSink)

static void drop_converter(FilmSink *sink)
{
    g_clear_pointer(&sink->scaler, film_scaler_free);
    g_clear_pointer(&sink->converter, gst_video_converter_free);
    sink->size = 0;
}

static gboolean start(GstBaseSink *base)
{
    FilmSink *sink = FILM_SINK(base);
    const char *path = g_getenv(FILM_ENV);
    g_autofree char *pipe = g_strconcat(path ? path : "", FILM_PIPE, NULL);
    int fd = path ? open(path, O_RDWR | O_CLOEXEC) : -1;
    void *film = fd < 0 ? MAP_FAILED : mmap(NULL, sizeof *sink->film, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (fd >= 0) close(fd);
    sink->wake = open(pipe, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (film == MAP_FAILED || sink->wake < 0) {
        if (film != MAP_FAILED) munmap(film, sizeof *sink->film);
        if (sink->wake >= 0) close(sink->wake);
        GST_ELEMENT_ERROR(sink, RESOURCE, OPEN_WRITE, (NULL), ("There is no screen at %s", path));
        return FALSE;
    }
    sink->film = film;
    sink->id = g_random_int() | 1;
    return TRUE;
}

static gboolean stop(GstBaseSink *base)
{
    FilmSink *sink = FILM_SINK(base);
    uint32_t own = sink->id;
    atomic_compare_exchange_strong(&sink->film->owner, &own, 0);
    munmap(sink->film, sizeof *sink->film);
    close(sink->wake);
    sink->film = NULL;
    drop_converter(sink);
    return TRUE;
}

static gboolean set_info(GstVideoSink *video, GstCaps *caps, const GstVideoInfo *info)
{
    (void)caps;
    FilmSink *sink = FILM_SINK(video);
    sink->info = *info;
    drop_converter(sink);
    return TRUE;
}

// A decoder may keep its own row length then, and nobody has to copy its pictures.
static gboolean propose_allocation(GstBaseSink *base, GstQuery *query)
{
    (void)base;
    gst_query_add_allocation_meta(query, GST_VIDEO_META_API_TYPE, NULL);
    return TRUE;
}

// From the whole picture, or with cover from its middle, to the box's pixels.
static bool make_converter(FilmSink *sink, uint32_t size)
{
    int most_width = size & 1023, most_height = size >> 10 & 1023, fit = size >> 20;
    if (!most_width || !most_height || most_width > WEB_WIDTH || most_height > WEB_HEIGHT) return false;
    int width = GST_VIDEO_INFO_WIDTH(&sink->info), height = GST_VIDEO_INFO_HEIGHT(&sink->info);
    double wide = (double)width * GST_VIDEO_INFO_PAR_N(&sink->info) / GST_VIDEO_INFO_PAR_D(&sink->info);
    double x = most_width / wide, y = (double)most_height / height;
    double scale = fit == FILM_COVER ? MAX(x, y) : MIN(x, y);
    int out_width = most_width, out_height = most_height, left = 0, top = 0;
    if (fit == FILM_COVER) {
        left = (int)((1 - x / scale) * width / 2);
        top = (int)((1 - y / scale) * height / 2);
    } else if (fit != FILM_FILL) {
        out_width = CLAMP((int)(wide * scale + 0.5), 1, most_width);
        out_height = CLAMP((int)(height * scale + 0.5), 1, most_height);
    }
    drop_converter(sink);
    gst_video_info_set_format(&sink->scaled, GST_VIDEO_FORMAT_RGB16, (guint)out_width, (guint)out_height);
    GstVideoFormat format = GST_VIDEO_INFO_FORMAT(&sink->info);
    GstVideoColorMatrix matrix = sink->info.colorimetry.matrix;
    if ((format == GST_VIDEO_FORMAT_NV12 || format == GST_VIDEO_FORMAT_I420 || format == GST_VIDEO_FORMAT_YV12) &&
        (matrix == GST_VIDEO_COLOR_MATRIX_BT601 || matrix == GST_VIDEO_COLOR_MATRIX_BT709)) {
        sink->scaler = film_scaler_new(&(struct film_scale){ width, height, left, top, width - 2 * left, height - 2 * top,
            out_width, out_height, format == GST_VIDEO_FORMAT_NV12, matrix == GST_VIDEO_COLOR_MATRIX_BT709,
            sink->info.colorimetry.range == GST_VIDEO_COLOR_RANGE_0_255 });
        if (sink->scaler) sink->size = size;
        return sink->scaler;
    }
    sink->scaled.fps_n = sink->info.fps_n;
    sink->scaled.fps_d = sink->info.fps_d;
    sink->converter = gst_video_converter_new(&sink->info, &sink->scaled, gst_structure_new("film",
        GST_VIDEO_CONVERTER_OPT_RESAMPLER_METHOD, GST_TYPE_VIDEO_RESAMPLER_METHOD, GST_VIDEO_RESAMPLER_METHOD_LINEAR,
        GST_VIDEO_CONVERTER_OPT_SRC_X, G_TYPE_INT, left, GST_VIDEO_CONVERTER_OPT_SRC_Y, G_TYPE_INT, top,
        GST_VIDEO_CONVERTER_OPT_SRC_WIDTH, G_TYPE_INT, width - 2 * left,
        GST_VIDEO_CONVERTER_OPT_SRC_HEIGHT, G_TYPE_INT, height - 2 * top, NULL));
    if (sink->converter) sink->size = size;
    return sink->converter;
}

static GstFlowReturn show_frame(GstVideoSink *video, GstBuffer *buffer)
{
    FilmSink *sink = FILM_SINK(video);
    struct film *film = sink->film;
    uint32_t none = 0, size = atomic_load(&film->wanted);
    atomic_compare_exchange_strong(&film->owner, &none, sink->id);
    if (atomic_load(&film->owner) != sink->id) return GST_FLOW_OK;
    if (!size) {
        // Nobody looks. One picture a second is enough to have one at once later.
        gint64 now = g_get_monotonic_time();
        if (sink->idle && now - sink->idle < G_USEC_PER_SEC) return GST_FLOW_OK;
        sink->idle = now;
        size = sink->size ? sink->size : film_wanted(FILM_CONTAIN, WEB_WIDTH, WEB_HEIGHT);
    } else sink->idle = 0;
    if (size != sink->size && !make_converter(sink, size)) return GST_FLOW_OK;

    uint32_t count = atomic_load(&film->count) + 1;
    if (!count) count = FILM_PICTURES;
    struct film_picture *picture = &film->picture[count % FILM_PICTURES];
    GstVideoFrame from, to = { .info = sink->scaled };
    if (!gst_video_frame_map(&from, &sink->info, buffer, GST_MAP_READ)) return GST_FLOW_OK;
    // Rows in the file follow each other without the padding that GStreamer adds.
    to.info.stride[0] = to.info.width * 2;
    to.data[0] = picture->pixels;
    if (sink->scaler) {
        const uint8_t *planes[3] = { GST_VIDEO_FRAME_COMP_DATA(&from, 0), GST_VIDEO_FRAME_COMP_DATA(&from, 1), GST_VIDEO_FRAME_COMP_DATA(&from, 2) };
        const int strides[3] = { GST_VIDEO_FRAME_COMP_STRIDE(&from, 0), GST_VIDEO_FRAME_COMP_STRIDE(&from, 1), GST_VIDEO_FRAME_COMP_STRIDE(&from, 2) };
        film_scaler_run(sink->scaler, planes, strides, picture->pixels);
    } else gst_video_converter_frame(sink->converter, &from, &to);
    gst_video_frame_unmap(&from);
    picture->width = (uint32_t)to.info.width;
    picture->height = (uint32_t)to.info.height;
    atomic_store_explicit(&film->count, count, memory_order_release);
    // If the pipe is full, the host has enough to wake up for.
    if (write(sink->wake, "", 1) < 0) GST_LOG_OBJECT(sink, "The host is behind");
    return GST_FLOW_OK;
}

static GstStateChangeReturn change_state(GstElement *element, GstStateChange change)
{
    FilmSink *sink = FILM_SINK(element);
    if (change == GST_STATE_CHANGE_PAUSED_TO_PLAYING) atomic_store(&sink->film->owner, sink->id);
    return GST_ELEMENT_CLASS(film_sink_parent_class)->change_state(element, change);
}

static void set_property(GObject *object, guint id, const GValue *value, GParamSpec *spec)
{
    if (id == 1) FILM_SINK(object)->zorder = g_value_get_float(value);
    else G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, spec);
}

static void get_property(GObject *object, guint id, GValue *value, GParamSpec *spec)
{
    if (id == 1) g_value_set_float(value, FILM_SINK(object)->zorder);
    else G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, spec);
}

static void film_sink_class_init(FilmSinkClass *class)
{
    static GstStaticPadTemplate pad = GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS(
        GST_VIDEO_CAPS_MAKE("{ NV12, I420, YV12, NV21, YUY2, Y42B, Y444, I420_10LE, P010_10LE, RGB16, BGRx, RGBx, BGRA, RGBA }")));
    GObjectClass *object = G_OBJECT_CLASS(class);
    GstElementClass *element = GST_ELEMENT_CLASS(class);
    GstBaseSinkClass *base = GST_BASE_SINK_CLASS(class);
    object->set_property = set_property;
    object->get_property = get_property;
    // WebKit sets this one. There is only one place for a film here.
    g_object_class_install_property(object, 1, g_param_spec_float("zorder", "Z order", "Not used", 0, 1, 0,
                                                                  G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
    gst_element_class_add_static_pad_template(element, &pad);
    gst_element_class_set_static_metadata(element, "OpenFlip film", "Sink/Video",
                                          "Hands a film's pictures to the host of the page", "OpenFlip");
    element->change_state = change_state;
    base->start = start;
    base->stop = stop;
    base->propose_allocation = propose_allocation;
    GST_VIDEO_SINK_CLASS(class)->set_info = set_info;
    GST_VIDEO_SINK_CLASS(class)->show_frame = show_frame;
}

static void film_sink_init(FilmSink *sink) { sink->wake = -1; }

static gboolean plugin_init(GstPlugin *plugin)
{
    return gst_element_register(plugin, "westerossink", GST_RANK_PRIMARY + 1, film_sink_get_type());
}

#define PACKAGE "openflip"
GST_PLUGIN_DEFINE(GST_VERSION_MAJOR, GST_VERSION_MINOR, openflipfilm, "Films beside the page",
                  plugin_init, "1", "GPL", "OpenFlip", "https://github.com/jabza/OpenFlip")
