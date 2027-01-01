// What makes a noise or a light: ringing, vibration, the torch, and waking the
// phone for an alarm. ALSA plays. The rest is asked of the system service, which
// may be missing. Then the phone is silent or dark, and nothing waits for it.
//
// The screens only write down what they want. One thread makes it so. It alone
// touches ALSA and its bus connection, so neither can ever hold up a key.
#define _GNU_SOURCE
#include "platform.h"
#include "settings.h"
#include "tones.h"
#include <alsa/asoundlib.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <sys/eventfd.h>
#include <systemd/sd-bus.h>
#include <time.h>
#include <unistd.h>

#define DBUS "org.freedesktop.DBus"
#define DEVICE "org.openflip.Device1"

enum {
    RATE = 48000, CHUNK = RATE / 20,   // Frames
    BUFFER = 200,                      // ms of sound that may wait in the device.
    FEED = 50,                         // ms between looks at it.
    RISE = 3000,                       // ms until a ring has its full volume.
    ROUTE_WAIT = 300,                  // ms for the service to switch the speaker on.
    STUCK = 1000,                      // ms without progress. The device is dead.
    AGAIN = 2000, RECONNECT = 5000     // ms until the next try.
};
static const int64_t NEVER = INT64_MAX;

// One round of vibration. It's asked for again at its end, so that it doesn't go
// on for long if the shell dies.
static const struct { unsigned on, off, times; } buzzes[] = {
    [ALERT_MESSAGE] = {150, 100, 2}, [ALERT_TIMER] = {300, 300, 15},
    [ALERT_ALARM] = {600, 400, 10}, [ALERT_RING] = {800, 1200, 5},
    [ALERT_WAITING] = {200, 1800, 5}
};

struct sound {
    enum alert alert;
    enum tone_kind kind;
    int tone, volume;
    bool loud, buzz;
};

// --- The screens' side ---

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct wanted {
    unsigned turn;          // Counts alerts, so that the same one starts again.
    struct sound sound;
    int torch;              // -1 until somebody asks
    int64_t wake;           // Seconds since 1970, or -1
} wanted = {.torch = -1, .wake = -1};
static int bell = -1;       // Wakes the thread

static void *work(void *unused);

static void ring_bell(void)
{
    static bool running;
    if (bell < 0) bell = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    pthread_t thread;
    if (!running && bell >= 0 && !pthread_create(&thread, NULL, work, NULL)) {
        pthread_detach(thread);
        running = true;
    }
    eventfd_write(bell, 1);
}

static struct sound choose(enum alert alert)
{
    struct sound s = {.alert = alert, .kind = TONE_ALARM, .tone = setting(SET_alarm_tone)};
    bool always = alert == ALERT_ALARM || alert == ALERT_TIMER;
    s.volume = setting(always ? SET_alarm_volume : SET_ring_volume);
    if (alert == ALERT_RING) s.kind = TONE_RING, s.tone = setting(SET_ring_tone);
    if (alert == ALERT_MESSAGE) s.kind = TONE_MESSAGE, s.tone = setting(SET_message_tone);
    int profile = setting(SET_profile); // 0 sound, 1 vibrate, 2 silent
    s.loud = (always || profile == 0) && s.volume > 0;
    s.buzz = profile == 1 || ((always || profile == 0) && setting(SET_vibrate));
    if (alert == ALERT_WAITING) s.loud = false, s.buzz = profile != 2;
    return s;
}

void alert_play(enum alert alert)
{
    struct sound sound = choose(alert);
    pthread_mutex_lock(&lock);
    bool mine = alert >= wanted.sound.alert;
    if (mine) wanted.sound = sound, ++wanted.turn;
    pthread_mutex_unlock(&lock);
    if (mine) ring_bell();
}

void alert_stop(void)
{
    pthread_mutex_lock(&lock);
    bool any = wanted.sound.alert;
    if (any) wanted.sound = (struct sound){0}, ++wanted.turn;
    pthread_mutex_unlock(&lock);
    if (any) ring_bell();
}

void torch_set(bool on)
{
    pthread_mutex_lock(&lock);
    wanted.torch = on;
    pthread_mutex_unlock(&lock);
    ring_bell();
}

void wake_at(int64_t wall_ms)
{
    pthread_mutex_lock(&lock);
    wanted.wake = wall_ms / 1000; // Rather a moment early
    pthread_mutex_unlock(&lock);
    ring_bell();
}

// --- The thread's side ---

static struct {
    int64_t now;
    sd_bus *bus;
    int64_t reconnect_at;
    int torch;                  // What the service was told last.
    int64_t wake;

    unsigned turn;
    struct sound sound;         // .alert is 0 when it's over.
    snd_pcm_t *pcm;
    snd_pcm_uframes_t room;     // Of the whole buffer
    int64_t position, frames;   // Written, and where a message ends
    int64_t moved_at;
    bool routed, buzzed;        // The speaker and a round of vibration were asked for.
    int64_t open_at, buzz_at;   // When to try the device, and when that round ends.
    sd_bus_slot *routing, *holding;
    int awake;                  // Keeps the phone from standby while it's open.
} t = {.torch = -1, .wake = -1, .awake = -1};

