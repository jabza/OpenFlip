#ifndef OPENFLIP_POWER_H
#define OPENFLIP_POWER_H

#include <limits.h>
#include <stdbool.h>

/* All properties are independent. Missing, malformed and unsupported values
 * use the same sentinel, including "present" when the BMS doesn't expose it. */
#define POWER_UNKNOWN INT_MIN
enum { POWER_CHARGING = 1, POWER_DISCHARGING, POWER_NOT_CHARGING, POWER_FULL };
enum { POWER_REPORT_SIZE = 144 };
/* The range every OpenFlip build accepts. The cell's design maximum is 4.400 V.
 * The first reading after boot is uncorrected and reads high on a full battery,
 * so allow 5 mV more. Nothing here configures the charger, which stops lower. */
enum { BATTERY_MIN_UV = 3400000, BATTERY_MAX_UV = 4405000 };

struct power_snapshot {
    int present, status, capacity;       /* 0/1, status above, driver percent */
    int voltage_uv, ocv_uv, charge_uah;  /* measured voltage, open circuit, charge */
    int current_ua, temp_deci_c;         /* signed battery readings */
    int usb_online, limit_ua;            /* 0/1, charger setting, not measured current */
    int limit_uv;                       /* LBC voltage setting, display only */
};

/* Twelve header cells including "TRIAL ". Device Info has 22 cells per row. */
struct power_display {
    char badge[7], battery[23], source[23], limits[23];
    bool above_design;
};

bool power_above_design(const struct power_snapshot *snapshot);
struct power_display power_format(const struct power_snapshot *snapshot);
struct power_snapshot power_read(void);
/* Emits OPENFLIP_POWER followed by the first ten decimal fields in declaration
 * order and LF. The USB protocol ends at limit_ua. Returns the character count
 * excluding the terminating NUL. */
int power_report(char line[POWER_REPORT_SIZE], const struct power_snapshot *snapshot);

#endif
