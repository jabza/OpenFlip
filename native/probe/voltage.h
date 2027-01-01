#ifndef OPENFLIP_VOLTAGE_H
#define OPENFLIP_VOLTAGE_H

enum voltage_status {
    VOLT_OK, VOLT_NO_ADC, VOLT_RANGE, VOLT_USB_ON, VOLT_USB_UNKNOWN,
    VOLT_NO_BMS, VOLT_BMS_CHANGED
};
struct power_snapshot;
/* The optional snapshot is from the same supply check as the sample.
 * Only VOLT_OK produces a usable comparison record. */
int voltage_record(char line[64], struct power_snapshot *snapshot);
#ifdef OPENFLIP_WEB_RAM
int web_voltage(char line[64], struct power_snapshot *snapshot);
enum { BMS_RECORD_SIZE = 128 };
/* Optional cached diagnostic. Never supplies the voltage used by web_voltage. */
void web_bms_record(char line[BMS_RECORD_SIZE], const struct power_snapshot *snapshot);
#endif

#endif
