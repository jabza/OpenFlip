/* Sound: which output plays, how loud, and the voice path of a call.
 *
 * Programs play to the ALSA devices "default", "ring" and "call" (/etc/asound.conf),
 * which mix in software and pass through three volume controls that this file
 * owns. A call of the phone network never passes through the processor: the DSP
 * connects the modem with the codec while both voice PCMs are open, so they are
 * opened and held. A call over the internet plays to "call".
 *
 * The codec's three outputs: RX1 feeds the earpiece, RX1 and RX2 the
 * headphones, RX3 the loudspeaker. apply() is the only place that changes them. */
#define _GNU_SOURCE
#include "internal.h"
#include "client.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

enum { NONE = -1 };

/* ---- Limits. A wrong number here can hurt an ear or a loudspeaker. ----
 *
 * "RXn Digital Volume" goes from 0 to 124 in steps of 1 dB, 84 is 0 dB. Above
 * 84 a full-scale sound clips, and the amplifiers behind it have a fixed gain.
 * The kernel refuses more than 84 on this phone (patch 0215). Running every
 * output at 84 or less is also what was found good on a real Nokia 2720 Flip
 * by the Bananarchy project. These numbers stay below that on purpose:
 *
 * - Loudspeaker: media and rings leave the mixer at -6 dB at most, but left
 *   and right are added together for the one speaker (+6 dB). 80 keeps 4 dB.
 * - Headphones: -6 dB from the mixer and -6 dB here. With an output of about
 *   1 V at full scale that is 0.25 V for the loudest possible tone, and some
 *   0.1 V for music. EN 50332-2 allows a player 0.15 V.
 * - Earpiece: lies on the ear. 70 for media, on top of the -6 dB. A call may
 *   use 84: the network's own level is far below full scale.
 *
 * Nobody has measured this phone yet. Raise a number only after that. */
enum { RX_MAX = 84, CALL_STEPS = 100 };
static const struct gain { int media, call_low, call_high; } gains[] = {
    [DEVICE_SPEAKER]  = {80, 54, 84},
    [DEVICE_EARPIECE] = {70, 54, 84},
    [DEVICE_HEADSET]  = {78, 48, 80},
};
/* The three software volumes: 0 is silent, 1..255 is -40..-6 dB. "call" is silent
 * unless there is one over the internet. Under a call media is silent. A ring (a second caller, an alarm) stays audible: -20 dB
 * from the loudspeaker, -30 dB when the output is at the ear. */
enum { SOFT_MAX = 255, RING_IN_CALL = 150, RING_AT_EAR = 75 };
/* 84 is 0 dB here too, and "ADCn Volume" 8 is the upper limit of the codec's
 * microphone amplifier. Changing these only makes the phone louder to others. */
enum { MIC_ON = 88, MIC_GAIN = 8 };

#define MEDIA_CONTROL "Media Playback Volume"
#define RING_CONTROL "Ring Playback Volume"
#define CALL_CONTROL "Call Playback Volume"

static struct {
    bool card;
    bool plugged, headset_mic;
    int chosen;                     /* output picked for media, or NONE for automatic */
    int call;                       /* route of the call, or NONE */
    bool chat;                      /* it goes over the internet */
    int volume[DEVICE_STREAMS];     /* percent */
    bool muted;
    int path;                       /* what the codec is set to: route * 2 + in a call, or NONE */
    int voice;                      /* what the voice PCMs are open for: 0 codec, 1 Bluetooth, or NONE */
} audio = {.chosen = NONE, .call = NONE, .path = NONE, .voice = NONE};

static const char *const routes[] = {"speaker", "earpiece", "headset", "bluetooth"};
static const char *const streams[] = {"media", "ring", "call"};
static const int usual[] = {60, 80, 70};

/* ---- The card. tests/audio-route.c puts its own in place of this part. ---- */

static int card_watch(struct device *d);                                /* finds it now or later */
static int control(const char *name, const char *item, int value);      /* writes a mixer control */
static bool jack(const char *name);
static int voice_open(void);
static void voice_close(void);
static bool sco_linked(void);
static void drain(void);
/* and what it calls: */
static void card_found(struct device *d);
static void card_changed(struct device *d);     /* a jack moved */
static void card_lost(struct device *d);

