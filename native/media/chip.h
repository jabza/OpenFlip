// The phone's own video decoder. It does one film at a time, and the processor has to be
// ready to take over, since any of these may fail.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum chip_codec { CHIP_H264, CHIP_VP8, CHIP_FWHT, CHIP_CODECS }; // The last one is of Linux's own test decoder
enum chip_said { CHIP_FAILED, CHIP_NOTHING, CHIP_PICTURE, CHIP_OVER };
struct chip_picture {
    const uint8_t *luma, *chroma;           // NV12, in memory that is slow to read
    int stride, w, h;
    int64_t when, lasts;                    // What came with its data
};

// While the program may still open files. Returns the device, or -1 without one.
int chip_open(const char *name);
bool chip_start(enum chip_codec codec, int w, int h);
bool chip_room(void);                       // Whether it takes more data now
// One whole coded picture. H.264 with start codes, and with its settings before the first one.
bool chip_give(const void *data, size_t size, int64_t when, int64_t lasts);
bool chip_end(void);                        // That was all
// The next picture in the order that they are shown. It stays until chip_back().
enum chip_said chip_take(struct chip_picture *p);
void chip_back(void);
void chip_wait(int ms);                     // Until something may have changed
bool chip_jump(void);                       // Forgets all that it was given
void chip_stop(void);
// For the filter of the program: what it asks the device for. Returns how many.
int chip_asks(const unsigned **numbers);
