// Plays through native/spotify/pulse.c as a program that believes in PulseAudio, and
// measures what arrives at a made-up card. tests/spotify/pulse.sh builds and runs it.
#include <math.h>
#include <pulse/pulseaudio.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

extern int16_t fake_heard[];
extern int fake_frames, fake_opened, fake_closed;
extern bool fake_card;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static pa_threaded_mainloop *loop;
static pa_context *context;
static pa_stream *stream;
static int starts, dries, events, rate;
static long at;             // The next frame of the tone
static double tone = 997, loud = 0.5;

static void on_context(pa_context *c, void *d) { (void)c, (void)d; pa_threaded_mainloop_signal(loop, 0); }
static void on_stream(pa_stream *s, void *d) { (void)s, (void)d; pa_threaded_mainloop_signal(loop, 0); }
static void on_started(pa_stream *s, void *d) { (void)s, (void)d; ++starts; }
static void on_dry(pa_stream *s, void *d) { (void)s, (void)d; ++dries; }
static void on_event(pa_context *c, pa_subscription_event_type_t t, uint32_t i, void *d) { (void)c, (void)t, (void)i, (void)d; ++events; }
static void on_done(pa_stream *s, int ok, void *d) { (void)s; *(int *)d = ok; pa_threaded_mainloop_signal(loop, 0); }
static void on_set(pa_context *c, int ok, void *d) { (void)c; *(int *)d = ok; pa_threaded_mainloop_signal(loop, 0); }
static void on_info(pa_context *c, const pa_sink_input_info *i, int end, void *d)
{
    (void)c;
    if (!end) *(pa_volume_t *)d = pa_cvolume_avg(&i->volume);
    pa_threaded_mainloop_signal(loop, 0);
}
static void finish(pa_operation *o)
{
    CHECK(o);
    while (pa_operation_get_state(o) == PA_OPERATION_RUNNING) pa_threaded_mainloop_wait(loop);
    pa_operation_unref(o);
}

static void open_stream(int hz, pa_sample_format_t format)
{
    pa_sample_spec spec = { .format = format, .rate = (uint32_t)hz, .channels = 2 };
    pa_buffer_attr want = { .maxlength = UINT32_MAX, .tlength = (uint32_t)pa_usec_to_bytes(300000, &spec), .prebuf = UINT32_MAX, .minreq = UINT32_MAX };
    CHECK(pa_usec_to_bytes(1000000, &spec) == (size_t)hz * (format == PA_SAMPLE_S16LE ? 4 : 8));
    rate = hz;
    at = starts = dries = 0;
    pa_proplist *list = pa_proplist_new();
    pa_proplist_sets(list, "media.role", "music");
    CHECK((stream = pa_stream_new_with_proplist(context, "Test", &spec, NULL, list)));
    pa_proplist_free(list);
    pa_stream_set_state_callback(stream, on_stream, NULL);
    pa_stream_set_started_callback(stream, on_started, NULL);
    pa_stream_set_underflow_callback(stream, on_dry, NULL);
    CHECK(!pa_stream_connect_playback(stream, NULL, &want, PA_STREAM_START_CORKED | PA_STREAM_AUTO_TIMING_UPDATE, NULL, NULL));
    while (pa_stream_get_state(stream) != PA_STREAM_READY) pa_threaded_mainloop_wait(loop);
    CHECK(pa_stream_is_corked(stream));
}
static void close_stream(void)
{
    pa_stream_disconnect(stream);
    pa_stream_unref(stream);
    pa_threaded_mainloop_unlock(loop);
    usleep(20000);
    pa_threaded_mainloop_lock(loop);
    fake_frames = 0;
}
// As a player does: looks how much fits, and brings that
static void bring(int ms, pa_sample_format_t format)
{
    while (ms > 0) {
        size_t room = pa_stream_writable_size(stream), one = format == PA_SAMPLE_S16LE ? 4 : 8, n = room / one;
        void *data = NULL;
        CHECK(room != (size_t)-1 && (!n || (data = malloc(n * one))));
        for (size_t i = 0; i < n; ++i, ++at) {
            double v = loud * sin(2 * M_PI * tone * (double)at / rate);
            if (one == 8) ((float *)data)[2*i] = (float)v, ((float *)data)[2*i + 1] = (float)-v;
            else ((int16_t *)data)[2*i] = (int16_t)lrint(v * 32767), ((int16_t *)data)[2*i + 1] = (int16_t)lrint(-v * 32767);
        }
        if (n) CHECK(!pa_stream_write(stream, data, n * one, free, 0, PA_SEEK_RELATIVE));
        pa_threaded_mainloop_unlock(loop);
        usleep(10000);
        pa_threaded_mainloop_lock(loop);
        ms -= 10;
    }
}
static void rest(int ms)
{
    pa_threaded_mainloop_unlock(loop);
    usleep((useconds_t)ms * 1000);
    pa_threaded_mainloop_lock(loop);
}