static int64_t monotonic(void)
{
    struct timespec s;
    clock_gettime(CLOCK_MONOTONIC, &s);
    return (int64_t)s.tv_sec * 1000 + s.tv_nsec / 1000000;
}

// Goes to the service if it's there and never starts one. Without a reply
// function nobody waits for the outcome.
static int tell(sd_bus_slot **slot, sd_bus_message_handler_t reply, const char *member, const char *types, ...)
{
    sd_bus_message *m = NULL;
    if (!t.bus) return -ENOTCONN;
    int r = sd_bus_message_new_method_call(t.bus, &m, DEVICE, "/org/openflip/Device1", DEVICE, member);
    va_list values;
    va_start(values, types);
    if (r >= 0) r = sd_bus_message_appendv(m, types, values);
    va_end(values);
    if (r >= 0) r = sd_bus_message_set_auto_start(m, false);
    if (r >= 0) r = reply ? sd_bus_call_async(t.bus, slot, m, reply, NULL, 0) : sd_bus_send(t.bus, m, NULL);
    sd_bus_message_unref(m);
    return r;
}

static int held(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    int fd;
    t.holding = sd_bus_slot_unref(t.holding);
    // The message closes its own copy.
    if (!sd_bus_message_is_method_error(m, NULL) && sd_bus_message_read(m, "h", &fd) > 0)
        t.awake = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    return 0;
}

static void hold(bool on)
{
    t.holding = sd_bus_slot_unref(t.holding);
    if (t.awake >= 0) close(t.awake);
    t.awake = -1;
    if (on) tell(&t.holding, held, "Inhibit", "s", "alert");
}

// The device may not open before the speaker is on. Whatever the answer is, try.
static int routed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)m, (void)data, (void)error;
    t.routing = sd_bus_slot_unref(t.routing);
    t.open_at = t.now;
    return 0;
}

static void route(bool on)
{
    t.routing = sd_bus_slot_unref(t.routing);
    t.routed = on;
    // Everybody has to hear it, even with a headset in. Off lets the device choose.
    if (!on) tell(NULL, NULL, "AudioRoute", "s", "off");
    else t.open_at = t.now + (tell(&t.routing, routed, "AudioRoute", "s", "speaker") < 0 ? 0 : ROUTE_WAIT);
}

static void vibrate(unsigned on, unsigned off, unsigned times) { tell(NULL, NULL, "Vibrate", "uuu", on, off, times); }

// --- Playing ---

static void close_device(void)
{
    if (!t.pcm) return;
    snd_pcm_drop(t.pcm); // At once, with what is still waiting in it.
    snd_pcm_close(t.pcm);
    t.pcm = NULL;
}

static bool open_device(void)
{
    snd_pcm_uframes_t period;
    if (snd_pcm_open(&t.pcm, "ring", SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK) < 0) {
        t.pcm = NULL;
        return false;
    }
    t.position = 0;
    t.moved_at = t.now;
    return !snd_pcm_set_params(t.pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 1, RATE, 1, BUFFER*1000) &&
           !snd_pcm_get_params(t.pcm, &t.room, &period);
}

static void render(int16_t *out, int frames)
{
    tone_render(t.sound.kind, t.sound.tone, out, frames, RATE, t.position);
    for (int i = 0; i < frames; ++i) {
        // A ring starts at a quarter of its volume, so that it doesn't startle.
        int64_t age = (t.position + i) * 1000 / RATE;
        float gain = (float)t.sound.volume / 100;
        if (t.sound.alert == ALERT_RING && age < RISE) gain *= .25f + .75f * (float)age / RISE;
        out[i] = (int16_t)((float)out[i] * gain);
    }
}

// Fills the device. False if it doesn't work.
static bool feed(void)
{
    snd_pcm_sframes_t room = snd_pcm_avail(t.pcm);
    bool all = t.position == t.frames;
    if (all && (room == -EPIPE || room >= (snd_pcm_sframes_t)t.room)) { // Played to the end
        close_device();
        t.sound.loud = false;
        return true;
    }
    // It ran dry, since this thread was held up. Go on from here.
    if (room == -EPIPE && !snd_pcm_prepare(t.pcm)) room = snd_pcm_avail(t.pcm);
    if (room < 0) return false;
    if (room > 0) t.moved_at = t.now;
    else if (t.now - t.moved_at > STUCK) return false;
    while (room > 0 && t.position < t.frames) {
        int16_t samples[CHUNK];
        int n = room < CHUNK ? (int)room : CHUNK;
        if (t.frames - t.position < n) n = (int)(t.frames - t.position);
        render(samples, n);
        snd_pcm_sframes_t written = snd_pcm_writei(t.pcm, samples, (snd_pcm_uframes_t)n);
        if (written == -EAGAIN) break;
        if (written <= 0) return false;
        t.position += written;
        room -= written;
    }
    return snd_pcm_state(t.pcm) != SND_PCM_STATE_PREPARED || snd_pcm_start(t.pcm) >= 0;
}

