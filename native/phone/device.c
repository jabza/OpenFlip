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
    bool busy = calls_busy(s) || texts_busy(s);
    if (busy == s->held) return;
    s->held = busy;
    let_go(s);
    if (busy) TELL(s, &s->holding, "Inhibit", holding, "s", "phone");
}
