#pragma once
#include <poll.h>
#include <string.h>
#include "frame.h"
#include <wpe/webkit.h>
#include <wpe/headless/wpe-headless.h>

// Only the local launcher can select a render node. Leave KMS and both
// displays with the native shell. A new process without this setting uses SHM.
static inline WPEDisplay *web_display(const char *node)
{
    if (!node) return wpe_display_headless_new();
    const char prefix[] = "/dev/dri/renderD";
    if (!g_str_has_prefix(node, prefix)) return NULL;
    const char *number = node + sizeof(prefix) - 1;
    if (!*number || number[strspn(number, "0123456789")]) return NULL;
    return wpe_display_headless_new_for_device(node, NULL);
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

// The trial requires a real DMA-BUF on both paints. Never count WebKit's
// silent SHM fallback as accelerated. No borrowed mapping outlives the callback.
static inline bool web_read_frame(WPEBuffer *buffer, bool dma, uint16_t *dst, uint8_t *clear, size_t pixels, int rows)
{
    int width = wpe_buffer_get_width(buffer), height = wpe_buffer_get_height(buffer);
    if (width != WEB_WIDTH || height != rows || rows < 2 || rows > WEB_HEIGHT) return false;
    GBytes *bytes;
    size_t stride;
    if (dma) {
        if (!WPE_IS_BUFFER_DMA_BUF(buffer) ||
            wpe_buffer_dma_buf_get_n_planes(WPE_BUFFER_DMA_BUF(buffer)) != 1) return false;
        // Most headless buffers use implicit sync. Bound any explicit fence
        // wait to one phone frame before requesting software recovery.
        int fd = wpe_buffer_get_rendering_fence(buffer);
        if (fd >= 0) {
            struct pollfd fence = { .fd = fd, .events = POLLIN };
            if (poll(&fence, 1, 66) != 1 || fence.revents != POLLIN) return false;
        }
        // WPE's GBM importer accepts ARGB/XRGB8888 and removes row padding.
        bytes = wpe_buffer_import_to_pixels(buffer, NULL);
        stride = WEB_WIDTH * 4;
        if (!bytes || g_bytes_get_size(bytes) != stride * (size_t)height) return false;
    } else {
        if (!WPE_IS_BUFFER_SHM(buffer)) return false;
        WPEBufferSHM *shm = WPE_BUFFER_SHM(buffer);
        if (wpe_buffer_shm_get_format(shm) != WPE_PIXEL_FORMAT_ARGB8888) return false;
        bytes = wpe_buffer_shm_get_data(shm);
        stride = wpe_buffer_shm_get_stride(shm);
    }
    gsize size;
    const uint8_t *src = g_bytes_get_data(bytes, &size);
    return web_copy_rows(dst, clear, pixels, src, size, width, height, stride, rows);
}
