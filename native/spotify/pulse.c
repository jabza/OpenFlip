// A small libpulse.so.0 for Spotify's player alone. The player knows PulseAudio and
// PipeWire, and the phone has neither: programs play to ALSA's "default" here. So
// this library takes the sound, turns it into 48 kHz and hands it on. The player
// finds it through LD_LIBRARY_PATH, nothing else does.
//
// It has the 48 functions that the player looks for and none of the others. As with
// the real one, everything a program is told comes from the loop's own thread, with
// the lock held.
#define _GNU_SOURCE
#include "pulse-abi.h"
#include "resample.h"
#include <alsa/asoundlib.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
    PERIOD = 960, ROOM = 7680,       // Frames, as in /etc/asound.conf
    LOOK_US = 50000,                 // The sound is refilled that often
    AGAIN_US = 2000000,              // When there's no sound card
    LINGER_US = 2000000,             // The device stays open that long after the last sound
    LEAST_US = 200000,               // To have waiting, whatever the player asks for
    FADE = OUT_RATE / 100            // Frames from silence to full volume
};

struct pa_operation;
struct pa_stream;
struct pa_context;
// The player passes this on, but never looks inside.
struct pa_mainloop_api { void *userdata, *functions[14]; };
struct pa_threaded_mainloop {
    struct pa_mainloop_api api;
    pthread_mutex_t lock;
    pthread_cond_t work, news;       // For this thread, and for those who wait for it
    pthread_t thread;
    bool running, over;
    struct pa_operation *first, **last;
    struct pa_stream *streams;
};
typedef void (*context_fn)(struct pa_context *c, void *data);
typedef void (*success_fn)(void *of, int success, void *data);
typedef void (*event_fn)(struct pa_context *c, int event, uint32_t index, void *data);
typedef void (*info_fn)(struct pa_context *c, const struct sink_input_info *info, int end, void *data);
typedef void (*stream_fn)(struct pa_stream *s, void *data);
struct pa_context {
    struct pa_threaded_mainloop *loop;
    int refs, state;
    context_fn changed;
    void *changed_data;
    event_fn event;
    void *event_data;
};
struct pa_stream {
    struct pa_context *context;
    struct pa_stream *next;
    int refs, state;
    stream_fn changed, started, dry;
    void *changed_data, *started_data, *dry_data;
    struct sample_spec spec;
    int frame;                       // Bytes
    uint8_t *data;                   // A ring
    size_t size, head, held;         // Bytes: all, where the next goes out, how many wait
    size_t target, before;           // How many should wait, and how many it takes to begin
    bool corked, going, told;        // Going: enough was there to begin. Told: that it's heard
    int64_t written, read;
    struct timing_info timing;
    struct cvolume volume;
    float gain;                      // Now, on its way to what it should be
    struct resampler *resampler;
    snd_pcm_t *pcm;
    int64_t open_at, sounded;
};
struct pa_operation {
    struct pa_operation *next;
    int refs, state;
    enum { CONTEXT_STATE, STREAM_STATE, CONTEXT_DONE, STREAM_DONE, INFO, EVENT, STARTED, DRY } what;
    int value;
    struct pa_context *context;
    struct pa_stream *stream;
    void *call, *data;
};

static int64_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

// --- the loop ---

static void free_stream(struct pa_stream *s);
static void drop_context(struct pa_context *c) { if (!--c->refs) free(c); }
static void drop_stream(struct pa_stream *s) { if (!--s->refs) free_stream(s); }
static void drop(struct pa_operation *o)
{
    if (--o->refs) return;
    if (o->stream) drop_stream(o->stream);
    if (o->context) drop_context(o->context);
    free(o);
}

// The thread tells the player soon. The one who asks gets a reference as well.
static struct pa_operation *later(int what, struct pa_context *c, struct pa_stream *s, int value, void *call, void *data)
{
    struct pa_threaded_mainloop *l = c->loop;
    struct pa_operation *o = calloc(1, sizeof *o);
    if (!o) return NULL;
    *o = (struct pa_operation){ .refs = 2, .what = what, .value = value, .context = c, .stream = s, .call = call, .data = data };
    ++c->refs;
    if (s) ++s->refs;
    *l->last = o;
    l->last = &o->next;
    pthread_cond_signal(&l->work);
    return o;
}
static void tell(int what, struct pa_context *c, struct pa_stream *s, int value)
{
    struct pa_operation *o = later(what, c, s, value, NULL, NULL);
    if (o) drop(o);
}

