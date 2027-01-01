// Asks the system service for what only it may do. It may be missing, or turn
// this down. A call then lacks sound or the phone may fall asleep, but nothing
// waits for it and nothing is asked twice.
#define _POSIX_C_SOURCE 200809L
#include "service.h"
#include <fcntl.h>
#include <unistd.h>

#define TELL(s, slot, member, reply, ...) \
    sd_bus_call_method_async((s)->bus, slot, DEVICE, "/org/openflip/Device1", DEVICE, member, reply, s, __VA_ARGS__)

// The modem's processor and ModemManager. They only run if the radio is on.
void device_radio(struct service *s, bool on)
{
    if (s->told == on) return;
    s->told = on;
    TELL(s, NULL, "Radio", NULL, "sb", "cellular", on);
}

// In flight mode the device would only remember that the modem is wanted.
void device_land(struct service *s) { TELL(s, NULL, "Radio", NULL, "sb", "flight", false); }

void device_mute(struct service *s, bool on) { TELL(s, NULL, "MicMute", NULL, "b", on); }

int device_appeared(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    const char *name;
    if (sd_bus_message_skip(m, "ss") < 0 || sd_bus_message_read(m, "s", &name) <= 0 || !*name) return 0;
    radio_again(s);
    device_mute(s, s->muted);
    s->audio = NULL;
    s->held = false; // A hold on standby went with the one who gave it.
    return 0;
}

// The modem's processor also handles the sound. If it restarts during a call,
// the way there has to be opened once more. Never without end, as the device
// reports each attempt that fails.
int device_changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    enum { ON = 1, NO_NEWS = -2, REPEATS = 8 };
    (void)error;
    struct service *s = data;
    int call = NO_NEWS;
    const struct field fields[] = {{"call_audio", "i", &call}, {0}};
    if (read_fields(m, fields) < 0 || call == NO_NEWS || call == ON) return 0;
    if (s->audio && strcmp(s->audio, "off") && s->repeats < REPEATS) {
        ++s->repeats;
        s->audio = NULL;
    }
    return 0;
}

static int holding(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    int fd;
    s->holding = sd_bus_slot_unref(s->holding);
    // The message closes its own copy.
    if (!failed(m) && sd_bus_message_read(m, "h", &fd) > 0) s->awake = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    return 0;
}

static void let_go(struct service *s)
{
    s->holding = sd_bus_slot_unref(s->holding);
    if (s->awake >= 0) close(s->awake);
    s->awake = -1;
}

void device_update(struct service *s)
{
    const char *audio = calls_audio(s);
    if (!s->audio || strcmp(audio, s->audio)) TELL(s, NULL, "CallAudio", NULL, "s", audio);
    s->audio = audio;
    if (!strcmp(audio, "off")) s->repeats = 0;
    bool busy = calls_busy(s) || texts_busy(s);
    if (busy == s->held) return;
    s->held = busy;
    let_go(s);
    if (busy) TELL(s, &s->holding, "Inhibit", holding, "s", "phone");
}