#ifndef AUDIO_NO_ALSA
#include <alsa/asoundlib.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#define CARD "msm8916"

static snd_ctl_t *ctl;
static snd_pcm_t *voice[2];
static int card_index;
static sd_event_source *ctl_source, *dev_source, *snd_source, *retry_timer;

/* Writes one number or the named item to every channel of a control. */
static int control(const char *name, const char *item, int value)
{
    snd_ctl_elem_info_t *info;
    snd_ctl_elem_value_t *elem;
    snd_ctl_elem_info_alloca(&info);
    snd_ctl_elem_value_alloca(&elem);
    snd_ctl_elem_info_set_interface(info, SND_CTL_ELEM_IFACE_MIXER);
    snd_ctl_elem_info_set_name(info, name);
    int rc = ctl ? snd_ctl_elem_info(ctl, info) : -ENODEV;
    unsigned channels = rc < 0 ? 0 : snd_ctl_elem_info_get_count(info);
    snd_ctl_elem_value_set_numid(elem, rc < 0 ? 0 : snd_ctl_elem_info_get_numid(info));
    if (rc >= 0 && item) {
        unsigned items = snd_ctl_elem_info_get_type(info) == SND_CTL_ELEM_TYPE_ENUMERATED
                         ? snd_ctl_elem_info_get_items(info) : 0;
        for (rc = -EINVAL, value = 0; (unsigned)value < items; value++) {
            snd_ctl_elem_info_set_item(info, (unsigned)value);
            if (snd_ctl_elem_info(ctl, info) < 0) break;
            if (!strcmp(snd_ctl_elem_info_get_item_name(info), item)) { rc = 0; break; }
        }
    }
    if (rc >= 0) {
        for (unsigned i = 0; i < channels && i < 128; i++) {
            if (item) snd_ctl_elem_value_set_enumerated(elem, i, (unsigned)value);
            else snd_ctl_elem_value_set_integer(elem, i, value); /* a boolean is stored the same way */
        }
        rc = snd_ctl_elem_write(ctl, elem);
    }
    if (rc < 0) note("audio: %s: %s", name, snd_strerror(rc));
    return rc < 0 ? rc : 0;
}

static bool jack(const char *name)
{
    snd_ctl_elem_value_t *elem;
    snd_ctl_elem_value_alloca(&elem);
    snd_ctl_elem_value_set_interface(elem, SND_CTL_ELEM_IFACE_CARD);
    snd_ctl_elem_value_set_name(elem, name);
    return ctl && snd_ctl_elem_read(ctl, elem) >= 0 && snd_ctl_elem_value_get_boolean(elem, 0);
}

/* A volume control for alsa-lib's softvol, exactly as softvol itself would
 * make it, or it writes its own scale over ours. Locked, so that only this
 * service changes it: the browser plays as another user but can open the card. */
static int volume_control(const char *name)
{
    enum { LOW = -4000, HIGH = -600 }; /* hundredths of a decibel, as in asound.conf */
    const unsigned scale[] = {SND_CTL_TLVT_DB_SCALE, 2 * sizeof(int), (unsigned)LOW, (HIGH - LOW) / SOFT_MAX};
    snd_ctl_elem_info_t *info;
    snd_ctl_elem_id_t *id;
    snd_ctl_elem_info_alloca(&info);
    snd_ctl_elem_id_alloca(&id);
    snd_ctl_elem_id_set_interface(id, SND_CTL_ELEM_IFACE_MIXER);
    snd_ctl_elem_id_set_name(id, name);
    snd_ctl_elem_info_set_id(info, id);
    int rc = snd_ctl_elem_info(ctl, info);
    if (rc >= 0 && (snd_ctl_elem_info_get_type(info) != SND_CTL_ELEM_TYPE_INTEGER ||
                    snd_ctl_elem_info_get_count(info) != 2 || snd_ctl_elem_info_get_max(info) != SOFT_MAX)) {
        snd_ctl_elem_remove(ctl, id);
        rc = -ENOENT;
    }
    if (rc < 0) {
        snd_ctl_elem_info_clear(info);
        snd_ctl_elem_info_set_id(info, id);
        rc = snd_ctl_add_integer_elem_set(ctl, info, 1, 2, 0, SOFT_MAX, 0); /* locks it as well */
        if (rc >= 0) rc = snd_ctl_elem_tlv_write(ctl, id, scale);
    } else rc = snd_ctl_elem_lock(ctl, id);
    if (rc < 0) note("audio: %s: %s", name, snd_strerror(rc));
    return rc;
}