static void run(struct pa_operation *o)
{
    struct pa_context *c = o->context;
    struct pa_stream *s = o->stream;
    switch (o->what) {
    case CONTEXT_STATE:
        if (c->state >= CONTEXT_FAILED) break;
        c->state = o->value;
        if (c->changed) c->changed(c, c->changed_data);
        break;
    case STREAM_STATE:
        if (s->state >= STREAM_FAILED) break;
        s->state = o->value;
        if (s->changed) s->changed(s, s->changed_data);
        break;
    case CONTEXT_DONE: if (o->call) ((success_fn)o->call)(c, 1, o->data); break;
    case STREAM_DONE: if (o->call) ((success_fn)o->call)(s, 1, o->data); break;
    case EVENT: if (c->event) c->event(c, SINK_INPUT_CHANGED, 1, c->event_data); break;
    case STARTED: if (s->started) s->started(s, s->started_data); break;
    case DRY: if (s->dry) s->dry(s, s->dry_data); break;
    case INFO:
        if (!o->call) break;
        if (s) {
            struct sink_input_info info = {
                .index = 1, .name = "Spotify", .owner_module = UINT32_MAX, .client = 1, .sample_spec = s->spec, .channel_map = { s->spec.channels, { 1, 2 } },
                .volume = s->volume, .resample_method = "", .driver = "ALSA", .corked = s->corked, .has_volume = 1, .volume_writable = 1
            };
            ((info_fn)o->call)(c, &info, 0, o->data);
        }
        ((info_fn)o->call)(c, NULL, s ? 1 : -1, o->data);
        break;
    }
    o->state = OPERATION_DONE;
}

static int64_t play(struct pa_stream *s, int64_t now);

static void *loop(void *data)
{
    struct pa_threaded_mainloop *l = data;
    pthread_mutex_lock(&l->lock);
    while (!l->over) {
        struct pa_operation *o = l->first;
        if (o) {
            if (!(l->first = o->next)) l->last = &l->first;
            run(o);
            drop(o);
            pthread_cond_broadcast(&l->news);
            continue;
        }
        int64_t now = now_us(), due = INT64_MAX;
        for (struct pa_stream *s = l->streams, *next; s; s = next) {
            next = s->next;
            int64_t at = play(s, now);
            if (at < due) due = at;
        }
        if (l->first || l->over) continue;
        if (due == INT64_MAX) pthread_cond_wait(&l->work, &l->lock);
        else {
            struct timespec until = { .tv_sec = due / 1000000, .tv_nsec = due % 1000000 * 1000 };
            pthread_cond_timedwait(&l->work, &l->lock, &until);
        }
    }
    pthread_mutex_unlock(&l->lock);
    return NULL;
}

API struct pa_threaded_mainloop *pa_threaded_mainloop_new(void)
{
    struct pa_threaded_mainloop *l = calloc(1, sizeof *l);
    if (!l) return NULL;
    pthread_mutexattr_t mutex;
    pthread_condattr_t clock;
    pthread_mutexattr_init(&mutex);
    pthread_mutexattr_settype(&mutex, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&l->lock, &mutex);
    pthread_mutexattr_destroy(&mutex);
    pthread_condattr_init(&clock);
    pthread_condattr_setclock(&clock, CLOCK_MONOTONIC);
    pthread_cond_init(&l->work, &clock);
    pthread_cond_init(&l->news, NULL);
    pthread_condattr_destroy(&clock);
    l->last = &l->first;
    return l;
}
API int pa_threaded_mainloop_start(struct pa_threaded_mainloop *l)
{
    if (l->running) return 0;
    l->over = false;
    if (pthread_create(&l->thread, NULL, loop, l)) return -1;
    pthread_setname_np(l->thread, "sound");
    l->running = true;
    return 0;
}
// Without the lock, as the real one asks for
API void pa_threaded_mainloop_stop(struct pa_threaded_mainloop *l)
{
    if (!l->running) return;
    pthread_mutex_lock(&l->lock);
    l->over = true;
    pthread_cond_signal(&l->work);
    pthread_mutex_unlock(&l->lock);
    pthread_join(l->thread, NULL);
    l->running = false;
}
API void pa_threaded_mainloop_free(struct pa_threaded_mainloop *l)
{
    pa_threaded_mainloop_stop(l);
    while (l->first) {
        struct pa_operation *o = l->first;
        l->first = o->next;
        o->state = OPERATION_CANCELLED;
        drop(o);
    }
    pthread_cond_destroy(&l->news);
    pthread_cond_destroy(&l->work);
    pthread_mutex_destroy(&l->lock);
    free(l);
}
API void pa_threaded_mainloop_lock(struct pa_threaded_mainloop *l) { pthread_mutex_lock(&l->lock); }
API void pa_threaded_mainloop_unlock(struct pa_threaded_mainloop *l) { pthread_mutex_unlock(&l->lock); }
API void pa_threaded_mainloop_wait(struct pa_threaded_mainloop *l) { pthread_cond_wait(&l->news, &l->lock); }
API void pa_threaded_mainloop_signal(struct pa_threaded_mainloop *l, int accept) { (void)accept; pthread_cond_broadcast(&l->news); }
API struct pa_mainloop_api *pa_threaded_mainloop_get_api(struct pa_threaded_mainloop *l) { return &l->api; }