// How loud the tone is, and by how many dB everything else is below it
static double clean(int from, int count, double *level)
{
    double s = 0, c = 0, ss = 0, cc = 0, sc = 0, rest = 0;
    for (int i = 0; i < count; ++i) {
        double v = fake_heard[2 * (from + i)] / 32767.0, x = 2 * M_PI * tone * i / 48000;
        s += v * sin(x), c += v * cos(x), ss += sin(x) * sin(x), cc += cos(x) * cos(x), sc += sin(x) * cos(x);
        CHECK(abs(fake_heard[2 * (from + i)] + fake_heard[2 * (from + i) + 1]) <= 1);
    }
    double a = (s * cc - c * sc) / (ss * cc - sc * sc), b = (c * ss - s * sc) / (ss * cc - sc * sc);
    for (int i = 0; i < count; ++i) {
        double x = 2 * M_PI * tone * i / 48000, off = fake_heard[2 * (from + i)] / 32767.0 - a * sin(x) - b * cos(x);
        rest += off * off;
    }
    *level = sqrt(a * a + b * b);
    return 10 * log10(*level * *level / 2 * count / rest);
}
static int loudest(int from, int to)
{
    int most = 0;
    for (int i = from; i < to; ++i) if (abs(fake_heard[2 * i]) > most) most = abs(fake_heard[2 * i]);
    return most;
}

