/* Battery and charger, read from the power_supply class. The kernel announces
 * changes. The 30 second tick of main.c only covers what it does not.
 *
 * The gauge takes a sample about once a minute and repeats it in between, so
 * a second opinion is one that comes at least a minute later. */
#define _GNU_SOURCE
#include "internal.h"
#include "client.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
    LOW = 15, CRITICAL = 5, EMPTY = 2,  /* percent */
    RECOVERED = 3,                      /* above the limit before a warning goes away */
    JUMP = 5, JUMP_EACH_MS = 180000,    /* believable step: 5 percent, and 1 more per 3 minutes */
    FLOOR_UV = 3300000,                 /* 0.1 V below the cell's design minimum */
    FLOOR_CLEAR_UV = 3400000,
    SANE_MIN_UV = 2500000, SANE_MAX_UV = 5000000,
    CONFIRM_MS = 60000, WARN_MS = 30000,
    WORST_S = 360,                      /* one percent in six minutes is more than sleep ever took */
    OFTEN_S = 1800, SELDOM_S = 10800
};

struct reading { bool battery, cable_known, cable; int percent, microvolts, deci_c; char status[16], level[16], health[16]; };

static int shown = DEVICE_UNKNOWN, suspect, microvolts = DEVICE_UNKNOWN;
static uint64_t shown_at, suspect_since, drained_since, empty_since; /* 0: not at the moment */
static sd_event_source *warning;

/* Includes time asleep: a phone that wakes for a few seconds an hour must
 * still believe what the battery lost in between. */
static uint64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);
    return ((uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000) * hurry + 1;
}

static int supply(struct device *d, const char *path, const char *name, void *data)
{
    struct reading *r = data;
    char file[600], text[32];
    (void)name;
    snprintf(file, sizeof file, "%s/type", path);
    if (attr_read(d, file, text, sizeof text) < 0) return 0;
    if (strcmp(text, "Battery")) {
        snprintf(file, sizeof file, "%s/online", path);
        int online = attr_int(d, file, DEVICE_UNKNOWN);
        if (online >= 0) r->cable_known = true;
        if (online > 0) r->cable = true;
        return 0;
    }
    /* A Bluetooth headset's battery is listed here too. */
    snprintf(file, sizeof file, "%s/scope", path);
    if (r->battery || (!attr_read(d, file, text, sizeof text) && !strcmp(text, "Device"))) return 0;
    r->battery = true;
    snprintf(file, sizeof file, "%s/capacity", path);
    r->percent = attr_int(d, file, DEVICE_UNKNOWN);
    if (r->percent < 0 || r->percent > 100) r->percent = DEVICE_UNKNOWN;
    snprintf(file, sizeof file, "%s/voltage_now", path);
    r->microvolts = attr_int(d, file, DEVICE_UNKNOWN);
    if (r->microvolts < SANE_MIN_UV || r->microvolts > SANE_MAX_UV) r->microvolts = DEVICE_UNKNOWN;
    snprintf(file, sizeof file, "%s/temp", path);
    r->deci_c = attr_int(d, file, DEVICE_UNKNOWN);
    snprintf(file, sizeof file, "%s/status", path);
    attr_read(d, file, r->status, sizeof r->status);
    snprintf(file, sizeof file, "%s/capacity_level", path);
    attr_read(d, file, r->level, sizeof r->level);
    snprintf(file, sizeof file, "%s/health", path);
    attr_read(d, file, r->health, sizeof r->health);
    return 0;
}

static bool near(int a, int b, uint64_t elapsed)
{
    return a == b || (a >= 0 && b >= 0 && (unsigned)abs(a - b) <= JUMP + elapsed / JUMP_EACH_MS);
}

/* One odd reading changes nothing. Much the same again a minute later does. */
static void settle(int percent)
{
    uint64_t now = now_ms();
    if (shown != DEVICE_UNKNOWN && !near(percent, shown, now - shown_at)) {
        if (!suspect_since || !near(percent, suspect, 0)) {
            suspect_since = now;
            suspect = percent;
        }
        if (now - suspect_since < CONFIRM_MS) return;
    }
    shown = percent;
    shown_at = now;
    suspect_since = 0;
}