API int pa_operation_get_state(const struct pa_operation *o) { return o->state; }
API void pa_operation_unref(struct pa_operation *o) { drop(o); }

// --- small things ---

API const char *pa_strerror(int error) { return error ? "No sound" : "OK"; }
API struct timeval *pa_gettimeofday(struct timeval *t) { gettimeofday(t, NULL); return t; }
API usec_t pa_timeval_diff(const struct timeval *a, const struct timeval *b)
{
    int64_t far = ((int64_t)a->tv_sec - b->tv_sec) * 1000000 + a->tv_usec - b->tv_usec;
    return (usec_t)(far < 0 ? -far : far);
}
static int width(int format) { return format == S16LE ? 2 : format == FLOAT32LE || format == S32LE || format == S24_32LE ? 4 : 0; }
API size_t pa_usec_to_bytes(usec_t t, const struct sample_spec *spec)
{
    return (size_t)(t * spec->rate / 1000000) * spec->channels * (size_t)width(spec->format);
}
API uint32_t pa_cvolume_avg(const struct cvolume *v)
{
    uint64_t sum = 0;
    for (int i = 0; i < v->channels && i < CHANNELS; ++i) sum += v->values[i];
    return v->channels ? (uint32_t)(sum / v->channels) : 0;
}
API struct cvolume *pa_cvolume_set(struct cvolume *v, unsigned channels, uint32_t value)
{
    v->channels = (uint8_t)(channels > CHANNELS ? CHANNELS : channels);
    for (int i = 0; i < v->channels; ++i) v->values[i] = value;
    return v;
}
// Names for a volume control that the phone doesn't have
API void *pa_proplist_new(void) { return calloc(1, 1); }
API void pa_proplist_free(void *p) { free(p); }
API int pa_proplist_sets(void *p, const char *key, const char *value) { (void)p, (void)key, (void)value; return 0; }

// --- the connection, which is always there ---

API struct pa_context *pa_context_new(struct pa_mainloop_api *api, const char *name)
{
    (void)name;
    struct pa_context *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->loop = (struct pa_threaded_mainloop *)api; // Its first member
    c->refs = 1;
    return c;
}
API void pa_context_unref(struct pa_context *c) { drop_context(c); }
API int pa_context_errno(const struct pa_context *c) { (void)c; return 0; }
API int pa_context_get_state(const struct pa_context *c) { return c->state; }
API void pa_context_set_state_callback(struct pa_context *c, context_fn call, void *data) { c->changed = call; c->changed_data = data; }
API int pa_context_connect(struct pa_context *c, const char *server, int flags, const void *spawn)
{
    (void)server, (void)flags, (void)spawn;
    c->state = CONTEXT_CONNECTING;
    tell(CONTEXT_STATE, c, NULL, CONTEXT_READY);
    return 0;
}
API void pa_context_disconnect(struct pa_context *c)
{
    if (c->state >= CONTEXT_FAILED) return;
    c->state = CONTEXT_OVER;
    if (c->changed) c->changed(c, c->changed_data);
}
API void pa_context_set_subscribe_callback(struct pa_context *c, event_fn call, void *data) { c->event = call; c->event_data = data; }
API struct pa_operation *pa_context_subscribe(struct pa_context *c, int mask, success_fn call, void *data)
{
    (void)mask;
    return later(CONTEXT_DONE, c, NULL, 0, (void *)call, data);
}

