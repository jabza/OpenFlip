/* Screen brightness, keypad light, torch and vibrator. Found by class, and
 * for LEDs by the function at the end of their name. */
#define _GNU_SOURCE
#include "internal.h"
#include "client.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

enum { LEVELS = 14, FIRST_LEVEL = 10, BUZZ_MIN_MS = 20, BUZZ_MAX_MS = 30000,
       TORCH_MS = 600000 }; /* a press in a pocket must not empty the battery */

static char backlight[300], keypad[300], torch[300];
static bool keypad_wanted, torch_on, dark;
static struct { int fd; short id; unsigned on, off, left; } buzz = {.fd = -1};
static sd_event_source *buzz_timer, *torch_timer;

/* ---- LEDs and backlight ---- */

static int set(struct device *d, const char *led, const char *file, int value)
{
    char path[320], text[16];
    if (!*led) return -ENODEV;
    snprintf(path, sizeof path, "%s/%s", led, file);
    snprintf(text, sizeof text, "%d", value);
    return attr_write(d, path, text);
}

static int get(struct device *d, const char *led, const char *file)
{
    char path[320];
    snprintf(path, sizeof path, "%s/%s", led, file);
    return attr_int(d, path, DEVICE_UNKNOWN);
}

static int top(struct device *d, const char *led)
{
    int max = get(d, led, "max_brightness");
    return max > 0 ? max : 1;
}

static int find_led(struct device *d, const char *path, const char *name, void *data)
{
    (void)d; (void)data;
    const char *function = strrchr(name, ':');
    function = function ? function + 1 : name;
    if (strstr(function, "kbd_backlight") || strstr(function, "keypad"))
        snprintf(keypad, sizeof keypad, "%s", path);
    else if (strstr(function, "torch") || strstr(function, "flash"))
        snprintf(torch, sizeof torch, "%s", path);
    return 0;
}

static int find_backlight(struct device *d, const char *path, const char *name, void *data)
{
    (void)d; (void)name; (void)data;
    snprintf(backlight, sizeof backlight, "%s", path);
    return 1;
}

bool lights_dark(struct device *d)
{
    return *backlight && (get(d, backlight, "bl_power") > 0 || !get(d, backlight, "brightness"));
}

/* The processor's lowest speed. Left to itself it idles at 100 MHz and needs
 * up to 70 ms to notice that a key was pressed. Up to 998 MHz the chip runs at
 * one voltage, so the same work costs as much at any of those steps, and from
 * there on the memory has its full speed too. With the screen dark nobody waits,
 * and the slow memory that goes with the slow steps does save. */
static int set_floor(struct device *d, const char *path, const char *name, void *data)
{
    (void)data;
    char file[600];
    if (strncmp(name, "policy", 6)) return 0;
    snprintf(file, sizeof file, "%s/cpuinfo_min_freq", path);
    int low = attr_int(d, file, 0);
    if (low > 0) set(d, path, "scaling_min_freq", dark ? low : 990000);
    return 0;
}

/* The keypad is lit only together with the screen. Its switch stays as set. */
static void follow_screen(struct device *d)
{
    dark = lights_dark(d);
    class_each(d, "devices/system/cpu/cpufreq", set_floor, NULL);
    if (*keypad) set(d, keypad, "brightness", keypad_wanted && !dark ? top(d, keypad) : 0);
}

static int brightness(struct device *d, int level)
{
    if (!*backlight) return -ENODEV;
    level = level < 1 ? 1 : level > LEVELS ? LEVELS : level;
    int raw = (level * top(d, backlight) + LEVELS / 2) / LEVELS;
    int rc = set(d, backlight, "brightness", raw ? raw : 1);
    if (rc < 0) return rc;
    setting_set(d, "brightness", level);
    state_int(d, "brightness", level);
    return 0;
}

static int torch_end(sd_event_source *source, uint64_t now, void *data)
{
    (void)source; (void)now;
    lights_set(data, "torch", 0);
    power_check(data);
    return 0;
}

int lights_set(struct device *d, const char *what, int value)
{
    if (!strcmp(what, "brightness")) return brightness(d, value);
    if (!strcmp(what, "keypad_light")) {
        if (!*keypad) return -ENODEV;
        keypad_wanted = value;
        setting_set(d, "keypad_light", keypad_wanted);
        state_int(d, "keypad_light", keypad_wanted);
        follow_screen(d);
        return 0;
    }
    if (!strcmp(what, "torch")) {
        int rc = set(d, torch, "brightness", value ? top(d, torch) : 0);
        if (rc < 0) return rc;
        torch_on = value;
        if (torch_on) timer_arm(d, &torch_timer, TORCH_MS, torch_end);
        else timer_stop(torch_timer);
        state_int(d, "torch", torch_on);
        return 0;
    }
    return -EINVAL;
}

/* ---- vibrator ----
 * The kernel ends each pulse by itself after replay.length, and everything
 * when the descriptor closes, so a crash here cannot leave it running. */

