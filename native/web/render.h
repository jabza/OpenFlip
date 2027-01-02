#pragma once
#include <linux/dma-buf.h>
#include <poll.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "frame.h"
#include <wpe/webkit.h>
#include <wpe/headless/wpe-headless.h>

// The one layout that web_map reads: blue, green, red and alpha, row after row.
enum { WEB_ARGB = 0x34325241 }; // DRM_FORMAT_ARGB8888
#define WEB_ANY_LAYOUT 0xffffffffffffffULL // DRM_FORMAT_MOD_INVALID, and the use below makes it a plain one

// Asked without this, WebKit starts the GPU's driver in this process too, and
// looks for one when there's none. Only the page's process needs it.
static WPEBufferFormats *web_formats(WPEDisplay *display)
{
    WPEBufferFormatsBuilder *builder = wpe_buffer_formats_builder_new(wpe_display_get_drm_device(display));
    wpe_buffer_formats_builder_append_group(builder, NULL, WPE_BUFFER_FORMAT_USAGE_MAPPING);
    wpe_buffer_formats_builder_append_format(builder, WEB_ARGB, WEB_ANY_LAYOUT);
    return wpe_buffer_formats_builder_end(builder);
}

// Without a screen WebKit tells pages that theirs is as large as the view, 240 wide, while
// the page itself is 320 wide. So there is one, in the pages' own pixels: the panel of this
// phone, 43 by 57 mm, at 75 percent.
typedef struct { WPEScreen parent; } WebScreen;
typedef struct { WPEScreenClass parent; } WebScreenClass;
G_DEFINE_TYPE(WebScreen, web_screen, WPE_TYPE_SCREEN)
static void web_screen_class_init(WebScreenClass *class) { (void)class; }
static void web_screen_init(WebScreen *screen)
{
    wpe_screen_set_size(WPE_SCREEN(screen), 320, 427);
    wpe_screen_set_physical_size(WPE_SCREEN(screen), 43, 57);
}
static guint web_screens(WPEDisplay *display) { (void)display; return 1; }
static WPEScreen *web_screen(WPEDisplay *display, guint index)
{
    static WPEScreen *only;
    (void)display;
    if (!only) only = g_object_new(web_screen_get_type(), "id", 1, NULL);
    return index ? NULL : only;
}

// Only the local launcher can select a render node. Leave KMS and both
// displays with the native shell. A new process without this setting uses SHM.
static inline WPEDisplay *web_display(const char *node)
{
    WPEDisplay *display;
    if (node) {
        const char prefix[] = "/dev/dri/renderD";
        if (!g_str_has_prefix(node, prefix)) return NULL;
        const char *number = node + sizeof(prefix) - 1;
        if (!*number || number[strspn(number, "0123456789")]) return NULL;
        display = wpe_display_headless_new_for_device(node, NULL);
    } else display = wpe_display_headless_new();
    if (display) {
        WPEDisplayClass *class = WPE_DISPLAY_GET_CLASS(display);
        class->get_preferred_buffer_formats = web_formats;
        class->get_n_screens = web_screens;
        class->get_screen = web_screen;
    }
    return display;
}

static inline bool web_acceleration(WebKitSettings *settings, gboolean enable)
{
    g_autoptr(WebKitFeatureList) features = webkit_settings_get_all_features();
    const char *names[] = { "AcceleratedCompositing", "HardwareAcceleration" };
    for (gsize i = 0; i < G_N_ELEMENTS(names); ++i) {
        WebKitFeature *feature = webkit_feature_list_find(features, names[i]);
        if (!feature) continue; // Some ports omit these runtime toggles.
        webkit_settings_set_feature_enabled(settings, feature, enable);
        if (webkit_settings_get_feature_enabled(settings, feature) != enable) return false;
    }
    return true;
}

// The host's exit status when the page had to go on without the GPU. web-gpu.sh
// counts these.
enum { GPU_FAILED = 3 };