// There is one at a time. The newest counts.
static struct pa_stream *of(struct pa_context *c)
{
    for (struct pa_stream *s = c->loop->streams; s; s = s->next) if (s->context == c) return s;
    return NULL;
}
API struct pa_operation *pa_context_get_sink_input_info(struct pa_context *c, uint32_t index, info_fn call, void *data)
{
    (void)index;
    return later(INFO, c, of(c), 0, (void *)call, data);
}
API struct pa_operation *pa_context_set_sink_input_volume(struct pa_context *c, uint32_t index, const struct cvolume *volume, success_fn call, void *data)
{
    (void)index;
    struct pa_stream *s = of(c);
    if (s) s->volume = *volume;
    struct pa_operation *o = later(CONTEXT_DONE, c, NULL, 0, (void *)call, data);
    tell(EVENT, c, NULL, 0);
    return o;
}

// --- a stream ---

static void leave(struct pa_stream *s)
{
    for (struct pa_stream **at = &s->context->loop->streams; *at; at = &(*at)->next) if (*at == s) { *at = s->next; break; }
    if (s->pcm) snd_pcm_close(s->pcm);
    s->pcm = NULL;
}
static void free_stream(struct pa_stream *s)
{
    leave(s);
    resampler_free(s->resampler);
    drop_context(s->context);
    free(s->data);
    free(s);
}

API struct pa_stream *pa_stream_new_with_proplist(struct pa_context *c, const char *name, const struct sample_spec *spec, const struct channel_map *map, void *list)
{
    (void)name, (void)map, (void)list;
    if (!width(spec->format) || spec->channels < 1 || spec->channels > CHANNELS) return NULL;
    struct pa_stream *s = calloc(1, sizeof *s);
    if (!s || !(s->resampler = resampler_new((int)spec->rate))) return free(s), NULL;
    s->refs = 1;
    s->context = c;
    ++c->refs;
    s->spec = *spec;
    s->frame = width(spec->format) * spec->channels;
    pa_cvolume_set(&s->volume, spec->channels, NORMAL);
    return s;
}
API struct pa_stream *pa_stream_new(struct pa_context *c, const char *name, const struct sample_spec *spec, const struct channel_map *map)
{
    return pa_stream_new_with_proplist(c, name, spec, map, NULL);
}
API void pa_stream_unref(struct pa_stream *s) { drop_stream(s); }
API int pa_stream_get_state(const struct pa_stream *s) { return s->state; }
API uint32_t pa_stream_get_index(const struct pa_stream *s) { (void)s; return 1; }
API void pa_stream_set_state_callback(struct pa_stream *s, stream_fn call, void *data) { s->changed = call; s->changed_data = data; }
API void pa_stream_set_started_callback(struct pa_stream *s, stream_fn call, void *data) { s->started = call; s->started_data = data; }
API void pa_stream_set_underflow_callback(struct pa_stream *s, stream_fn call, void *data) { s->dry = call; s->dry_data = data; }

API int pa_stream_connect_playback(struct pa_stream *s, const char *device, const struct buffer_attr *a, int flags, const struct cvolume *volume, struct pa_stream *with)
{
    (void)device, (void)with;
    const uint32_t any = UINT32_MAX;
    size_t second = (size_t)s->spec.rate * (size_t)s->frame, least = pa_usec_to_bytes(LEAST_US, &s->spec);
    size_t target = a && a->tlength != any ? a->tlength : 2 * second;
    if (target < least) target = least;
    if (target > 10 * second) target = 10 * second;
    target -= target % (size_t)s->frame;
    size_t before = a && a->prebuf != any ? a->prebuf : target;
    s->before = before > target ? target : before;
    s->target = target;
    // Room for more than it should have, since a write may be larger than asked for
    s->size = target + 2 * second;
    if (!(s->data = malloc(s->size))) return -1;
    if (volume) s->volume = *volume;
    s->corked = flags & START_CORKED;
    s->state = STREAM_CREATING;
    s->next = s->context->loop->streams;
    s->context->loop->streams = s;
    tell(STREAM_STATE, s->context, s, STREAM_READY);
    return 0;
}
API int pa_stream_disconnect(struct pa_stream *s)
{
    leave(s);
    if (s->state < STREAM_FAILED) tell(STREAM_STATE, s->context, s, STREAM_OVER);
    return 0;
}

