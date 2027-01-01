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
        .usb_online = POWER_UNKNOWN, .limit_ua = POWER_UNKNOWN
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
        close(usb);
    }
    close(root);
    return p;
}

int power_report(char line[POWER_REPORT_SIZE], const struct power_snapshot *p)
{
    return snprintf(line, POWER_REPORT_SIZE,
                    "OPENFLIP_POWER %d %d %d %d %d %d %d %d %d %d\n",
                    p->present, p->status, p->capacity, p->voltage_uv, p->ocv_uv,
                    p->charge_uah, p->current_ua, p->temp_deci_c, p->usb_online, p->limit_ua);
}