static void voice_close(void)
{
    for (int i = 0; i < 2; i++) {
        if (voice[i]) snd_pcm_close(voice[i]);
        voice[i] = NULL;
    }
}

/* The DSP starts the call's sound when both directions are open and prepared.
 * Nothing is ever read or written here. The format is the DSP's own. */
static int voice_open(void)
{
    snd_pcm_info_t *info;
    snd_pcm_info_alloca(&info);
    int device = -1, rc;
    while ((rc = snd_ctl_pcm_next_device(ctl, &device)) >= 0 && device >= 0) {
        snd_pcm_info_set_device(info, (unsigned)device);
        snd_pcm_info_set_stream(info, SND_PCM_STREAM_PLAYBACK);
        if (snd_ctl_pcm_info(ctl, info) >= 0 && !strncmp(snd_pcm_info_get_id(info), "VoiceMMode1", 11)) break;
    }
    if (rc < 0 || device < 0) return -ENODEV;

    char name[32];
    snprintf(name, sizeof name, "hw:%d,%d", card_index, device);
    for (int i = 0; i < 2; i++) {
        snd_pcm_hw_params_t *params;
        snd_pcm_hw_params_alloca(&params);
        snd_pcm_uframes_t period = 1024, buffer = 4096;
        rc = snd_pcm_open(&voice[i], name, i ? SND_PCM_STREAM_CAPTURE : SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK);
        if (rc < 0) voice[i] = NULL;
        if (rc >= 0) rc = snd_pcm_hw_params_any(voice[i], params);
        if (rc >= 0) rc = snd_pcm_hw_params_set_access(voice[i], params, SND_PCM_ACCESS_RW_INTERLEAVED);
        if (rc >= 0) rc = snd_pcm_hw_params_set_format(voice[i], params, SND_PCM_FORMAT_S16_LE);
        if (rc >= 0) rc = snd_pcm_hw_params_set_channels(voice[i], params, 1);
        if (rc >= 0) rc = snd_pcm_hw_params_set_rate(voice[i], params, 8000, 0);
        if (rc >= 0) rc = snd_pcm_hw_params_set_period_size_near(voice[i], params, &period, NULL);
        if (rc >= 0) rc = snd_pcm_hw_params_set_buffer_size_near(voice[i], params, &buffer);
        if (rc >= 0) rc = snd_pcm_hw_params(voice[i], params); /* prepares it as well */
        if (rc < 0) {
            note("audio: voice %s: %s", i ? "capture" : "playback", snd_strerror(rc));
            voice_close();
            return rc;
        }
    }
    return 0;
}

/* Whether a Bluetooth headset holds a voice link now. Only then does the radio
 * take the DSP's samples. The program that answers a headset (the hands-free
 * gateway) makes that link, and OpenFlip has none yet. */
static bool sco_linked(void)
{
    struct { uint16_t device, count; struct { uint16_t handle; uint8_t peer[6], type, out; uint16_t state; uint32_t mode; } link[8]; }
        list = {.count = 8};
    _Static_assert(sizeof list == 4 + 8 * 16, "struct hci_conn_list_req");
    int fd = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, 1 /* BTPROTO_HCI */);
    bool linked = false;
    if (fd >= 0 && !ioctl(fd, _IOR('H', 212, int) /* HCIGETCONNLIST */, &list))
        for (int i = 0; i < list.count && i < 8; i++) /* SCO is 0, ESCO 2, and connected is 1 */
            linked |= (list.link[i].type == 0 || list.link[i].type == 2) && list.link[i].state == 1;
    if (fd >= 0) close(fd);
    return linked;
}

