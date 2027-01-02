/* Routing of native/device/audio.c against a made-up card. After every single
 * write it checks that no output is louder than it may be at that moment. */
#define AUDIO_NO_ALSA
#include "../native/device/audio.c"
#include <assert.h>
#include <stdarg.h>
#include <stdlib.h>

/* ---- The card ---- */

static struct { char name[48], item[12]; int value; } table[40];
static int writes, opened, drained, voice_result;
static bool present, sco, phones, phones_mic, is_open;

static int at(const char *name)
{
    int i = 0;
    while (*table[i].name && strcmp(table[i].name, name)) assert(++i < 40);
    snprintf(table[i].name, sizeof table[i].name, "%s", name);
    return i;
}
static int value(const char *name) { return table[at(name)].value; }
static bool is(const char *name, const char *item) { return !strcmp(table[at(name)].item, item); }

static void safe(void)
{
    int rx1 = value("RX1 Digital Volume"), rx2 = value("RX2 Digital Volume"), rx3 = value("RX3 Digital Volume");
    bool ear = is("EAR_S", "Switch"), head = is("HPHL", "Switch") || is("HPHR", "Switch"), spk = value("SPK DAC Switch");
    assert(rx1 <= 84 && rx2 <= 84 && rx3 <= 84);
    assert(ear + head + spk <= 1);
    if (rx1 > 70 && ear) { /* only a call may be this loud at the ear, and nothing else with it */
        assert(!value(MEDIA_CONTROL) && value(RING_CONTROL) <= RING_AT_EAR && drained);
        assert(is("RX1 MIX1 INP1", "RX1"));
    }
    if (head) assert(rx1 <= 80 && rx2 <= 80);
    if (rx3) assert(!ear && !head);
    if (rx1) assert(!spk);
    if (is_open) assert(!value(MEDIA_CONTROL) && !value(CALL_CONTROL));
    if (value(CALL_CONTROL)) assert(!value(MEDIA_CONTROL));
}

static int control(const char *name, const char *item, int number)
{
    int i = at(name);
    if (!present) return -ENODEV;
    if ((!strcmp(name, MEDIA_CONTROL) || !strcmp(name, RING_CONTROL)) && number != table[i].value) drained = 0;
    snprintf(table[i].item, sizeof table[i].item, "%s", item ? item : "");
    table[i].value = number;
    writes++;
    safe();
    return 0;
}
static bool jack(const char *name) { return !strcmp(name, "Headphone Jack") ? phones : phones_mic; }
static void drain(void) { drained = 1; }
static bool sco_linked(void) { return sco; }
static int voice_open(void)
{
    assert(!is_open && !value("TX1 Digital Volume")); /* the microphone opens last */
    bool codec = value("PRI_MI2S_RX Voice Mixer VoiceMMode1"), radio = value("INT_BT_SCO_RX Voice Mixer VoiceMMode1");
    assert(codec != radio);
    assert(codec == value("VoiceMMode1 Capture Mixer TERT_MI2S_TX"));
    assert(radio == value("VoiceMMode1 Capture Mixer INT_BT_SCO_TX"));
    if (voice_result < 0) return voice_result;
    opened++;
    is_open = true;
    return 0;
}
static void voice_close(void) { is_open = false; }
static int card_watch(struct device *d) { if (present) card_found(d); return 0; }

/* ---- The service ---- */

static struct { char key[24]; int value; } states[16], settings[8];
static sd_event_time_handler_t timer;

static int *entry(void *list, int count, const char *key, int fallback)
{
    struct { char key[24]; int value; } *e = list;
    for (int i = 0; i < count; i++) {
        if (!*e[i].key) { snprintf(e[i].key, sizeof e[i].key, "%s", key); e[i].value = fallback; }
        if (!strcmp(e[i].key, key)) return &e[i].value;
    }
    abort();
}
void state_int(struct device *d, const char *key, int v) { (void)d; *entry(states, 16, key, -1) = v; }
int state_get(struct device *d, const char *key) { (void)d; return *entry(states, 16, key, -1); }
int setting_get(struct device *d, const char *key, int fallback) { (void)d; return *entry(settings, 8, key, fallback); }
void setting_set(struct device *d, const char *key, int v) { (void)d; *entry(settings, 8, key, v) = v; }
void note(const char *format, ...) { (void)format; }
void radio_sound_lost(void) {}
int timer_arm(struct device *d, sd_event_source **s, unsigned ms, sd_event_time_handler_t f)
{
    (void)d; (void)s; (void)ms;
    timer = f;
    return 0;
}

static struct device d;
static int state(const char *key) { return state_get(&d, key); }

static void plug(bool in, bool mic)
{
    phones = in;
    phones_mic = mic;
    card_changed(&d);
}