static int find_vibrator(struct device *d, const char *path, const char *name, void *data)
{
    char file[600], text[128];
    if (strncmp(name, "event", 5)) return 0;
    snprintf(file, sizeof file, "%s/device/capabilities/ff", path);
    /* Zero and blanks only: this input device has no force feedback. */
    if (attr_read(d, file, text, sizeof text) < 0 || !text[strspn(text, "0 ")]) return 0;
    snprintf(data, 32, "%.31s", name);
    /* A game pad over Bluetooth may have it as well. Prefer the phone's own. */
    snprintf(file, sizeof file, "%s/device/name", path);
    return !attr_read(d, file, text, sizeof text) && strstr(text, "vib");
}

static void buzz_stop(void)
{
    timer_stop(buzz_timer);
    if (buzz.fd >= 0) close(buzz.fd);
    buzz.fd = -1;
}

static bool play(void)
{
    struct input_event e = {.type = EV_FF, .code = (unsigned short)buzz.id, .value = 1};
    return write(buzz.fd, &e, sizeof e) == sizeof e;
}

static int pulse(sd_event_source *source, uint64_t now, void *data)
{
    (void)source; (void)now;
    struct device *d = data;
    if (!buzz.left || !play()) {
        buzz_stop();
        power_check(d);
        return 0;
    }
    --buzz.left;
    timer_arm(d, &buzz_timer, buzz.left ? buzz.on + buzz.off : buzz.on, pulse);
    return 0;
}

void lights_vibrate(struct device *d, unsigned on, unsigned off, unsigned repeats)
{
    buzz_stop();
    if (!on || !repeats) return;
    if (on > BUZZ_MAX_MS) on = BUZZ_MAX_MS;
    if (off > BUZZ_MAX_MS) off = BUZZ_MAX_MS;
    if (on < BUZZ_MIN_MS) on = BUZZ_MIN_MS;
    if (repeats > BUZZ_MAX_MS / BUZZ_MIN_MS) repeats = BUZZ_MAX_MS / BUZZ_MIN_MS;
    if (off < BUZZ_MIN_MS) {    /* no gap to speak of: one long pulse */
        on = on * repeats > BUZZ_MAX_MS ? BUZZ_MAX_MS : on * repeats;
        repeats = 1;
    }
    /* At most 30 s in all, whatever was asked for. */
    unsigned fit = (BUZZ_MAX_MS + off) / (on + off);
    if (repeats > fit) repeats = fit;

    char name[32] = "", path[300];
    class_each(d, "class/input", find_vibrator, name);
    if (!*name) return;
    snprintf(path, sizeof path, "%s/input/%s", d->dev, name);
    buzz.fd = open(path, O_RDWR | O_CLOEXEC | O_NONBLOCK);
    struct ff_effect effect = {.type = FF_RUMBLE, .id = -1, .replay.length = (unsigned short)on,
                               .u.rumble.strong_magnitude = 0xffff};
    if (buzz.fd < 0 || ioctl(buzz.fd, EVIOCSFF, &effect) < 0) {
        note("vibrator: %s", strerror(errno));
        buzz_stop();
        return;
    }
    buzz.id = effect.id;
    buzz.on = on;
    buzz.off = off;
    buzz.left = repeats;
    pulse(NULL, 0, d);
}

/* ---- start, hotplug, stop ---- */

bool lights_busy(void)
{
    return torch_on || buzz.fd >= 0;
}

void lights_screen(struct device *d)
{
    if (lights_dark(d) != dark) follow_screen(d);
}

/* Drivers built as modules appear late, so this runs again on hotplug. */
void lights_refresh(struct device *d)
{
    char old_backlight[300], old_keypad[300], old_torch[300];
    strcpy(old_backlight, backlight);
    strcpy(old_keypad, keypad);
    strcpy(old_torch, torch);
    *backlight = *keypad = *torch = 0;
    class_each(d, "class/backlight", find_backlight, NULL);
    class_each(d, "class/leds", find_led, NULL);
    follow_screen(d);

    if (!*backlight) state_int(d, "brightness", DEVICE_UNKNOWN);
    else if (strcmp(backlight, old_backlight)) {
        int now = get(d, backlight, "brightness");
        now = now > 0 ? now * LEVELS / top(d, backlight) : FIRST_LEVEL;
        brightness(d, setting_get(d, "brightness", now));
    }
    if (!*keypad) state_int(d, "keypad_light", DEVICE_UNKNOWN);
    else if (strcmp(keypad, old_keypad)) lights_set(d, "keypad_light", setting_get(d, "keypad_light", 1));
    /* Whoever asked for the torch is gone when it, or this service, is new. */
    if (!*torch) {
        torch_on = false;
        state_int(d, "torch", DEVICE_UNKNOWN);
    } else if (strcmp(torch, old_torch)) lights_set(d, "torch", 0);
}

int lights_start(struct device *d)
{
    lights_refresh(d);
    return 0;
}

void lights_stop(struct device *d)
{
    buzz_stop();
    if (*torch) lights_set(d, "torch", 0);
}
