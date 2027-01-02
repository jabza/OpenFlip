// The part of PulseAudio's client interface that Spotify's player uses, in our own
// words. Order, size and numbers are fixed by the real one (libpulse.so.0), which
// tests/spotify/pulse-abi.c compares this with.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/time.h>

#define API __attribute__((visibility("default")))
enum { NORMAL = 0x10000, CHANNELS = 32 };     // Full volume
enum format { S16LE = 3, FLOAT32LE = 5, S32LE = 7, S24_32LE = 11 };
enum context_state { CONTEXT_NEW, CONTEXT_CONNECTING, CONTEXT_READY = 4, CONTEXT_FAILED, CONTEXT_OVER };
enum stream_state { STREAM_NEW, STREAM_CREATING, STREAM_READY, STREAM_FAILED, STREAM_OVER };
enum operation_state { OPERATION_RUNNING, OPERATION_DONE, OPERATION_CANCELLED };
enum { START_CORKED = 1 };                    // Of a stream's flags
enum { SINK_INPUT_CHANGED = 0x12 };           // Of a subscription

typedef uint64_t usec_t;
struct sample_spec { int format; uint32_t rate; uint8_t channels; };
struct channel_map { uint8_t channels; int map[CHANNELS]; };
struct cvolume { uint8_t channels; uint32_t values[CHANNELS]; };
struct buffer_attr { uint32_t maxlength, tlength, prebuf, minreq, fragsize; }; // In bytes
struct timing_info {
    struct timeval timestamp;
    int synchronized_clocks;
    usec_t sink_usec, source_usec, transport_usec;
    int playing, write_index_corrupt;
    int64_t write_index;
    int read_index_corrupt;
    int64_t read_index;
    usec_t configured_sink_usec, configured_source_usec;
    int64_t since_underrun;
};
struct sink_input_info {
    uint32_t index;
    const char *name;
    uint32_t owner_module, client, sink;
    struct sample_spec sample_spec;
    struct channel_map channel_map;
    struct cvolume volume;
    usec_t buffer_usec, sink_usec;
    const char *resample_method, *driver;
    int mute;
    void *proplist;
    int corked, has_volume, volume_writable;
    void *format;
};
