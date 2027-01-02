// A sound card for tests/spotify/pulse-test.c: it takes 48 kHz stereo at the speed of
// the clock and keeps what it got. FAKE_CARD=0 is a phone without one.
#include <alsa/asoundlib.h>
#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { ROOM = 7680, MOST = 48000 * 30 };
int16_t fake_heard[2 * MOST];
int fake_frames, fake_opened, fake_closed;
bool fake_card = true;
static struct { bool open; snd_pcm_state_t state; int64_t since; long written, threshold; } card;

static int64_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}
static long waiting(void)
{
    if (card.state != SND_PCM_STATE_RUNNING) return card.written;
    long left = card.written - (long)((now_us() - card.since) * 48 / 1000);
    if (left > 0) return left;
    card.state = SND_PCM_STATE_XRUN;
    card.written = 0;
    return 0;
}

int snd_pcm_open(snd_pcm_t **pcm, const char *name, snd_pcm_stream_t stream, int mode)
{
    if (!fake_card || strcmp(name, "default") || stream != SND_PCM_STREAM_PLAYBACK || mode != SND_PCM_NONBLOCK || card.open) return -ENODEV;
    memset(&card, 0, sizeof card);
    card.open = true;
    card.state = SND_PCM_STATE_PREPARED;
    ++fake_opened;
    *pcm = (snd_pcm_t *)&card;
    return 0;
}
int snd_pcm_close(snd_pcm_t *pcm) { (void)pcm; card.open = false; ++fake_closed; return 0; }
int snd_pcm_start(snd_pcm_t *pcm) { (void)pcm; card.state = SND_PCM_STATE_RUNNING; card.since = now_us(); return 0; }
snd_pcm_state_t snd_pcm_state(snd_pcm_t *pcm) { (void)pcm; waiting(); return card.state; }
int snd_pcm_recover(snd_pcm_t *pcm, int error, int silent) { (void)pcm, (void)error, (void)silent; card.state = SND_PCM_STATE_PREPARED; card.written = 0; return 0; }
int snd_pcm_delay(snd_pcm_t *pcm, snd_pcm_sframes_t *frames) { (void)pcm; *frames = waiting(); return card.state == SND_PCM_STATE_XRUN ? -EPIPE : 0; }
snd_pcm_sframes_t snd_pcm_avail_update(snd_pcm_t *pcm)
{
    (void)pcm;
    if (!fake_card) return -ENODEV;
    long left = waiting();
    return card.state == SND_PCM_STATE_XRUN ? -EPIPE : ROOM - left;
}
snd_pcm_sframes_t snd_pcm_writei(snd_pcm_t *pcm, const void *data, snd_pcm_uframes_t frames)
{
    long left = waiting();
    if (card.state == SND_PCM_STATE_XRUN) return -EPIPE;
    if (left + (long)frames > ROOM) return -EAGAIN;
    if (fake_frames + (int)frames <= MOST) memcpy(fake_heard + 2 * fake_frames, data, frames * 4), fake_frames += (int)frames;
    card.written += (long)frames;
    if (card.state == SND_PCM_STATE_PREPARED && left + (long)frames >= card.threshold) snd_pcm_start(pcm);
    return (snd_pcm_sframes_t)frames;
}

size_t snd_pcm_hw_params_sizeof(void) { return 64; }
size_t snd_pcm_sw_params_sizeof(void) { return 64; }
int snd_pcm_hw_params_any(snd_pcm_t *p, snd_pcm_hw_params_t *h) { (void)p, (void)h; return 0; }
int snd_pcm_hw_params_set_access(snd_pcm_t *p, snd_pcm_hw_params_t *h, snd_pcm_access_t a) { (void)p, (void)h; return a == SND_PCM_ACCESS_RW_INTERLEAVED ? 0 : -EINVAL; }
int snd_pcm_hw_params_set_format(snd_pcm_t *p, snd_pcm_hw_params_t *h, snd_pcm_format_t f) { (void)p, (void)h; return f == SND_PCM_FORMAT_S16_LE ? 0 : -EINVAL; }
int snd_pcm_hw_params_set_channels(snd_pcm_t *p, snd_pcm_hw_params_t *h, unsigned n) { (void)p, (void)h; return n == 2 ? 0 : -EINVAL; }
int snd_pcm_hw_params_set_rate_near(snd_pcm_t *p, snd_pcm_hw_params_t *h, unsigned *r, int *d) { (void)p, (void)h, (void)d; *r = 48000; return 0; }
int snd_pcm_hw_params_set_period_size_near(snd_pcm_t *p, snd_pcm_hw_params_t *h, snd_pcm_uframes_t *n, int *d) { (void)p, (void)h, (void)d; *n = 960; return 0; }
int snd_pcm_hw_params_set_buffer_size_near(snd_pcm_t *p, snd_pcm_hw_params_t *h, snd_pcm_uframes_t *n) { (void)p, (void)h; *n = ROOM; return 0; }
int snd_pcm_hw_params(snd_pcm_t *p, snd_pcm_hw_params_t *h) { (void)p, (void)h; return 0; }
int snd_pcm_sw_params_current(snd_pcm_t *p, snd_pcm_sw_params_t *s) { (void)p, (void)s; return 0; }
int snd_pcm_sw_params_set_start_threshold(snd_pcm_t *p, snd_pcm_sw_params_t *s, snd_pcm_uframes_t n) { (void)p, (void)s; card.threshold = (long)n; return 0; }
int snd_pcm_sw_params(snd_pcm_t *p, snd_pcm_sw_params_t *s) { (void)p, (void)s; return 0; }