static int latch(struct device *d, const char *key, int limit, bool powered)
{
    if (powered) return 0;
    if (shown == DEVICE_UNKNOWN) return DEVICE_UNKNOWN;
    return shown <= limit || (shown < limit + RECOVERED && state_get(d, key) == 1);
}

static int warned(sd_event_source *source, uint64_t now, void *data)
{
    (void)source; (void)now;
    battery_refresh(data);
    return 0;
}

void battery_refresh(struct device *d)
{
    struct reading r = {.percent = DEVICE_UNKNOWN, .microvolts = DEVICE_UNKNOWN, .deci_c = DEVICE_UNKNOWN};
    class_each(d, "class/power_supply", supply, &r);
    settle(r.percent);

    /* "Not charging" means a cable without a current into the cell: the
     * battery still runs down, so that counts as not charging. */
    int full = *r.status ? !strcmp(r.status, "Full") : DEVICE_UNKNOWN;
    int charging = *r.status && strcmp(r.status, "Unknown") ? !strcmp(r.status, "Charging") :
                   r.cable_known ? r.cable : DEVICE_UNKNOWN;
    if (r.cable_known && !r.cable) charging = full = 0;
    bool powered = charging == 1 || full == 1;

    /* The gauge has no voltage while the load changes. Go by the last one. */
    if (r.microvolts != DEVICE_UNKNOWN || powered) microvolts = r.microvolts;
    bool flat = microvolts > 0 && microvolts < (empty_since ? FLOOR_CLEAR_UV : FLOOR_UV);
    /* A call, perhaps to an ambulance, goes on until the voltage gives in. */
    bool spent = ((shown >= 0 && shown <= EMPTY) || !strcmp(r.level, "Critical")) &&
                 state_get(d, "call_audio") != 1;
    uint64_t now = now_ms();
    if (!r.battery || powered || (!flat && !spent)) {
        if (empty_since) note("battery: power off called off");
        drained_since = empty_since = 0;
        timer_stop(warning);
    } else if (!drained_since) {
        drained_since = now;
    } else if (!empty_since && now - drained_since >= CONFIRM_MS) {
        note("battery empty: %d %%, %d mV. Power off in 30 s", shown, microvolts / 1000);
        empty_since = now;
        timer_arm(d, &warning, WARN_MS, warned);
    } else if (empty_since && now - empty_since >= WARN_MS) {
        int rc = power_down(d, "poweroff");
        if (rc < 0 && rc != -EALREADY) note("power off: %s", strerror(-rc));
        timer_arm(d, &warning, WARN_MS, warned);    /* again if it did not happen */
    }

    state_int(d, "battery", shown);
    state_int(d, "battery_mv", microvolts == DEVICE_UNKNOWN ? DEVICE_UNKNOWN : microvolts / 1000);
    state_int(d, "battery_deci_c", r.deci_c);
    state_int(d, "charging", charging);
    state_int(d, "full", full);
    state_int(d, "charge_stop", !*r.health ? DEVICE_UNKNOWN : !r.cable ? 0 :
              !strcmp(r.health, "Overheat") ? 2 : !strcmp(r.health, "Cold") ? 1 : 0);
    state_int(d, "cable", r.cable_known ? r.cable : DEVICE_UNKNOWN);
    state_int(d, "battery_low", latch(d, "battery_low", LOW, powered));
    state_int(d, "battery_critical", latch(d, "battery_critical", CRITICAL, powered));
    state_int(d, "battery_empty", r.battery ? empty_since != 0 : DEVICE_UNKNOWN);
}

/* Nobody watches the battery of a phone asleep. Without a look now and then it
 * would run down to where the PMIC cuts the power, with no warning before. */
unsigned battery_next_look(void)
{
    if (shown == DEVICE_UNKNOWN && microvolts == DEVICE_UNKNOWN) return 0;
    if (drained_since) return 2 * CONFIRM_MS / 1000;
    if (shown == DEVICE_UNKNOWN) return OFTEN_S;
    if (shown <= CRITICAL) return OFTEN_S / 3;
    unsigned spare = shown > LOW ? (unsigned)(shown - LOW) * WORST_S : 0;
    return spare < OFTEN_S ? OFTEN_S : spare < SELDOM_S ? spare : SELDOM_S;
}

int battery_start(struct device *d)
{
    battery_refresh(d);
    return 0;
}
