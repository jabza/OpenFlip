#ifndef OPENFLIP_V4L2_DECODE_H
#define OPENFLIP_V4L2_DECODE_H

/* A small client for stateful V4L2 decoders, used by the decoder's RAM test.
 * scripts/decoder-image.py makes the clips and their checksums. */
#include <stdbool.h>
#include <stdint.h>

/* One clip: struct clip_head, then UNITS times struct clip_unit, then the coded
 * pictures one after the other. bytes is the size of the coded picture. The rest
 * belongs to the picture shown at this place: its size and the CRC-32 of its
 * luma and then chroma bytes as NV12. */
struct clip_head {
    char magic[4];              /* "OFV1" */
    uint32_t codec;             /* V4L2 fourcc */
    uint32_t width, height;     /* of the first picture */
    uint32_t units;
    uint32_t fps;
};
struct clip_unit { uint32_t bytes, crc; uint16_t width, height; };

struct picture {
    const uint8_t *luma, *chroma;
    unsigned stride, width, height;
    unsigned number;
};

struct decode_options {
    bool verify;                /* compare every picture */
    unsigned restart_at;        /* like a jump in the player: stop after so many pictures, start again */
    unsigned restarts;          /* so many jumps, each after one picture less than the last. 0 is one */
    bool pictures_first;        /* start that queue before the one with the data, as GStreamer does */
    unsigned buffers;           /* at least so many for pictures */
    void (*show)(void *, const struct picture *);
    void *context;
    void (*alive)(void);        /* called while it works */
};

struct decode_result {
    unsigned pictures, wrong, first_wrong;
    unsigned other_size;        /* the picture may be right, but not the size that the driver gives for it */
    unsigned changes, buffers;
    unsigned coded_width, coded_height, stride;
    unsigned first_ms, total_ms;
    char failed[64];            /* empty after a complete run */
};

uint32_t crc32_update(uint32_t crc, const void *data, unsigned bytes);
int decoder_open(const char *name, char node[32]);
/* One line of four letter codes that the decoder offers on one side. */
void decoder_formats(int fd, bool coded, char *line, unsigned size);
bool decoder_has(int fd, uint32_t codec);
struct decode_result decode_clip(int fd, const void *clip, uint64_t bytes, const struct decode_options *options);

#endif
