/* TA-1168 read-only telemetry. No voltage-to-percentage estimates or
 * inference of charging from a USB connection. */
#define _POSIX_C_SOURCE 200809L
#include "power.h"
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef POWER_SUPPLY_ROOT
#define POWER_SUPPLY_ROOT "/sys/class/power_supply"
#endif

_Static_assert(INT_MIN == -2147483647 - 1, "USB power report requires 32-bit int");
enum { VALUE_SIZE = 32 };

/* TA-1168 simple-battery design bounds and pm8916_lbc.c setting increments.
 * These validate display values only. Nothing here configures the charger. */
enum {
    BATTERY_MIN_UV = 3400000, BATTERY_MAX_UV = 4400000,
    LBC_MIN_UV = 4000000, LBC_MAX_UV = 4775000, LBC_STEP_UV = 25000,
    LBC_STEP_UA = 90000, LBC_MAX_UA = 1440000
};

/* The class entries themselves are symlinks. Only open the driver's known
 * attributes below them. A missing optional file differs from a bad read. */
static int attribute(int dir, const char *name, char value[VALUE_SIZE])
{
    int fd = openat(dir, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    ssize_t n;
    do n = read(fd, value, VALUE_SIZE); while (n < 0 && errno == EINTR);
    close(fd);
    if (n <= 0 || n == VALUE_SIZE || memchr(value, '\0', n)) return -1;
    if (value[n-1] == '\n') n--;
    value[n] = '\0';
    return n ? 1 : -1;
}

static int number(int dir, const char *name, int min, int max)
{
    char value[VALUE_SIZE], *end;
    if (attribute(dir, name, value) != 1 ||
        (value[0] != '-' && (value[0] < '0' || value[0] > '9'))) return POWER_UNKNOWN;
    errno = 0;
    long n = strtol(value, &end, 10);
    if (errno || *end || n < min || n > max) return POWER_UNKNOWN;
    return (int)n;
}

static int supply(int root, const char *name, const char *type, int *present)
{
    int dir = openat(root, name, O_RDONLY | O_CLOEXEC | O_DIRECTORY);
    if (dir < 0) return -1;
    char value[VALUE_SIZE];
    if (attribute(dir, "type", value) == 1 && !strcmp(value, type)) {
        int result = attribute(dir, "present", value);
        if (!result) return dir; /* PM8916 can omit this property. */
        if (result > 0 && !strcmp(value, "1")) {
            if (present) *present = 1;
            return dir;
        }
        if (result > 0 && !strcmp(value, "0") && present) *present = 0;
    }
    close(dir);
    return -1;
}

struct power_snapshot power_read(void)
{
    struct power_snapshot p = {
        .present = POWER_UNKNOWN, .status = POWER_UNKNOWN, .capacity = POWER_UNKNOWN,
        .voltage_uv = POWER_UNKNOWN, .ocv_uv = POWER_UNKNOWN, .charge_uah = POWER_UNKNOWN,
        .current_ua = POWER_UNKNOWN, .temp_deci_c = POWER_UNKNOWN,
        .usb_online = POWER_UNKNOWN, .limit_ua = POWER_UNKNOWN, .limit_uv = POWER_UNKNOWN
    };
    int root = open(POWER_SUPPLY_ROOT, O_RDONLY | O_CLOEXEC | O_DIRECTORY);
    if (root < 0) return p;
    int bat = supply(root, "pm8916-bms-vm", "Battery", &p.present);
    if (bat >= 0) {
        char status[VALUE_SIZE];
        if (attribute(bat, "status", status) == 1) {
            if (!strcmp(status, "Charging")) p.status = POWER_CHARGING;
            else if (!strcmp(status, "Discharging")) p.status = POWER_DISCHARGING;
            else if (!strcmp(status, "Not charging")) p.status = POWER_NOT_CHARGING;
            else if (!strcmp(status, "Full")) p.status = POWER_FULL;
        }
        p.capacity = number(bat, "capacity", 0, 100);
        p.voltage_uv = number(bat, "voltage_now", 1, INT_MAX);
        p.ocv_uv = number(bat, "voltage_ocv", 1, INT_MAX);
        p.charge_uah = number(bat, "charge_now", 0, INT_MAX);
        p.current_ua = number(bat, "current_now", INT_MIN+1, INT_MAX);
        p.temp_deci_c = number(bat, "temp", INT_MIN+1, INT_MAX);
        close(bat);
    }
    int usb = supply(root, "pm8916-lbc-chgr", "USB", NULL);
    if (usb >= 0) {
        p.usb_online = number(usb, "online", 0, 1);
        p.limit_ua = number(usb, "constant_charge_current", 0, INT_MAX);
        int limit = number(usb, "constant_charge_voltage_max", LBC_MIN_UV, LBC_MAX_UV);
        if (limit != POWER_UNKNOWN && (limit - LBC_MIN_UV) % LBC_STEP_UV == 0)
            p.limit_uv = limit;
        close(usb);
    }
    close(root);
    return p;
}

bool power_above_design(const struct power_snapshot *p)
{
    return p->voltage_uv > BATTERY_MAX_UV;
}

struct power_display power_format(const struct power_snapshot *p)
{
    struct power_display d = {0};
    d.above_design = power_above_design(p);
    if (d.above_design) {
        // Keep the raw sample visible to the monitor even when the measured
        // voltage contradicts the reported presence or percentage.
        strcpy(d.badge, "HIGH V");
        strcpy(d.battery, "Above design voltage");
    } else if (p->present == 0) {
        strcpy(d.badge, "NO BAT");
        strcpy(d.battery, "No battery");
    } else {
        char level[5] = "--%";
        bool percent = p->capacity >= 0 && p->capacity <= 100;
        if (percent) snprintf(level, sizeof level, "%u%%", (unsigned)p->capacity);
        strcpy(d.badge, percent ? level : "--");
        if (p->voltage_uv >= BATTERY_MIN_UV && p->voltage_uv <= BATTERY_MAX_UV) {
            unsigned uv = (unsigned)p->voltage_uv;
            unsigned cv = (uv + 5000) / 10000;
            if (!percent) snprintf(d.badge, sizeof d.badge, "%u.%02u V", cv / 100, cv % 100);
            snprintf(d.battery, sizeof d.battery, "Battery %s / %u mV", level, (uv + 500) / 1000);
        } else if (p->voltage_uv > 0)
            strcpy(d.battery, "Voltage out of range");
        else
            snprintf(d.battery, sizeof d.battery, "Battery %s / -- mV", level);
    }

    /* On 6.18 the BMS reports Charging from supply presence, without measuring
     * battery current. Prefer the LBC cable state and never infer a charge rate. */
    if (p->usb_online == 1) strcpy(d.source, "USB online");
    else if (p->usb_online == 0) strcpy(d.source, "USB offline");
    else if (p->present != 0 && p->status == POWER_CHARGING) strcpy(d.source, "External power");
    else strcpy(d.source, "USB unknown");

    unsigned ma = 0, mv = 0;
    if (p->limit_ua >= LBC_STEP_UA && p->limit_ua <= LBC_MAX_UA && p->limit_ua % LBC_STEP_UA == 0)
        ma = (unsigned)p->limit_ua / 1000;
    if (p->limit_uv >= LBC_MIN_UV && p->limit_uv <= LBC_MAX_UV &&
        (p->limit_uv - LBC_MIN_UV) % LBC_STEP_UV == 0)
        mv = (unsigned)p->limit_uv / 1000;
    if (ma && mv)
        snprintf(d.limits, sizeof d.limits, "Limit %umA / %umV", ma, mv);
    else if (ma)
        snprintf(d.limits, sizeof d.limits, "Charge limit %u mA", ma);
    else if (mv)
        snprintf(d.limits, sizeof d.limits, "Charge limit %u mV", mv);
    return d;
}

int power_report(char line[POWER_REPORT_SIZE], const struct power_snapshot *p)
{
    return snprintf(line, POWER_REPORT_SIZE,
                    "OPENFLIP_POWER %d %d %d %d %d %d %d %d %d %d\n",
                    p->present, p->status, p->capacity, p->voltage_uv, p->ocv_uv,
                    p->charge_uah, p->current_ua, p->temp_deci_c, p->usb_online, p->limit_ua);
}