/* What dmix has mixed already still plays at its old loudness: the 160 ms of
 * its buffer and a period in the DSP. Short enough to just wait for it. */
static void drain(void) { usleep(180000); }

static void card_close(void)
{
    voice_close();
    ctl_source = sd_event_source_disable_unref(ctl_source);
    if (ctl) snd_ctl_close(ctl);
    ctl = NULL;
}

static int ctl_ready(sd_event_source *source, int fd, uint32_t events, void *data)
{
    (void)source; (void)fd;
    snd_ctl_event_t *event;
    snd_ctl_event_alloca(&event);
    bool moved = false;
    int rc;
    while ((rc = snd_ctl_read(ctl, event)) > 0)
        moved |= snd_ctl_event_get_type(event) == SND_CTL_EVENT_ELEM &&
                 snd_ctl_event_elem_get_interface(event) == SND_CTL_ELEM_IFACE_CARD;
    if ((rc < 0 && rc != -EAGAIN) || events & (EPOLLERR | EPOLLHUP)) {
        card_close();
        card_lost(data);
        radio_sound_lost();
    } else if (moved) card_changed(data);
    return 0;
}

static int card_retry(sd_event_source *source, uint64_t now, void *data);
static void card_try(struct device *d)
{
    if (ctl || (card_index = snd_card_get_index(CARD)) < 0) return;
    char name[16];
    struct pollfd peer;
    snprintf(name, sizeof name, "hw:%d", card_index);
    int rc = snd_ctl_open(&ctl, name, SND_CTL_NONBLOCK);
    if (rc < 0) ctl = NULL;
    if (rc >= 0) rc = volume_control(MEDIA_CONTROL);
    if (rc >= 0) rc = volume_control(RING_CONTROL);
    if (rc >= 0) rc = volume_control(CALL_CONTROL);
    if (rc >= 0) rc = snd_ctl_subscribe_events(ctl, 1);
    if (rc >= 0) rc = snd_ctl_poll_descriptors(ctl, &peer, 1) == 1 ? 0 : -EIO;
    if (rc >= 0) rc = sd_event_add_io(d->event, &ctl_source, peer.fd, EPOLLIN, ctl_ready, d);
    if (rc < 0) {
        note("audio: sound card: %s", snd_strerror(rc));
        card_close();
        /* Somebody else holds a volume control. It is free again when they end. */
        timer_arm(d, &retry_timer, 2000, card_retry);
    } else card_found(d);
}

static int card_retry(sd_event_source *source, uint64_t now, void *data)
{
    (void)source; (void)now;
    card_try(data);
    return 0;
}

/* The card appears when the modem's DSP answers, and goes when it stops. Its
 * control node comes after every PCM of the card, but just before its name. */
static int snd_changed(sd_event_source *source, const struct inotify_event *event, void *data)
{
    (void)source;
    if (event->len && !strncmp(event->name, "controlC", 8)) timer_arm(data, &retry_timer, 200, card_retry);
    return 0;
}

static void watch_snd(struct device *d)
{
    char path[256];
    snprintf(path, sizeof path, "%s/snd", d->dev);
    snd_source = sd_event_source_disable_unref(snd_source);
    if (sd_event_add_inotify(d->event, &snd_source, path, IN_CREATE | IN_ATTRIB, snd_changed, d) < 0) snd_source = NULL;
    card_try(d);
}

static int dev_changed(sd_event_source *source, const struct inotify_event *event, void *data)
{
    (void)source;
    if (event->len && !strcmp(event->name, "snd")) watch_snd(data);
    return 0;
}

static int card_watch(struct device *d)
{
    int rc = sd_event_add_inotify(d->event, &dev_source, d->dev, IN_CREATE, dev_changed, d);
    watch_snd(d);
    return rc == -ENOMEM ? rc : 0;
}
#endif

/* ---- Settings of the codec for each output ---- */

struct setting { const char *name, *item; int value; };

