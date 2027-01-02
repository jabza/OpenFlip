#pragma once

#include "decoder.h"
#include "wifi.h"
#include <stdbool.h>
#include <string.h>

enum scan_status { SCAN_IDLE, SCAN_LIVE, SCAN_UNAVAILABLE, SCAN_INVALID,
                   SCAN_NETWORK, SCAN_TEXT };
struct scanner {
    struct qr_camera *camera;
    enum scan_status status;
    enum qr_wifi_reason reason;
    char name[33], password[64], text[225];
};

static inline void scan_clear(void *data, size_t size)
{
    volatile uint8_t *p = data;
    while (size--) *p++ = 0;
}

static inline void scan_end(struct scanner *s)
{
    if (s->camera) qr_camera_close(s->camera);
    scan_clear(s, sizeof *s);
}

static inline void scan_start(struct scanner *s)
{
    scan_end(s);
    s->camera = qr_camera_open();
    s->status = s->camera ? SCAN_LIVE : SCAN_UNAVAILABLE;
}

// Shared by setup and Tools. Never send payloads to a logger, URL handler
// or network service. A successful scan immediately releases the camera.
// Tools passes `wifi`, which takes a Wi-Fi code and asks whether to join.
static inline void scan_step(struct scanner *s, void (*wifi)(void *to, const void *data, size_t size), void *to)
{
    if (!s->camera) return;
    struct qr_result result = {0};
    int found = qr_camera_step(s->camera, 0, &result);
    if (found) {
        qr_camera_close(s->camera);
        s->camera = NULL;
        size_t n = result.length;
        s->status = found < 0 ? SCAN_UNAVAILABLE : SCAN_INVALID;
        s->reason = QR_WIFI_OTHER;
        if (found > 0 && n && n < sizeof result.data) {
            s->reason = qr_wifi_read(result.data, n, s->name, s->password);
            if (s->reason == QR_WIFI_OK) s->status = SCAN_NETWORK;
            if (wifi && s->reason != QR_WIFI_OTHER) {
                scan_end(s);
                wifi(to, result.data, n);
            } else if (wifi && n < sizeof s->text) {
                size_t i = 0;
                while (i < n && result.data[i] >= 32 && result.data[i] <= 126) ++i;
                if (i == n) {
                    memcpy(s->text, result.data, n);
                    s->status = SCAN_TEXT;
                }
            }
        }
    }
    scan_clear(&result, sizeof result);
}

// Centre crop the camera's view directly into the current RGB565 framebuffer.
// Decode at camera resolution. No image files.
static inline void scan_preview(const struct scanner *s, uint16_t *pixels)
{
    if (!s->camera) return;
    unsigned w, h;
    const uint16_t *color = qr_camera_view(s->camera, &w, &h);
    const uint8_t *src = color ? NULL : qr_camera_preview(s->camera, &w, &h);
    if ((!color && !src) || !w || !h) return;
    unsigned size = w < h ? w : h;
    for (unsigned y = 0; y < 208; y++) {
        unsigned row = ((h - size) / 2 + size * y / 208) * w;
        for (unsigned x = 0; x < 208; x++) {
            unsigned i = row + (w - size) / 2 + size * x / 208, v = color ? 0 : src[i];
            unsigned a = x < 104 ? x : 207 - x, b = y < 104 ? y : 207 - y;
            bool corner = (a < 3 && b < 21) || (b < 3 && a < 21);
            pixels[(y + 51) * 240 + 16 + x] = corner ? 0x37e9 : color ? color[i] :
                ((v >> 3) << 11) | ((v >> 2) << 5) | (v >> 3);
        }
    }
}

void scan_content(const struct scanner *s, bool setup);
