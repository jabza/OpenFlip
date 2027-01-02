// Compares native/spotify/pulse-abi.h with PulseAudio's own headers. It only has to
// compile, for a 32-bit ARM with 64-bit time as well.
#include <pulse/pulseaudio.h>
#include "../../native/spotify/pulse-abi.h"

#define SAME(ours, theirs) _Static_assert(ours == theirs, #ours)
#define FIELD(ours, theirs, name) SAME(offsetof(struct ours, name), offsetof(theirs, name))
SAME(sizeof(struct sample_spec), sizeof(pa_sample_spec));
FIELD(sample_spec, pa_sample_spec, format); FIELD(sample_spec, pa_sample_spec, rate); FIELD(sample_spec, pa_sample_spec, channels);
SAME(sizeof(struct channel_map), sizeof(pa_channel_map)); FIELD(channel_map, pa_channel_map, map);
SAME(sizeof(struct cvolume), sizeof(pa_cvolume)); FIELD(cvolume, pa_cvolume, values);
SAME(sizeof(struct buffer_attr), sizeof(pa_buffer_attr));
FIELD(buffer_attr, pa_buffer_attr, tlength); FIELD(buffer_attr, pa_buffer_attr, prebuf); FIELD(buffer_attr, pa_buffer_attr, minreq);
SAME(sizeof(struct timing_info), sizeof(pa_timing_info));
FIELD(timing_info, pa_timing_info, timestamp); FIELD(timing_info, pa_timing_info, synchronized_clocks); FIELD(timing_info, pa_timing_info, sink_usec);
FIELD(timing_info, pa_timing_info, playing); FIELD(timing_info, pa_timing_info, write_index_corrupt); FIELD(timing_info, pa_timing_info, write_index);
FIELD(timing_info, pa_timing_info, read_index_corrupt); FIELD(timing_info, pa_timing_info, read_index);
FIELD(timing_info, pa_timing_info, configured_sink_usec); FIELD(timing_info, pa_timing_info, since_underrun);
SAME(sizeof(struct sink_input_info), sizeof(pa_sink_input_info));
FIELD(sink_input_info, pa_sink_input_info, name); FIELD(sink_input_info, pa_sink_input_info, sink); FIELD(sink_input_info, pa_sink_input_info, sample_spec);
FIELD(sink_input_info, pa_sink_input_info, channel_map); FIELD(sink_input_info, pa_sink_input_info, volume); FIELD(sink_input_info, pa_sink_input_info, buffer_usec);
FIELD(sink_input_info, pa_sink_input_info, mute); FIELD(sink_input_info, pa_sink_input_info, corked); FIELD(sink_input_info, pa_sink_input_info, has_volume);
FIELD(sink_input_info, pa_sink_input_info, volume_writable);
SAME(S16LE, PA_SAMPLE_S16LE); SAME(FLOAT32LE, PA_SAMPLE_FLOAT32LE); SAME(S32LE, PA_SAMPLE_S32LE); SAME(S24_32LE, PA_SAMPLE_S24_32LE);
SAME(CONTEXT_CONNECTING, PA_CONTEXT_CONNECTING); SAME(CONTEXT_READY, PA_CONTEXT_READY); SAME(CONTEXT_FAILED, PA_CONTEXT_FAILED); SAME(CONTEXT_OVER, PA_CONTEXT_TERMINATED);
SAME(STREAM_CREATING, PA_STREAM_CREATING); SAME(STREAM_READY, PA_STREAM_READY); SAME(STREAM_FAILED, PA_STREAM_FAILED); SAME(STREAM_OVER, PA_STREAM_TERMINATED);
SAME(OPERATION_RUNNING, PA_OPERATION_RUNNING); SAME(OPERATION_DONE, PA_OPERATION_DONE); SAME(OPERATION_CANCELLED, PA_OPERATION_CANCELLED);
SAME(START_CORKED, PA_STREAM_START_CORKED); SAME(SINK_INPUT_CHANGED, (PA_SUBSCRIPTION_EVENT_SINK_INPUT | PA_SUBSCRIPTION_EVENT_CHANGE));
SAME(NORMAL, PA_VOLUME_NORM); SAME(CHANNELS, PA_CHANNELS_MAX);
int main(void) { return 0; }