static const struct setting all_off[] = {
    {"SPK DAC Switch", NULL, 0}, {"EAR_S", "ZERO", 0}, {"HPHL", "ZERO", 0}, {"HPHR", "ZERO", 0},
    {"RX1 MIX1 INP1", "ZERO", 0}, {"RX2 MIX1 INP1", "ZERO", 0},
    {"RX3 MIX1 INP1", "ZERO", 0}, {"RX3 MIX1 INP2", "ZERO", 0}, {0},
};
static const struct setting speaker[] = { /* left and right together */
    {"RX3 MIX1 INP1", "RX1", 0}, {"RX3 MIX1 INP2", "RX2", 0}, {"SPK DAC Switch", NULL, 1}, {0},
};
static const struct setting speaker_call[] = { /* a call is the same on both sides */
    {"RX3 MIX1 INP1", "RX1", 0}, {"SPK DAC Switch", NULL, 1}, {0},
};
static const struct setting earpiece[] = {
    {"RX1 MIX1 INP1", "RX1", 0}, {"RDAC2 MUX", "RX1", 0}, {"EAR_S", "Switch", 0}, {0},
};
static const struct setting headset[] = {
    {"RX1 MIX1 INP1", "RX1", 0}, {"RX2 MIX1 INP1", "RX2", 0}, {"RDAC2 MUX", "RX2", 0},
    {"HPHL", "Switch", 0}, {"HPHR", "Switch", 0}, {0},
};
static const struct setting phone_mic[] = {
    {"DEC1 MUX", "ADC1", 0}, {"ADC2 MUX", "ZERO", 0}, {"CIC1 MUX", "AMIC", 0}, {"ADC1 Volume", NULL, MIC_GAIN}, {0},
};
static const struct setting headset_mic[] = {
    {"ADC2 MUX", "INP2", 0}, {"DEC1 MUX", "ADC2", 0}, {"CIC1 MUX", "AMIC", 0}, {"ADC2 Volume", NULL, MIC_GAIN}, {0},
};
/* The DSP's own switches, the same for every output: media to the codec, and
 * the codec's microphone to the recorder. */
static const struct setting media_path[] = {
    {"PRI_MI2S_RX Audio Mixer MultiMedia1", NULL, 1}, {"MultiMedia2 Mixer TERT_MI2S_TX", NULL, 1}, {0},
};

static void set_all(const struct setting *s)
{
    for (; s->name; s++) control(s->name, s->item, s->value);
}

static void rx(int first, int second, int third)
{
    const int value[] = {first, second, third};
    char name[40];
    for (int i = 0; i < 3; i++) {
        snprintf(name, sizeof name, "RX%d Digital Volume", i + 1);
        control(name, NULL, value[i] < RX_MAX ? value[i] : RX_MAX);
    }
}

static int voice_start(bool bluetooth)
{
    control("PRI_MI2S_RX Voice Mixer VoiceMMode1", NULL, !bluetooth);
    control("VoiceMMode1 Capture Mixer TERT_MI2S_TX", NULL, !bluetooth);
    control("INT_BT_SCO_RX Voice Mixer VoiceMMode1", NULL, bluetooth);
    control("VoiceMMode1 Capture Mixer INT_BT_SCO_TX", NULL, bluetooth);
    int rc = voice_open();
    audio.voice = rc < 0 ? NONE : bluetooth;
    return rc;
}

/* ---- What should sound now ---- */

static int soft(int stream, int most)
{
    int value = (audio.volume[stream] * SOFT_MAX + 50) / 100;
    return value < most ? value : most;
}

static void publish(struct device *d)
{
    static const char *const keys[] = {"volume_media", "volume_ring", "volume_call"};
    bool on = audio.card, call = audio.call != NONE;
    for (int i = 0; i < DEVICE_STREAMS; i++) state_int(d, keys[i], on ? audio.volume[i] : DEVICE_UNKNOWN);
    state_int(d, "route", !on ? DEVICE_UNKNOWN : call ? audio.call : audio.path / 2);
    state_int(d, "headset", on ? audio.plugged : DEVICE_UNKNOWN);
    state_int(d, "mic_mute", on ? audio.muted : DEVICE_UNKNOWN);
    state_int(d, "call_audio", on ? call : DEVICE_UNKNOWN);
}

