#include "internal.h"
#include <string.h>

int qr_read(struct quirc *reader, struct qr_result *out)
{
    int width, height;
    uint8_t *image = quirc_begin(reader, &width, &height);
    quirc_end(reader);
    // Never choose among multiple visible QR codes for a user.
    int result = 0;
    if (quirc_count(reader) == 1) {
        struct quirc_code code;
        struct quirc_data data;
        quirc_extract(reader, 0, &code);
        quirc_decode_error_t error = quirc_decode(&code, &data);
        if (error == QUIRC_ERROR_DATA_ECC) {
            quirc_flip(&code);
            error = quirc_decode(&code, &data);
        }
        if (!error && data.payload_len > 0 && (size_t)data.payload_len < sizeof out->data) {
            out->length = (size_t)data.payload_len;
            memcpy(out->data, data.payload, out->length);
            out->data[out->length] = 0;
            result = 1;
        }
        qr_erase(&data, sizeof data);
        qr_erase(&code, sizeof code);
    }
    qr_erase(image, (size_t)width * height);
    return result;
}

int qr_process(struct quirc *reader, const uint8_t *pixels, unsigned stride, struct qr_result *out)
{
    int width, height;
    uint8_t *image = quirc_begin(reader, &width, &height);
    for (int y = 0; y < height; ++y)
        memcpy(image + y * width, pixels + y * stride, width);
    return qr_read(reader, out);
}

int qr_decode_gray(const uint8_t *pixels, unsigned width, unsigned height, unsigned stride,
                   struct qr_result *out)
{
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    if (!pixels || !qr_dimensions(width, height) || stride < width || stride > 16384) return -1;
    struct quirc *reader = quirc_new();
    if (!reader) return -1;
    int result = quirc_resize(reader, width, height) < 0 ? -1 : qr_process(reader, pixels, stride, out);
    quirc_destroy(reader);
    return result;
}