int main(void)
{
    double level;
    int done = 0;
    CHECK((loop = pa_threaded_mainloop_new()) && (context = pa_context_new(pa_threaded_mainloop_get_api(loop), "test")));
    pa_context_set_state_callback(context, on_context, NULL);
    CHECK(!pa_context_connect(context, NULL, PA_CONTEXT_NOFLAGS, NULL));
    CHECK(!pa_threaded_mainloop_start(loop));
    pa_threaded_mainloop_lock(loop);
    while (pa_context_get_state(context) != PA_CONTEXT_READY) pa_threaded_mainloop_wait(loop);
    pa_context_set_subscribe_callback(context, on_event, NULL);
    finish(pa_context_subscribe(context, PA_SUBSCRIPTION_MASK_SINK_INPUT, on_set, &done));
    CHECK(done == 1);

    // Music at 44.1 kHz arrives as it was, only at 48 kHz. Nothing plays before it's uncorked.
    open_stream(44100, PA_SAMPLE_FLOAT32LE);
    bring(100, PA_SAMPLE_FLOAT32LE);
    CHECK(!fake_opened && !starts && !pa_stream_writable_size(stream));
    done = 0;
    finish(pa_stream_cork(stream, 0, on_done, &done));
    CHECK(done == 1 && !pa_stream_is_corked(stream));
    bring(1200, PA_SAMPLE_FLOAT32LE);
    CHECK(starts == 1 && !dries && fake_opened == 1);
    CHECK(fake_frames > 48000 && fake_frames < 48000 * 3 / 2);
    double noise = clean(4800, 38400, &level);
    printf("44.1 kHz: level %.4f, everything else %.1f dB below\n", level, noise);
    CHECK(fabs(level - loud) < 0.002 && noise > 78);

    // What it says about the time
    done = 0;
    finish(pa_stream_update_timing_info(stream, on_done, &done));
    const pa_timing_info *t = pa_stream_get_timing_info(stream);
    CHECK(done && t && t->playing && t->write_index == at * 8 && t->read_index <= t->write_index);
    double behind = (double)(t->write_index - t->read_index) / 8 / 44100 + (double)t->sink_usec / 1e6;
    printf("Delay %.0f ms\n", behind * 1000);
    CHECK(behind > 0.2 && behind < 0.5);

    // Half the volume. It arrives without a jump, and the player hears of it.
    pa_cvolume half;
    pa_cvolume_set(&half, 2, PA_VOLUME_NORM / 2);
    finish(pa_context_set_sink_input_volume(context, pa_stream_get_index(stream), &half, on_set, &done));
    pa_volume_t said = 0;
    finish(pa_context_get_sink_input_info(context, pa_stream_get_index(stream), on_info, &said));
    bring(700, PA_SAMPLE_FLOAT32LE);
    CHECK(said == PA_VOLUME_NORM / 2 && events == 1);
    clean(fake_frames - 9600, 9600, &level);
    CHECK(fabs(level - loud / 8) < 0.001);
    pa_cvolume_set(&half, 2, PA_VOLUME_NORM);
    finish(pa_context_set_sink_input_volume(context, 1, &half, NULL, NULL));
    bring(400, PA_SAMPLE_FLOAT32LE);

    // A pause fades out, and the device rests after a while. Then it goes on where it was.
    finish(pa_stream_cork(stream, 1, NULL, NULL));
    rest(300);
    int stopped = fake_frames;
    CHECK(abs(fake_heard[2 * stopped - 2]) < 200);
    rest(200);
    CHECK(fake_frames == stopped && !fake_closed);
    rest(2000);
    CHECK(fake_closed == 1);
    finish(pa_stream_cork(stream, 0, NULL, NULL));
    bring(500, PA_SAMPLE_FLOAT32LE);
    CHECK(fake_opened == 2 && fake_frames > stopped + 9600 && abs(fake_heard[2 * stopped]) < 200 && !dries);

    // Nothing new in time: it says so once, plays what there was, and begins again.
    int before = starts;
    rest(900);
    CHECK(dries == 1);
    CHECK(loudest(fake_frames - 960, fake_frames) > 15000);
    bring(500, PA_SAMPLE_FLOAT32LE);
    CHECK(dries == 1 && starts == before + 1);

    // Another song: the rest of the old one is thrown away.
    finish(pa_stream_flush(stream, NULL, NULL));
    t = pa_stream_get_timing_info(stream);
    CHECK(t->write_index == t->read_index && pa_stream_writable_size(stream) > 300 * 44 * 8 - 800);
    bring(300, PA_SAMPLE_FLOAT32LE);
    close_stream();

    // Other rates and formats
    static const struct { int rate; pa_sample_format_t format; double tone, least; } kinds[] = {
        { 48000, PA_SAMPLE_FLOAT32LE, 997, 85 }, { 44100, PA_SAMPLE_S16LE, 15000, 70 }, { 96000, PA_SAMPLE_FLOAT32LE, 997, 75 },
        { 22050, PA_SAMPLE_FLOAT32LE, 997, 75 }, { 44100, PA_SAMPLE_FLOAT32LE, 18000, 60 }
    };
    for (size_t i = 0; i < sizeof kinds / sizeof *kinds; ++i) {
        tone = kinds[i].tone;
        open_stream(kinds[i].rate, kinds[i].format);
        finish(pa_stream_cork(stream, 0, NULL, NULL));
        bring(500, kinds[i].format);
        noise = clean(4800, 9600, &level);
        printf("%d Hz, tone of %.0f: level %.4f, everything else %.1f dB below\n", kinds[i].rate, tone, level, noise);
        CHECK(fabs(level - loud) < 0.01 && noise > kinds[i].least);
        close_stream();
    }
    // What the phone can't play stays silent instead of coming back as another tone.
    tone = 30000;
    open_stream(96000, PA_SAMPLE_FLOAT32LE);
    finish(pa_stream_cork(stream, 0, NULL, NULL));
    bring(400, PA_SAMPLE_FLOAT32LE);
    CHECK(loudest(4800, 9600) < 30);
    close_stream();

    // A phone without a card keeps the music until there is one.
    tone = 997;
    fake_card = false;
    open_stream(44100, PA_SAMPLE_FLOAT32LE);
    finish(pa_stream_cork(stream, 0, NULL, NULL));
    bring(300, PA_SAMPLE_FLOAT32LE);
    t = pa_stream_get_timing_info(stream);
    CHECK(!t->read_index && !starts && !dries);
    fake_card = true;
    bring(2200, PA_SAMPLE_FLOAT32LE);
    CHECK(starts == 1 && fake_frames > 2400);
    // And it goes away in the middle of a song.
    fake_card = false;
    bring(200, PA_SAMPLE_FLOAT32LE);
    fake_card = true;
    int gone = fake_frames;
    bring(2300, PA_SAMPLE_FLOAT32LE);
    CHECK(fake_frames > gone + 2400);
    close_stream();

    pa_context_disconnect(context);
    pa_context_unref(context);
    pa_threaded_mainloop_unlock(loop);
    pa_threaded_mainloop_stop(loop);
    pa_threaded_mainloop_free(loop);
    CHECK(fake_opened == fake_closed);
    puts("OPENFLIP_SPOTIFY_SOUND_OK");
    return 0;
}
