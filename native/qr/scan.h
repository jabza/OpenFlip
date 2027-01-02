#pragma once

#include "decoder.h"
#include "wifi.h"
#include <stdbool.h>
#include <string.h>

enum scan_status { SCAN_IDLE, SCAN_LIVE, SCAN_UNAVAILABLE, SCAN_INVALID, SCAN_NETWORK };
struct scanner {
    struct qr_camera *camera;
    enum scan_status status;
    enum qr_wifi_reason reason;
    char name[33], password[64];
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

// Never send payloads to a logger, URL handler or network service. A successful
// scan immediately releases the camera.
static inline void scan_step(struct scanner *s)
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
        }
    }
    scan_clear(&result, sizeof result);
}

// The camera's view straight into the current RGB565 frame, as wide as the screen
// and between its bars, as in the Camera tool. No image files.
static inline void scan_preview(const struct scanner *s, uint16_t *pixels)
{
    qr_camera_color(s->camera, pixels + 28 * 240, 240, 260);
}