API size_t pa_stream_writable_size(const struct pa_stream *s)
{
    if (s->state != STREAM_READY) return (size_t)-1;
    return s->held < s->target ? s->target - s->held : 0;
}
API int pa_stream_write(struct pa_stream *s, const void *data, size_t bytes, void (*release)(void *), int64_t offset, int seek)
{
    (void)offset, (void)seek;
    if (s->state != STREAM_READY || bytes % (size_t)s->frame || bytes > s->size - s->held) return -1;
    size_t at = (s->head + s->held) % s->size, first = s->size - at;
    if (first > bytes) first = bytes;
    memcpy(s->data + at, data, first);
    memcpy(s->data, (const uint8_t *)data + first, bytes - first);
    s->held += bytes;
    s->written += (int64_t)bytes;
    if (release) release((void *)data);
    if (!s->told && !s->corked) pthread_cond_signal(&s->context->loop->work);
    return 0;
}

API int pa_stream_is_corked(const struct pa_stream *s) { return s->corked; }
API struct pa_operation *pa_stream_cork(struct pa_stream *s, int cork, success_fn call, void *data)
{
    s->corked = cork;
    return later(STREAM_DONE, s->context, s, 0, (void *)call, data);
}
API struct pa_operation *pa_stream_flush(struct pa_stream *s, success_fn call, void *data)
{
    s->head = s->held = 0;
    s->written = s->read;
    s->gain = 0;            // What comes next fades in, as it doesn't fit to what was heard
    s->going = s->going && !s->before;
    resampler_reset(s->resampler);
    return later(STREAM_DONE, s->context, s, 0, (void *)call, data);
}

static void time_it(struct pa_stream *s)
{
    snd_pcm_sframes_t ahead = 0;
    if (!s->pcm || snd_pcm_delay(s->pcm, &ahead) < 0 || ahead < 0) ahead = 0;
    gettimeofday(&s->timing.timestamp, NULL);
    s->timing.synchronized_clocks = 1;
    s->timing.sink_usec = (usec_t)ahead * 1000000 / OUT_RATE;
    s->timing.configured_sink_usec = (usec_t)ROOM * 1000000 / OUT_RATE;
    s->timing.playing = s->going && !s->corked;
    s->timing.write_index = s->written;
    s->timing.read_index = s->read;
}
API const struct timing_info *pa_stream_get_timing_info(struct pa_stream *s)
{
    if (s->state != STREAM_READY) return NULL;
    time_it(s);
    return &s->timing;
}
API struct pa_operation *pa_stream_update_timing_info(struct pa_stream *s, success_fn call, void *data)
{
    return later(STREAM_DONE, s->context, s, 0, (void *)call, data);
}

// --- from the ring to ALSA ---

static bool open_sound(struct pa_stream *s, int64_t now)
{
    if (s->pcm) return true;
    if (now < s->open_at) return false;
    s->open_at = now + AGAIN_US;
    if (snd_pcm_open(&s->pcm, "default", SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK) < 0) return s->pcm = NULL, false;
    snd_pcm_hw_params_t *hw;
    snd_pcm_sw_params_t *sw;
    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_sw_params_alloca(&sw);
    snd_pcm_uframes_t period = PERIOD, room = ROOM;
    unsigned rate = OUT_RATE;
    if (snd_pcm_hw_params_any(s->pcm, hw) >= 0 && !snd_pcm_hw_params_set_access(s->pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED) &&
        !snd_pcm_hw_params_set_format(s->pcm, hw, SND_PCM_FORMAT_S16_LE) && !snd_pcm_hw_params_set_channels(s->pcm, hw, 2) &&
        !snd_pcm_hw_params_set_rate_near(s->pcm, hw, &rate, NULL) && rate == OUT_RATE &&
        !snd_pcm_hw_params_set_period_size_near(s->pcm, hw, &period, NULL) && !snd_pcm_hw_params_set_buffer_size_near(s->pcm, hw, &room) &&
        !snd_pcm_hw_params(s->pcm, hw) && !snd_pcm_sw_params_current(s->pcm, sw) &&
        !snd_pcm_sw_params_set_start_threshold(s->pcm, sw, room - period) && !snd_pcm_sw_params(s->pcm, sw)) return true;
    snd_pcm_close(s->pcm);
    s->pcm = NULL;
    return false;
}