static void begin(const struct sound *sound)
{
    bool busy = sound->loud || sound->buzz;
    close_device();
    if (t.sound.buzz) vibrate(0, 0, 0);
    if (t.routed != sound->loud) route(sound->loud);
    else if (!t.routing) t.open_at = t.now;
    if (busy != (t.awake >= 0 || t.holding)) hold(busy);
    t.sound = busy ? *sound : (struct sound){0};
    t.frames = sound->alert == ALERT_MESSAGE ? (int64_t)tone_ms(sound->kind, sound->tone) * RATE / 1000 : NEVER;
    t.buzz_at = t.now;
    t.buzzed = false;
}

// Does what is due and returns when to come back.
static int64_t play(void)
{
    bool once = t.sound.alert == ALERT_MESSAGE;
    if (t.sound.loud && (t.pcm || t.now >= t.open_at) && !((t.pcm || open_device()) && feed())) {
        // Missing, busy or dead. A message isn't worth another try.
        close_device();
        t.open_at = t.now + AGAIN;
        t.sound.loud = !once;
    }
    if (t.sound.buzz && t.now >= t.buzz_at) {
        unsigned on = buzzes[t.sound.alert].on, off = buzzes[t.sound.alert].off, times = buzzes[t.sound.alert].times;
        if (once && t.buzzed) t.sound.buzz = false;
        else vibrate(on, off, times);
        t.buzz_at = t.now + (on + off) * times;
        t.buzzed = true;
    }
    if (t.sound.alert && !t.sound.loud && !t.sound.buzz) begin(&(struct sound){0}); // A message is over.
    int64_t next = !t.sound.loud ? NEVER : t.pcm ? t.now + FEED : t.open_at;
    return t.sound.buzz && t.buzz_at < next ? t.buzz_at : next;
}

// --- The bus ---

static void disconnect(void)
{
    t.routing = sd_bus_slot_unref(t.routing);
    t.holding = sd_bus_slot_unref(t.holding);
    t.bus = sd_bus_close_unref(t.bus);
    t.reconnect_at = t.now + RECONNECT;
}

// A service that has just started knows nothing yet.
static int started(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *owner;
    if (sd_bus_message_skip(m, "ss") < 0 || sd_bus_message_read(m, "s", &owner) <= 0 || !*owner) return 0;
    t.torch = -1;
    t.wake = -1;
    if (t.sound.loud) route(true);
    if (t.sound.buzz) t.buzz_at = t.now;
    if (t.sound.alert) hold(true);
    return 0;
}

static void talk(void)
{
    static const char match[] = "type='signal',sender='" DBUS "',path='/org/freedesktop/DBus',interface='" DBUS
                                "',member='NameOwnerChanged',arg0='" DEVICE "'";
    if (!t.bus && t.now < t.reconnect_at) return;
    if (!t.bus) {
        t.torch = -1;
        t.wake = -1;
        if (sd_bus_open_system(&t.bus) < 0 || sd_bus_set_method_call_timeout(t.bus, 2000000) < 0 ||
            sd_bus_add_match_async(t.bus, NULL, match, started, NULL, NULL) < 0) {
            disconnect();
            return;
        }
    }
    int r;
    while ((r = sd_bus_process(t.bus, NULL)) > 0) {}
    if (r < 0 && r != -EINTR) disconnect();
}

static void rest(int64_t next)
{
    struct pollfd fds[] = {{.fd = bell, .events = POLLIN}, {.fd = -1}};
    uint64_t until = UINT64_MAX;
    if (t.bus && sd_bus_get_timeout(t.bus, &until) >= 0) {
        fds[1].fd = sd_bus_get_fd(t.bus);
        fds[1].events = (short)sd_bus_get_events(t.bus);
    }
    if (until != UINT64_MAX && (int64_t)(until / 1000) < next) next = (int64_t)(until / 1000) + 1;
    if (!t.bus && t.reconnect_at < next) next = t.reconnect_at;
    int64_t left = next - monotonic();
    poll(fds, 2, next == NEVER ? -1 : left < 0 ? 0 : left < INT_MAX ? (int)left : INT_MAX);
}

static void *work(void *unused)
{
    for (;;) {
        eventfd_t rings;
        eventfd_read(bell, &rings);
        pthread_mutex_lock(&lock);
        struct wanted w = wanted;
        pthread_mutex_unlock(&lock);
        t.now = monotonic();
        talk();
        if (w.turn != t.turn) begin(&w.sound);
        t.turn = w.turn;
        if (t.bus && w.torch != t.torch) tell(NULL, NULL, "Torch", "b", w.torch);
        if (t.bus && w.wake != t.wake) tell(NULL, NULL, "WakeAt", "t", (uint64_t)w.wake);
        if (t.bus) t.torch = w.torch, t.wake = w.wake;
        rest(play());
    }
    return unused;
}
