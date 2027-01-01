#ifndef OPENFLIP_POWER_H
#define OPENFLIP_POWER_H

#include <limits.h>

/* All properties are independent. Missing, malformed and unsupported values
 * use the same sentinel, including "present" when the BMS doesn't expose it. */
#define POWER_UNKNOWN INT_MIN
enum { POWER_CHARGING = 1, POWER_DISCHARGING, POWER_NOT_CHARGING, POWER_FULL };
enum { POWER_REPORT_SIZE = 144 };

struct power_snapshot {
    int present, status, capacity;       /* 0/1, status above, driver percent */
    int voltage_uv, ocv_uv, charge_uah;  /* measured voltage, open circuit, charge */
    int current_ua, temp_deci_c;         /* signed battery readings */
    int usb_online, limit_ua;            /* 0/1, charger setting, not measured current */
};

struct power_snapshot power_read(void);
/* Emits OPENFLIP_POWER followed by the ten decimal fields in declaration
 * order and LF. Returns the character count, excluding the terminating NUL. */
int power_report(char line[POWER_REPORT_SIZE], const struct power_snapshot *snapshot);

#endif