static float sample(const struct pa_stream *s, size_t frame, int channel)
{
    const uint8_t *at = s->data + (s->head + frame * (size_t)s->frame) % s->size;
    at += channel * width(s->spec.format);
    int32_t whole;
    int16_t half;
    float real;
    switch (s->spec.format) {
    case FLOAT32LE: memcpy(&real, at, 4); return real;
    case S16LE: memcpy(&half, at, 2); return (float)half / 32768;
    case S24_32LE: memcpy(&whole, at, 4); return (float)((int32_t)((uint32_t)whole << 8) >> 8) / 8388608;
    default: memcpy(&whole, at, 4); return (float)whole / 2147483648.f;
    }
}

// Makes at most one period. Returns its frames, or 0 if nothing waits.
static int make(struct pa_stream *s, int16_t *out, bool on)
{
    float in[2 * RESAMPLE_IN], real[2 * PERIOD];
    int frames = resampler_needs(s->resampler, PERIOD), here = (int)(s->held / (size_t)s->frame), second = s->spec.channels > 1;
    if (frames > here) frames = here;
    for (int i = 0; i < frames; ++i) {
        in[2 * i] = sample(s, (size_t)i, 0);
        in[2 * i + 1] = sample(s, (size_t)i, second);
    }
    size_t bytes = (size_t)frames * (size_t)s->frame;
    s->head = (s->head + bytes) % s->size;
    s->held -= bytes;
    s->read += (int64_t)bytes;
    int made = resampler_run(s->resampler, in, frames, real, PERIOD);
    float level = (float)pa_cvolume_avg(&s->volume) / NORMAL, to = on ? level * level * level : 0;
    for (int i = 0; i < made; ++i) {
        if (s->gain < to) s->gain = fminf(to, s->gain + 1.f / FADE);
        else if (s->gain > to) s->gain = fmaxf(to, s->gain - 1.f / FADE);
        for (int c = 0; c < 2; ++c) {
            float v = real[2 * i + c] * s->gain * 32767;
            out[2 * i + c] = (int16_t)lrintf(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
    }
    return made;
}

static void close_sound(struct pa_stream *s)
{
    snd_pcm_close(s->pcm);
    s->pcm = NULL;
}

// Keeps the device filled. Returns when to look again.
static int64_t play(struct pa_stream *s, int64_t now)
{
    if (s->state != STREAM_READY) return INT64_MAX;
    if (!s->going && !s->corked && s->held && s->held >= s->before) s->going = true;
    bool on = s->going && !s->corked;
    if (!on && !(s->gain > 0 && s->held && s->pcm)) {
        // What was written is still heard. Then the device rests, which the phone needs to sleep.
        s->gain = 0;
        if (!s->pcm) return INT64_MAX;
        if (snd_pcm_state(s->pcm) == SND_PCM_STATE_PREPARED) snd_pcm_start(s->pcm);
        if (now < s->sounded + LINGER_US) return s->sounded + LINGER_US;
        close_sound(s);
        return INT64_MAX;
    }
    if (!open_sound(s, now)) return s->open_at;
    snd_pcm_sframes_t room = snd_pcm_avail_update(s->pcm);
    if (room == -EPIPE || room == -ESTRPIPE) {
        if (on && !s->held) {
            // Everything was heard, and the player brought nothing new in time.
            if (s->before) s->going = false;
            if (s->told) tell(DRY, s->context, s, 0);
            s->told = false;
            return INT64_MAX;
        }
        room = snd_pcm_recover(s->pcm, (int)room, 1) < 0 ? -EIO : snd_pcm_avail_update(s->pcm);
    }
    while (room >= PERIOD && (s->held || on)) {
        int16_t out[2 * PERIOD];
        int made = make(s, out, on);
        if (!made) break;
        snd_pcm_sframes_t n = snd_pcm_writei(s->pcm, out, (snd_pcm_uframes_t)made);
        if (n < 0) { room = n == -EAGAIN ? 0 : n; break; }
        room -= n;
        s->sounded = now;
        if (!on && s->gain <= 0) break;
    }
    if (room < 0 && room != -EPIPE) {
        // The card went away, for example since the modem started again.
        close_sound(s);
        s->open_at = now + AGAIN_US;
        return s->open_at;
    }
    // The end of a song may be too short to start by itself.
    if (!s->held && snd_pcm_state(s->pcm) == SND_PCM_STATE_PREPARED) snd_pcm_start(s->pcm);
    if (on && !s->told && s->sounded == now) {
        s->told = true;
        tell(STARTED, s->context, s, 0);
    }
    return now + LOOK_US;
}
