#ifndef OPENFLIP_QR_DECODER_H
#define OPENFLIP_QR_DECODER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Payloads are arbitrary bytes. Use length and treat the trailing NUL only
 * as a convenience after validating text. Clear the result after use. */
struct qr_result {
    uint8_t data[4096];
    size_t length;
};

/* Exactly one readable symbol returns 1. No match or ambiguous scene returns
 * 0. A capture, format or allocation error returns -1. No file or network I/O
 * is performed by the decoder. The caller owns at least height rows of stride
 * bytes each and may pass a padded luma plane. */
int qr_decode_gray(const uint8_t *pixels, unsigned width, unsigned height,
                   unsigned stride, struct qr_result *out);

struct qr_camera;
/* Open only on explicit user action. NULL means no usable capture source. */
struct qr_camera *qr_camera_open(void);
/* Pass NULL for the view without decoding. On Nokia one thread runs the camera
 * and another looks for a code four times a second, so the view goes on
 * meanwhile. A code that stays in view is told again after each look. A zero
 * timeout never waits for them. Returns -1 on error, 1 on decode, 0 otherwise. */
int qr_camera_step(struct qr_camera *camera, int timeout_ms, struct qr_result *out);
/* Becomes readable when a step would bring something new, so that a UI can
 * sleep until then. -1 if it can't tell. Only for poll(). */
int qr_camera_fd(const struct qr_camera *camera);
/* Copy the latest Camera view into a packed RGB565 rectangle, centre cropped.
 * Returns false without touching dest if no view is ready. */
bool qr_camera_color(const struct qr_camera *camera, uint16_t *dest, unsigned width, unsigned height);
/* Borrowed contiguous grayscale bytes, valid until the next step or close.
 * Returns NULL if no frame has arrived, and for a camera with a colour view. */
const uint8_t *qr_camera_preview(const struct qr_camera *camera, unsigned *width, unsigned *height);
/* Borrowed RGB565 view, brightened while scanning. Valid as above. Returns
 * NULL for a camera without one, so fall back to the grayscale bytes. */
const uint16_t *qr_camera_view(const struct qr_camera *camera, unsigned *width, unsigned *height);
void qr_camera_close(struct qr_camera *camera);

#endif