/* Brings the whole card to the wanted state, in an order that never lets one
 * output play at another's volume. Fails only when a call's voice path does. */
static int apply(void)
{
    bool call = audio.call != NONE, far = audio.call == DEVICE_BLUETOOTH;
    bool here = call && !far;       /* the call itself plays from the codec */
    int via = call && !audio.chat ? far : NONE, rc = 0; /* which way the modem's call goes, as audio.voice */
    int output = here ? audio.call : far ? DEVICE_SPEAKER : audio.chosen != NONE ? audio.chosen
               : audio.plugged ? DEVICE_HEADSET : DEVICE_SPEAKER;
    int path = output * 2 + here;
    bool answered = here && audio.path % 2 == 0; /* a ring tone must not follow to the ear */

    if (via != audio.voice || audio.muted) control("TX1 Digital Volume", NULL, 0);
    if (via != audio.voice && audio.voice != NONE) {
        voice_close();
        audio.voice = NONE;
    }
    if (!call || !audio.chat) control(CALL_CONTROL, NULL, 0);
    if (path != audio.path) {
        rx(0, 0, 0);
        set_all(all_off);
        set_all(output == DEVICE_HEADSET ? headset : output == DEVICE_EARPIECE ? earpiece
                : here ? speaker_call : speaker);
        audio.path = path;
    }
    control(MEDIA_CONTROL, NULL, call ? 0 : soft(DEVICE_MEDIA, SOFT_MAX));
    control(RING_CONTROL, NULL, soft(DEVICE_RING, !call ? SOFT_MAX : output == DEVICE_SPEAKER ? RING_IN_CALL : RING_AT_EAR));

    if (answered) drain();

    const struct gain *gain = &gains[output];
    int level = here ? gain->call_low + (gain->call_high - gain->call_low) * audio.volume[DEVICE_CALL] / CALL_STEPS
                     : gain->media;
    rx(output != DEVICE_SPEAKER ? level : 0, output == DEVICE_HEADSET ? level : 0, output == DEVICE_SPEAKER ? level : 0);

    if (via != audio.voice) rc = voice_start(far);
    if (call && audio.chat) control(CALL_CONTROL, NULL, SOFT_MAX);
    set_all(output == DEVICE_HEADSET && audio.headset_mic ? headset_mic : phone_mic);
    if (!audio.muted) control("TX1 Digital Volume", NULL, MIC_ON);
    return rc;
}

static int end_call(struct device *d)
{
    audio.call = NONE;
    audio.chat = audio.muted = false;
    int rc = apply();
    publish(d);
    return rc;
}

static bool usable(int route)
{
    return route == DEVICE_BLUETOOTH ? sco_linked() && !audio.muted : route != DEVICE_HEADSET || audio.plugged;
}

static int ear(void) { return audio.plugged ? DEVICE_HEADSET : DEVICE_EARPIECE; }

static int start_call(struct device *d, int route, bool chat)
{
    audio.call = route;
    audio.chat = chat;
    int rc = apply();
    if (rc < 0) end_call(d); /* media comes back, and the caller learns why */
    else publish(d);
    return rc;
}

/* A headset that leaves takes its voice link along. Nobody would hear the call. */
static sd_event_source *link_timer;
static int link_check(sd_event_source *source, uint64_t now, void *data)
{
    (void)source; (void)now;
    if (audio.call != DEVICE_BLUETOOTH) return 0;
    if (sco_linked()) timer_arm(data, &link_timer, 2000, link_check);
    else start_call(data, ear(), false);
    return 0;
}

/* ---- Called by the card ---- */

static void card_found(struct device *d)
{
    char key[16];
    for (int i = 0; i < DEVICE_STREAMS; i++) {
        snprintf(key, sizeof key, "volume_%s", streams[i]);
        int kept = setting_get(d, key, usual[i]);
        audio.volume[i] = kept < 0 || kept > 100 ? usual[i] : kept;
    }
    audio.card = true;
    audio.chosen = audio.call = audio.path = audio.voice = NONE;
    audio.chat = audio.muted = false;
    audio.plugged = jack("Headphone Jack");
    audio.headset_mic = jack("Mic Jack");
    set_all(media_path);
    apply();
    publish(d);
}

