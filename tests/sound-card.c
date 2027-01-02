// A sound card for tests/platform-alert.py, in place of ALSA. It plays at the speed
// of the clock, keeps what was heard and can be missing, slow, dead or stuck.
#include <alsa/asoundlib.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

enum { ROOM = 9600, MOST = 48000 * 20 };
enum { CARD_FINE, CARD_BUSY, CARD_DEAD, CARD_STUCK, CARD_SLOW };
int card_state, card_opened, card_dry;  // Dry: the next look finds it ran out of samples.
int64_t card_first_at, card_quiet_at;   // When the last sound began and when it stopped, in ms
int card_heard;                         // Samples, of every sound since the start
int16_t card_samples[MOST];

static struct { bool open; snd_pcm_state_t state; int64_t written, played, began; int16_t ring[ROOM]; } card;

static int64_t clock_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void play_on(void)
{
    if (card.state != SND_PCM_STATE_RUNNING || card_state == CARD_STUCK) return;
    int64_t to = (clock_ms() - card.began) * 48;
    for (; card.played < to && card.played < card.written; ++card.played)
        if (card_heard < MOST) card_samples[card_heard++] = card.ring[card.played % ROOM];
    if (card.played < to || card_dry) card.state = SND_PCM_STATE_XRUN;
    card_dry = 0;
}

int snd_pcm_open(snd_pcm_t **pcm, const char *name, snd_pcm_stream_t stream, int mode)
{
    ++card_opened;
    if (card_state == CARD_SLOW) nanosleep(&(struct timespec){.tv_sec = 1}, NULL);
    if (strcmp(name, "ring") || stream != SND_PCM_STREAM_PLAYBACK || mode != SND_PCM_NONBLOCK || card.open) return -EINVAL;
    if (card_state == CARD_BUSY) return -EBUSY;
    memset(&card, 0, sizeof card);
    card.open = true;
    *pcm = (snd_pcm_t *)&card;
    return 0;
}

int snd_pcm_set_params(snd_pcm_t *pcm, snd_pcm_format_t format, snd_pcm_access_t access, unsigned channels,
                       unsigned rate, int resample, unsigned latency)
{
    (void)pcm, (void)resample;
    card.state = SND_PCM_STATE_PREPARED;
    return format == SND_PCM_FORMAT_S16_LE && access == SND_PCM_ACCESS_RW_INTERLEAVED && channels == 1 &&
           rate == 48000 && latency == 200000 ? 0 : -EINVAL;
}

int snd_pcm_get_params(snd_pcm_t *pcm, snd_pcm_uframes_t *room, snd_pcm_uframes_t *period)
{
    (void)pcm;
    *room = ROOM;
    *period = ROOM / 4;
    return 0;
}

snd_pcm_sframes_t snd_pcm_avail(snd_pcm_t *pcm)
{
    (void)pcm;
    if (card_state == CARD_DEAD) return -ENODEV;
    play_on();
    return card.state == SND_PCM_STATE_XRUN ? -EPIPE : ROOM - (card.written - card.played);
}

int snd_pcm_prepare(snd_pcm_t *pcm)
{
    (void)pcm;
    card.state = SND_PCM_STATE_PREPARED;
    card.written = card.played = 0;
    return card_state == CARD_DEAD ? -ENODEV : 0;
}

int snd_pcm_start(snd_pcm_t *pcm)
{
    (void)pcm;
    if (card.state != SND_PCM_STATE_PREPARED || !card.written) return -EBADFD;
    card.state = SND_PCM_STATE_RUNNING;
    card.began = card_first_at = clock_ms();
    return 0;
}

snd_pcm_sframes_t snd_pcm_writei(snd_pcm_t *pcm, const void *samples, snd_pcm_uframes_t n)
{
    if (card_state == CARD_DEAD) return -ENODEV;
    if (card.written - card.played + (int64_t)n > ROOM) return -EINVAL; // It was told how much fits.
    for (snd_pcm_uframes_t i = 0; i < n; ++i) card.ring[card.written++ % ROOM] = ((const int16_t *)samples)[i];
    if (card.state == SND_PCM_STATE_PREPARED && card.written == ROOM) snd_pcm_start(pcm);
    return (snd_pcm_sframes_t)n;
}

snd_pcm_state_t snd_pcm_state(snd_pcm_t *pcm) { (void)pcm; return card.state; }

int snd_pcm_drop(snd_pcm_t *pcm)
{
    (void)pcm;
    play_on();
    card.state = SND_PCM_STATE_SETUP;
    return 0;
}

int snd_pcm_close(snd_pcm_t *pcm)
{
    (void)pcm;
    card.open = false;
    card_quiet_at = clock_ms();
    return card.state == SND_PCM_STATE_RUNNING ? -EINVAL : 0;
}

int card_open(void) { return card.open; }