struct web_map { void *at; size_t bytes; };

static inline void web_unmap(gpointer data)
{
    struct web_map *map = data;
    munmap(map->at, map->bytes);
    g_free(map);
}

// WebKit draws into the same few buffers in turn. Each stays mapped as long as it
// lives. The page's process made it, so believe nothing it says about its size.
static inline const struct web_map *web_map(WPEBufferDMABuf *buffer, int fd)
{
    struct web_map *map = g_object_get_data(G_OBJECT(buffer), "openflip-map");
    if (map) return map;
    off_t bytes = lseek(fd, 0, SEEK_END);
    if (bytes <= 0 || bytes > 16 << 20) return NULL;
    void *at = mmap(NULL, (size_t)bytes, PROT_READ, MAP_SHARED, fd, 0);
    if (at == MAP_FAILED) return NULL;
    map = g_new(struct web_map, 1);
    *map = (struct web_map){ at, (size_t)bytes };
    g_object_set_data_full(G_OBJECT(buffer), "openflip-map", map, web_unmap);
    return map;
}

// Read the GPU's picture where it lies. WebKit's own way would draw it once more
// with a second driver in this process, and copy it twice.
static inline bool web_read_shared(WPEBuffer *buffer, uint16_t *dst, uint8_t *clear, size_t pixels, int width, int height, int rows)
{
    WPEBufferDMABuf *shared = WPE_BUFFER_DMA_BUF(buffer);
    guint64 layout = wpe_buffer_dma_buf_get_modifier(shared);
    if (wpe_buffer_dma_buf_get_n_planes(shared) != 1 || wpe_buffer_dma_buf_get_format(shared) != WEB_ARGB ||
        (layout && layout != WEB_ANY_LAYOUT)) return false;
    int fd = wpe_buffer_dma_buf_get_fd(shared, 0), fence = wpe_buffer_get_rendering_fence(buffer);
    // The GPU may still be at it. A picture that takes it a second never ends.
    struct pollfd done = { .fd = fence >= 0 ? fence : fd, .events = POLLIN };
    if (poll(&done, 1, 1000) != 1 || done.revents != POLLIN) return false;
    // Also turns away a file that isn't a GPU's buffer and could shrink under us.
    struct dma_buf_sync sync = { .flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
    if (ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync)) return false;
    const struct web_map *map = web_map(shared, fd);
    size_t offset = wpe_buffer_dma_buf_get_offset(shared, 0);
    bool read = map && offset < map->bytes &&
        web_copy_rows(dst, clear, pixels, (const uint8_t *)map->at + offset, map->bytes - offset, width, height,
                      wpe_buffer_dma_buf_get_stride(shared, 0), rows);
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
    return read;
}

// With `dma` only a picture of the GPU will do. Never count WebKit's silent
// fallback to shared memory as one. Nothing borrowed outlives the callback.
static inline bool web_read_frame(WPEBuffer *buffer, bool dma, uint16_t *dst, uint8_t *clear, size_t pixels, int rows)
{
    int width = wpe_buffer_get_width(buffer), height = wpe_buffer_get_height(buffer);
    if (width != web_width(rows) || height != rows || rows < 2 || rows > WEB_HEIGHT) return false;
    if (dma) return WPE_IS_BUFFER_DMA_BUF(buffer) && web_read_shared(buffer, dst, clear, pixels, width, height, rows);
    if (!WPE_IS_BUFFER_SHM(buffer)) return false;
    WPEBufferSHM *shm = WPE_BUFFER_SHM(buffer);
    if (wpe_buffer_shm_get_format(shm) != WPE_PIXEL_FORMAT_ARGB8888) return false;
    gsize size;
    const uint8_t *src = g_bytes_get_data(wpe_buffer_shm_get_data(shm), &size);
    return web_copy_rows(dst, clear, pixels, src, size, width, height, wpe_buffer_shm_get_stride(shm), rows);
}