static void card_lost(struct device *d)
{
    audio.card = false;
    audio.call = audio.path = audio.voice = NONE;
    audio.chat = false;
    publish(d);
}

static void card_changed(struct device *d)
{
    bool plugged = jack("Headphone Jack"), mic = jack("Mic Jack");
    if (plugged == audio.plugged && mic == audio.headset_mic) return;
    bool moved = plugged != audio.plugged;
    audio.plugged = plugged;
    audio.headset_mic = mic;
    if (moved) audio.chosen = NONE;
    if (moved && plugged && audio.call != NONE) audio.call = DEVICE_HEADSET;
    if (moved && !plugged && audio.call == DEVICE_HEADSET) audio.call = DEVICE_EARPIECE;
    if (apply() < 0) end_call(d);
    publish(d);
}

/* ---- Called over D-Bus ---- */

static int find(const char *const *names, int count, const char *name)
{
    for (int i = 0; i < count; i++)
        if (!strcmp(names[i], name)) return i;
    return NONE;
}

int audio_start(struct device *d) { return card_watch(d); }

/* "off" goes back to automatic: the headset when one is plugged in, else the
 * loudspeaker. Plugging in or out does so too. During a call the choice waits. */
int audio_route(struct device *d, const char *route)
{
    int wanted = find(routes, 4, route);
    if (!audio.card) return -ENODEV;
    if (wanted == NONE && strcmp(route, "off")) return -EINVAL;
    if (wanted == DEVICE_BLUETOOTH) return -EOPNOTSUPP; /* music over Bluetooth needs a program of its own */
    if (wanted != NONE && !usable(wanted)) return -ENOTCONN;
    audio.chosen = wanted;
    int rc = apply();
    publish(d);
    return rc;
}

/* A call of the phone network. It starts at the ear even if the wanted output is
 * missing. Within a call a request that can't be met leaves things as they are. */
int audio_call(struct device *d, const char *route)
{
    int wanted = find(routes, 4, route);
    if (!audio.card) return -ENODEV;
    if (wanted == NONE) return strcmp(route, "off") ? -EINVAL : audio.call == NONE || audio.chat ? 0 : end_call(d);
    if (!usable(wanted)) {
        if (audio.call != NONE && !audio.chat) return -ENOTCONN;
        wanted = ear();
    }
    int rc = start_call(d, wanted, false);
    if (rc >= 0 && wanted == DEVICE_BLUETOOTH) rc = timer_arm(d, &link_timer, 2000, link_check);
    return rc;
}

/* A call over Signal or Telegram: on the loudspeaker, or with "earpiece" at the ear or
 * in the headset. A call of the phone network takes its place, and it can't take that one's. */
int audio_chat(struct device *d, const char *route)
{
    int wanted = find(routes, 2, route);
    if (!audio.card) return -ENODEV;
    if (wanted == NONE) return strcmp(route, "off") ? -EINVAL : !audio.chat ? 0 : end_call(d);
    if (audio.call != NONE && !audio.chat) return -EBUSY;
    return start_call(d, wanted == DEVICE_SPEAKER ? wanted : ear(), true);
}

/* Lasts until the call ends. The codec can't mute a Bluetooth microphone. */
int audio_mic_mute(struct device *d, bool mute)
{
    if (!audio.card) return -ENODEV;
    if (mute && audio.call == DEVICE_BLUETOOTH) return -EOPNOTSUPP;
    int rc = control("TX1 Digital Volume", NULL, mute ? 0 : MIC_ON);
    if (rc < 0) return rc;
    audio.muted = mute;
    publish(d);
    return 0;
}

int audio_volume(struct device *d, const char *stream, int percent)
{
    int which = find(streams, DEVICE_STREAMS, stream);
    if (!audio.card) return -ENODEV;
    if (which == NONE) return -EINVAL;
    char key[16];
    snprintf(key, sizeof key, "volume_%s", stream);
    audio.volume[which] = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    setting_set(d, key, audio.volume[which]);
    int rc = apply();
    publish(d);
    return rc;
}
