#ifndef OPENFLIP_QR_DECODER_H
#define OPENFLIP_QR_DECODER_H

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
int qr_camera_step(struct qr_camera *camera, int timeout_ms, struct qr_result *out);
/* Borrowed contiguous grayscale bytes, valid until the next step or close.
 * Returns NULL if no frame has arrived. */
const uint8_t *qr_camera_preview(const struct qr_camera *camera, unsigned *width, unsigned *height);
void qr_camera_close(struct qr_camera *camera);

#endif
