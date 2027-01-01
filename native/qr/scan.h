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
static inline void scan_step(struct scanner *s, bool setup)
{
    if (!s->camera) return;
    struct qr_result result = {0};
    int found = qr_camera_step(s->camera, 0, &result);
    if (found) {
        qr_camera_close(s->camera);
        s->camera = NULL;
        size_t n = result.length;
        s->status = found < 0 ? SCAN_UNAVAILABLE : SCAN_INVALID;
        if (found > 0 && n && n < sizeof result.data) {
            if (n >= 5 && !memcmp(result.data, "WIFI:", 5)) {
                if (qr_wifi_parse(result.data, n, s->name, s->password))
                    s->status = SCAN_NETWORK;
                if (!setup) scan_clear(s->password, sizeof s->password);
            } else if (!setup && n < sizeof s->text) {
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

// Centre crop the luma plane directly into the current RGB565 framebuffer.
// Decode at camera resolution. No additional preview buffer or image files.
static inline void scan_preview(const struct scanner *s, uint16_t *pixels)
{
    if (!s->camera) return;
    unsigned w, h;
    const uint8_t *src = qr_camera_preview(s->camera, &w, &h);
    if (!src || !w || !h) return;
    unsigned size = w < h ? w : h;
    for (unsigned y = 0; y < 208; y++) {
        unsigned row = ((h - size) / 2 + size * y / 208) * w;
        for (unsigned x = 0; x < 208; x++) {
            unsigned v = src[row + (w - size) / 2 + size * x / 208];
            unsigned a = x < 104 ? x : 207 - x, b = y < 104 ? y : 207 - y;
            bool corner = (a < 3 && b < 21) || (b < 3 && a < 21);
            pixels[(y + 51) * 240 + 16 + x] = corner ? 0x37e9 :
                ((v >> 3) << 11) | ((v >> 2) << 5) | (v >> 3);
        }
    }
}

void scan_content(const struct scanner *s, bool setup);