static void unknown(void)
{
    static const char *const all[] = {"route", "headset", "mic_mute", "call_audio", "volume_media", "volume_ring", "volume_call"};
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) assert(state(all[i]) == DEVICE_UNKNOWN);
    assert(audio_route(&d, "speaker") == -ENODEV && audio_call(&d, "earpiece") == -ENODEV);
    assert(audio_call(&d, "off") == -ENODEV && audio_mic_mute(&d, true) == -ENODEV);
    assert(audio_volume(&d, "media", 50) == -ENODEV);
}

static void on_speaker(void)
{
    assert(state("route") == DEVICE_SPEAKER && state("call_audio") == 0 && !is_open);
    assert(value("SPK DAC Switch") == 1 && value("RX3 Digital Volume") == 80);
    assert(is("RX3 MIX1 INP1", "RX1") && is("RX3 MIX1 INP2", "RX2"));
    assert(is("DEC1 MUX", "ADC1"));
}

int main(void)
{
    /* No card: nothing is claimed and nothing is written. */
    assert(!audio_start(&d));
    unknown();
    assert(!writes);

    /* The DSP starts later. Usual volumes, loudspeaker, phone microphone. */
    present = true;
    card_found(&d);
    on_speaker();
    assert(state("volume_media") == 60 && state("volume_ring") == 80 && state("volume_call") == 70);
    assert(state("headset") == 0 && state("mic_mute") == 0);
    assert(value(MEDIA_CONTROL) == 153 && value(RING_CONTROL) == 204);
    assert(value("PRI_MI2S_RX Audio Mixer MultiMedia1") == 1 && value("MultiMedia2 Mixer TERT_MI2S_TX") == 1);

    /* Volumes are kept, and 0 is silence. */
    assert(!audio_volume(&d, "media", 0) && !value(MEDIA_CONTROL) && state("volume_media") == 0);
    assert(!audio_volume(&d, "media", 100) && value(MEDIA_CONTROL) == 255);
    assert(setting_get(&d, "volume_media", -1) == 100);
    assert(audio_volume(&d, "bass", 10) == -EINVAL);

    /* Media follows the plug. Another choice holds until the next plug. */
    plug(true, false);
    assert(state("route") == DEVICE_HEADSET && state("headset") == 1 && !value("SPK DAC Switch"));
    assert(is("HPHL", "Switch") && is("HPHR", "Switch") && is("RDAC2 MUX", "RX2") && is("DEC1 MUX", "ADC1"));
    assert(value("RX1 Digital Volume") == 78 && value("RX2 Digital Volume") == 78);
    plug(true, true); /* found out a moment later that it has a microphone */
    assert(is("DEC1 MUX", "ADC2") && is("ADC2 MUX", "INP2"));
    assert(!audio_route(&d, "speaker"));
    on_speaker();
    assert(!audio_route(&d, "off") && state("route") == DEVICE_HEADSET);
    assert(!audio_route(&d, "earpiece") && is("EAR_S", "Switch") && value("RX1 Digital Volume") == 70);
    assert(!audio_route(&d, "speaker"));
    plug(false, false);
    on_speaker();
    assert(audio_route(&d, "headset") == -ENOTCONN && audio_route(&d, "bluetooth") == -EOPNOTSUPP);
    assert(audio_route(&d, "cinema") == -EINVAL);
    on_speaker();

    /* A call at the ear: media silent, a ring quiet, the microphone open. */
    assert(!audio_call(&d, "earpiece") && is_open && opened == 1);
    assert(state("route") == DEVICE_EARPIECE && state("call_audio") == 1);
    assert(is("EAR_S", "Switch") && is("RDAC2 MUX", "RX1") && !value("RX2 Digital Volume") && !value("RX3 Digital Volume"));
    assert(value("RX1 Digital Volume") == 54 + 30 * 70 / 100);
    assert(!value(MEDIA_CONTROL) && value(RING_CONTROL) == RING_AT_EAR && value("TX1 Digital Volume") == MIC_ON);
    assert(!audio_volume(&d, "call", 100) && value("RX1 Digital Volume") == 84);
    assert(!audio_volume(&d, "call", 0) && value("RX1 Digital Volume") == 54);
    assert(!audio_volume(&d, "media", 90) && !value(MEDIA_CONTROL) && state("volume_media") == 90);

    /* Hands-free and back does not interrupt the voice path. */
    assert(!audio_call(&d, "speaker") && state("route") == DEVICE_SPEAKER && is("RX3 MIX1 INP2", "ZERO"));
    assert(value(RING_CONTROL) == RING_IN_CALL);
    assert(!audio_route(&d, "earpiece") && state("route") == DEVICE_SPEAKER); /* for later */
    assert(!audio_route(&d, "off"));

    /* Muted stays muted over every change of output, until the call ends. */
    assert(!audio_mic_mute(&d, true) && state("mic_mute") == 1 && !value("TX1 Digital Volume"));
    plug(true, true);
    assert(state("route") == DEVICE_HEADSET && !value("TX1 Digital Volume"));
    plug(false, false);
    assert(state("route") == DEVICE_EARPIECE && !value("TX1 Digital Volume") && opened == 1);
    assert(!audio_mic_mute(&d, false) && value("TX1 Digital Volume") == MIC_ON);
    assert(!audio_mic_mute(&d, true));
    assert(audio_call(&d, "headset") == -ENOTCONN && audio_call(&d, "bluetooth") == -ENOTCONN);
    assert(audio_call(&d, "cinema") == -EINVAL && state("call_audio") == 1);
    assert(!audio_call(&d, "off") && !is_open && state("mic_mute") == 0 && value("TX1 Digital Volume") == MIC_ON);
    on_speaker();
    assert(value(MEDIA_CONTROL) == 230 && !audio_call(&d, "off"));

    /* Calls never go above these, and the headset has its own. */
    assert(!audio_volume(&d, "call", 100) && !audio_call(&d, "speaker") && value("RX3 Digital Volume") == 84);
    plug(true, true);
    assert(value("RX1 Digital Volume") == 80 && value("RX2 Digital Volume") == 80);
    assert(!audio_call(&d, "off") && value("RX1 Digital Volume") == 78 && !audio_volume(&d, "call", 0));
    plug(false, false);

    /* A call for an output that is not there starts at the ear or the headset. */
    assert(!audio_call(&d, "bluetooth") && state("route") == DEVICE_EARPIECE && !audio_call(&d, "off"));
    plug(true, true);
    assert(!audio_call(&d, "bluetooth") && state("route") == DEVICE_HEADSET && !audio_call(&d, "off"));
    plug(false, false);

    /* A call over the internet: the same outputs and volumes, without the modem. */
    opened = 0;
    assert(!audio_chat(&d, "earpiece") && state("route") == DEVICE_EARPIECE && state("call_audio") == 1);
    assert(value(CALL_CONTROL) == 255 && !value(MEDIA_CONTROL) && value(RING_CONTROL) == RING_AT_EAR);
    assert(value("RX1 Digital Volume") == 54 && !audio_volume(&d, "call", 100) && value("RX1 Digital Volume") == 84);
    assert(!audio_chat(&d, "speaker") && state("route") == DEVICE_SPEAKER && is("RX3 MIX1 INP2", "ZERO") && value("RX3 Digital Volume") == 84);
    assert(!audio_volume(&d, "call", 50));
    plug(true, true);
    assert(state("route") == DEVICE_HEADSET && !audio_chat(&d, "speaker") && !audio_chat(&d, "earpiece") && state("route") == DEVICE_HEADSET);
    plug(false, false);
    assert(state("route") == DEVICE_EARPIECE && audio_chat(&d, "headset") == -EINVAL);
    assert(!audio_call(&d, "off") && state("call_audio") == 1); /* not its own */
    assert(!audio_chat(&d, "off") && !value(CALL_CONTROL) && !opened && !audio_chat(&d, "off"));
    on_speaker();
    /* The phone network goes first, and keeps its place. */
    assert(!audio_chat(&d, "speaker") && !audio_call(&d, "earpiece") && is_open && !value(CALL_CONTROL));
    assert(audio_chat(&d, "earpiece") == -EBUSY && !audio_chat(&d, "off") && is_open);
    assert(!audio_call(&d, "off") && !audio_volume(&d, "call", 0));
    on_speaker();

    /* The modem refuses: the error is passed on and media comes back. */
    voice_result = -ETIMEDOUT;
    assert(audio_call(&d, "earpiece") == -ETIMEDOUT);
    on_speaker();
    voice_result = 0;

    /* Bluetooth: needs a reopened voice path, and falls back when the link goes. */
    sco = true;
    timer = NULL;
    opened = 0;
    assert(!audio_call(&d, "earpiece") && !audio_mic_mute(&d, true));
    assert(audio_call(&d, "bluetooth") == -ENOTCONN); /* would open a microphone that is muted */
    assert(!audio_mic_mute(&d, false) && !audio_call(&d, "bluetooth"));
    assert(opened == 2 && state("route") == DEVICE_BLUETOOTH && timer == link_check);
    assert(audio_mic_mute(&d, true) == -EOPNOTSUPP && state("mic_mute") == 0);
    timer = NULL;
    link_check(NULL, 0, &d);
    assert(timer == link_check && state("route") == DEVICE_BLUETOOTH);
    sco = false;
    link_check(NULL, 0, &d);
    assert(opened == 3 && state("route") == DEVICE_EARPIECE && state("call_audio") == 1);

    /* The DSP stops in the middle of a call and comes back later. */
    present = is_open = false;
    card_lost(&d);
    unknown();
    memset(table, 0, sizeof table);
    present = true;
    card_found(&d);
    on_speaker();
    assert(state("volume_media") == 90 && state("volume_call") == 0);
    puts("OPENFLIP_AUDIO_ROUTE_OK");
    return 0;
}
