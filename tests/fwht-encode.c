/* Encodes NV12 pictures with the kernel's own FWHT code and decodes them again,
 * so that tests/decoder-guest.py knows what its stand-in decoder must show.
 * usage: fwht-encode WIDTH HEIGHT < pictures > {u32 bytes, coded, picture}...
 * The input is padded to a multiple of 16, as the codec does. The output isn't. */
#include <linux/videodev2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "codec-v4l2-fwht.h"

static void *space(size_t bytes)
{
    void *p = calloc(1, bytes);
    if (!p) exit(1);
    return p;
}

static void prepare(struct v4l2_fwht_state *s, unsigned width, unsigned height, unsigned wide, unsigned high)
{
    unsigned luma = wide * high;
    memset(s, 0, sizeof *s);
    s->info = v4l2_fwht_find_pixfmt(V4L2_PIX_FMT_NV12);
    s->visible_width = width;
    s->visible_height = height;
    s->coded_width = s->stride = s->ref_stride = wide;
    s->coded_height = high;
    s->gop_size = 10;
    s->i_frame_qp = s->p_frame_qp = 20;
    s->colorspace = V4L2_COLORSPACE_REC709;
    s->ref_frame.buf = space(luma * 3);
    s->ref_frame.luma = s->ref_frame.buf;
    s->ref_frame.cb = s->ref_frame.luma + luma;
    s->ref_frame.cr = s->ref_frame.cb + luma / 4;
    s->compressed_frame = space(luma * 3);
}

int main(int argc, char **argv)
{
    if (argc != 3) return 2;
    unsigned width = atoi(argv[1]), height = atoi(argv[2]);
    unsigned wide = (width + 15) & ~15U, high = (height + 15) & ~15U, bytes = wide * high * 3 / 2;
    struct v4l2_fwht_state encoder, decoder;
    prepare(&encoder, width, height, wide, high);
    prepare(&decoder, width, height, wide, high);
    u8 *in = space(bytes), *coded = space(bytes * 2 + 4096), *shown = space(bytes);
    while (fread(in, 1, bytes, stdin) == bytes) {
        int size = v4l2_fwht_encode(&encoder, in, coded);
        if (size <= 0) return 3;
        memcpy(&decoder.header, coded, sizeof decoder.header);
        memcpy(decoder.compressed_frame, coded + sizeof decoder.header, size - sizeof decoder.header);
        if (v4l2_fwht_decode(&decoder, decoder.compressed_frame, shown)) return 4;
        memcpy(decoder.ref_frame.buf, shown, bytes);
        unsigned length = size;
        if (fwrite(&length, 4, 1, stdout) != 1 || fwrite(coded, 1, size, stdout) != length) return 5;
        for (unsigned y = 0; y < height + height / 2; ++y)
            if (fwrite(shown + (y < height ? y : y - height + high) * wide, 1, width, stdout) != width) return 5;
    }
    return 0;
}
