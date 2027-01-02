// The screens fill a ring, and one thread empties it into ALSA. So nothing that the
// device does can hold up a key, and a busy screen leaves no gaps.
#define _GNU_SOURCE
#include "sound.h"
#include <alsa/asoundlib.h>
#include <pthread.h>
#include <string.h>
#include <time.h>

enum {
    PERIOD = SOUND_RATE / 25,             // Two of the mixer's
    BUFFER_US = 160000,
    AGAIN_MS = 1000, STUCK_MS = 1000
};
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t turn = PTHREAD_COND_INITIALIZER;
// All of this belongs to the lock. Counts go on for ever, and the place is what's left.
static int16_t ring[2 * SOUND_ROOM];
static int64_t put, taken;
static int64_t late;                      // Of those taken, how many the device still has
static bool wanted, hold, works, running;
static unsigned drops;

static void wait_ms(int ms)
{
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_nsec += ms % 1000 * 1000000L;
    until.tv_sec += ms / 1000 + until.tv_nsec / 1000000000;
    until.tv_nsec %= 1000000000;
    pthread_cond_timedwait(&turn, &lock, &until);
}

static snd_pcm_t *device(void)
{
    snd_pcm_t *pcm;
    if (snd_pcm_open(&pcm, "default", SND_PCM_STREAM_PLAYBACK, 0) < 0) return NULL;
    if (!snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, SOUND_RATE, 1, BUFFER_US)) return pcm;
    snd_pcm_close(pcm);
    return NULL;
}

static void *work(void *unused)
{
    snd_pcm_t *pcm = NULL;
    unsigned seen = 0;
    pthread_mutex_lock(&lock);
    for (;;) {
        // Paused, over, or somewhere else in the file. What the device has isn't wanted now.
        if (pcm && (hold || !wanted || seen != drops)) {
            if (seen == drops) taken -= late;
            late = 0;
            pthread_mutex_unlock(&lock);
            snd_pcm_drop(pcm);
            snd_pcm_close(pcm);           // The codec's clock only stops without anybody
            pcm = NULL;
            pthread_mutex_lock(&lock);
            continue;
        }
        if (!wanted) break;
        seen = drops;
        int64_t n = put - taken;
        if (hold || !n) {
            snd_pcm_sframes_t left = 0;
            if (pcm && !hold && (snd_pcm_delay(pcm, &left) < 0 || left < 0)) left = 0;
            late = left;
            if (!left) pthread_cond_wait(&turn, &lock);
            else wait_ms(20);
            continue;
        }
        if (!pcm) {
            pthread_mutex_unlock(&lock);
            pcm = device();
            pthread_mutex_lock(&lock);
            works = pcm;
            if (!pcm) wait_ms(AGAIN_MS);
            continue;
        }
        int16_t part[2 * PERIOD];
        int from = (int)(taken % SOUND_ROOM);
        if (n > PERIOD) n = PERIOD;
        if (n > SOUND_ROOM - from) n = SOUND_ROOM - from;
        memcpy(part, ring + 2 * from, (size_t)n * 4);
        pthread_mutex_unlock(&lock);
        int ready = snd_pcm_wait(pcm, STUCK_MS);
        snd_pcm_sframes_t done = ready > 0 ? snd_pcm_writei(pcm, part, (snd_pcm_uframes_t)n) : ready ? ready : -EIO, left = 0;
        if (done < 0) done = snd_pcm_recover(pcm, (int)done, 1) < 0 || !ready ? -1 : 0;
        if (done >= 0 && (snd_pcm_delay(pcm, &left) < 0 || left < 0)) left = 0;
        if (done < 0) {
            snd_pcm_close(pcm);
            pcm = NULL;
        }
        pthread_mutex_lock(&lock);
        works = done >= 0;
        if (seen != drops || done < 0) continue;
        taken += done;
        late = left;
    }
    running = false;
    pthread_mutex_unlock(&lock);
    return unused;
}

bool sound_open(void)
{
    pthread_t thread;
    pthread_mutex_lock(&lock);
    if (!wanted) {
        put = taken = late = 0;
        ++drops;
        hold = false;
        works = true;
        wanted = running || !pthread_create(&thread, NULL, work, NULL);
        if (wanted && !running) pthread_detach(thread);
        running = wanted;
    }
    bool good = wanted;
    pthread_cond_broadcast(&turn);
    pthread_mutex_unlock(&lock);
    return good;
}

void sound_close(void)
{
    pthread_mutex_lock(&lock);
    wanted = false;
    ++drops;
    pthread_cond_broadcast(&turn);
    pthread_mutex_unlock(&lock);
}

int sound_room(void)
{
    pthread_mutex_lock(&lock);
    // What the device has may be wanted once more after a pause.
    int room = (int)(SOUND_ROOM - (put - taken) - late);
    pthread_mutex_unlock(&lock);
    return room > 0 ? room : 0;
}

void sound_put(const int16_t *samples, int count)
{
    pthread_mutex_lock(&lock);
    for (int done = 0; done < count;) {
        int to = (int)((put + done) % SOUND_ROOM), n = count - done < SOUND_ROOM - to ? count - done : SOUND_ROOM - to;
        memcpy(ring + 2 * to, samples + 2 * done, (size_t)n * 4);
        done += n;
    }
    put += count;
    pthread_cond_broadcast(&turn);
    pthread_mutex_unlock(&lock);
}

void sound_hold(bool on)
{
    pthread_mutex_lock(&lock);
    hold = on;
    pthread_cond_broadcast(&turn);
    pthread_mutex_unlock(&lock);
}

void sound_drop(void)
{
    pthread_mutex_lock(&lock);
    put = taken = late = 0;
    ++drops;
    pthread_cond_broadcast(&turn);
    pthread_mutex_unlock(&lock);
}

int64_t sound_heard(void)
{
    pthread_mutex_lock(&lock);
    int64_t heard = taken - late;
    pthread_mutex_unlock(&lock);
    return heard > 0 ? heard : 0;
}

bool sound_works(void)
{
    pthread_mutex_lock(&lock);
    bool fine = works;
    pthread_mutex_unlock(&lock);
    return fine;
}
