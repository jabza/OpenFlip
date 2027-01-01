/* Standalone diagnostic. Read the same PMIC via VM-BMS and VADC. This
 * produces raw comparison data only and does not authorise a powered run. */
#define _POSIX_C_SOURCE 200809L
#include "../power.h"
#include "voltage.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef VADC_ROOT
#define VADC_ROOT "/sys/bus/iio/devices"
#endif

static bool attr(int dir, const char *name, char data[32])
{
    int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return false;
    ssize_t n = read(fd, data, 32);
    close(fd);
    if (n < 2 || n >= 32 || data[n - 1] != '\n' || memchr(data, 0, n)) return false;
    data[n - 1] = 0;
    return true;
}

static bool match(int fd, const char *name, const char *expected)
{
    char data[32];
    return attr(fd, name, data) && !strcmp(data, expected);
}

static int find_adc(void)
{
    DIR *bus = opendir(VADC_ROOT);
    if (!bus) return -1;
    int result = -1;
    struct dirent *item;
    while ((item = readdir(bus))) {
        if (strncmp(item->d_name, "iio:device", 10)) continue;
        int fd = openat(dirfd(bus), item->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd < 0) continue;
        if (!match(fd, "in_voltage6_label", "VBAT_SNS") ||
            !match(fd, "in_voltage9_label", "REF_625MV") ||
            !match(fd, "in_voltage10_label", "REF_1250MV") ||
            !match(fd, "in_voltage14_label", "GND_REF") ||
            !match(fd, "in_voltage15_label", "VDD_VADC")) {
            close(fd);
            continue;
        }
        if (result >= 0) {
            close(result);
            close(fd);
            result = -1;
            break;
        }
        result = fd;
    }
    closedir(bus);
    return result;
}

static int sample(int fd, const char *name)
{
    char data[32];
    if (!attr(fd, name, data) || strlen(data) != 5 || strspn(data, "0123456789") != 5) return -1;
    int value = (int)strtol(data, NULL, 10);
    return value > 0x6000 && value < 0xa800 ? value : -1;
}

static int check_supply(const struct power_snapshot *p)
{
    if (p->present == 0 || p->voltage_uv == POWER_UNKNOWN) return VOLT_NO_BMS;
    if (p->voltage_uv < BATTERY_MIN_UV || power_above_design(p)) return VOLT_RANGE;
#ifdef OPENFLIP_VADC_SCREEN
    if (p->usb_online != 0) return p->usb_online == 1 ? VOLT_USB_ON : VOLT_USB_UNKNOWN;
#endif
    return VOLT_OK;
}

int voltage_record(char line[64], struct power_snapshot *snapshot)
{
    line[0] = 0;
    struct power_snapshot before = power_read();
    if (snapshot) *snapshot = before;
    int status = check_supply(&before);
    if (status) return status;
    int fd = find_adc();
    if (fd < 0) return VOLT_NO_ADC;
    int lo = sample(fd, "in_voltage9_raw");
    int vb = sample(fd, "in_voltage6_raw");
    int hi = sample(fd, "in_voltage10_raw");
    close(fd);
    struct power_snapshot after = power_read();
    if (snapshot) *snapshot = after;
    status = check_supply(&after);
    if (status) return status;
    if (lo < 0 || hi <= lo || vb < 0) return VOLT_NO_ADC;
#ifdef OPENFLIP_WIFI
    // The reference-aware kernel reports actual microvolts. The live
    // VBAT_SNS check below still runs for every sample, including boot.
    if (lo < 30656 || lo > 31296 || hi < 37056 || hi > 37696 ||
        hi - lo < 6080 || hi - lo > 6720) return VOLT_NO_ADC;
#else
    if (before.voltage_uv % 300) return VOLT_NO_ADC;
#endif
    // Compare before division, using the 1:3 divider and both references.
    // No adjusted reading may suppress a high indication on either route.
    long long span = hi - lo;
    long long uv_times_span = 1875000LL * (span + vb - lo);
    if (uv_times_span < BATTERY_MIN_UV * span || uv_times_span > BATTERY_MAX_UV * span) return VOLT_RANGE;
    if (before.usb_online != after.usb_online) return VOLT_USB_UNKNOWN;
    if (before.voltage_uv != after.voltage_uv) return VOLT_BMS_CHANGED;
#ifdef OPENFLIP_WIFI
    // Legacy logs infer a sensor count by dividing field one by 300.
    snprintf(line, 64, "OPENFLIP_VADC_LIVE %d %d %d %d", before.voltage_uv, vb, lo, hi);
#else
    snprintf(line, 64, "OPENFLIP_VADC %d %d %d %d", before.voltage_uv, vb, lo, hi);
#endif
    return VOLT_OK;
}

#ifdef OPENFLIP_WEB_RAM
#ifndef POWER_SUPPLY_ROOT
#define POWER_SUPPLY_ROOT "/sys/class/power_supply"
#endif

void web_bms_record(char line[BMS_RECORD_SIZE], const struct power_snapshot *snapshot)
{
    line[0] = 0;
#ifdef OPENFLIP_WIFI
    // This attribute only copies the most recent kernel snapshot. No ADC
    // read, retry or wait for a refresh on the power-stop path.
    int fd = open(POWER_SUPPLY_ROOT "/pm8916-bms-vm/openflip_sample",
                  O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return;
    char data[112];
    ssize_t n = read(fd, data, sizeof data);
    close(fd);
    if (n <= 0 || n >= (ssize_t)sizeof data || data[n-1] != '\n' || memchr(data, 0, n)) return;
    data[n] = 0;
    // Only accept the known numerical format. Do not attach a different
    // FIFO event if an update raced the preceding voltage_now read.
    const char *pos = data;
    unsigned long values[10];
    for (int i = 0; i < 10; ++i) {
        size_t len = strspn(pos, "0123456789");
        if (!len || len > 10 || pos[len] != (i == 9 ? '\n' : ' ')) return;
        values[i] = strtoul(pos, NULL, 10);
        pos += len + 1;
    }
    if (*pos || values[1] > 4 || values[4] > 65535) return;
    if (values[1] == 0 && (int)(values[4] * 300) != snapshot->voltage_uv &&
        values[8] != (unsigned long)snapshot->voltage_uv) return;
    if ((values[1] == 1 || values[1] == 4) && snapshot->voltage_uv != POWER_UNKNOWN &&
        values[8] != (unsigned long)snapshot->voltage_uv) return;
    snprintf(line, BMS_RECORD_SIZE, "OPENFLIP_BMS %s", data);
#else
    (void)snapshot;
#endif
}

int web_voltage(char line[64], struct power_snapshot *snapshot)
{
    int status = voltage_record(line, snapshot);
    // A FIFO refresh can straddle the reference reads. Never retry a warning.
    if (status == VOLT_BMS_CHANGED) status = voltage_record(line, snapshot);
    if (!status && snapshot->usb_online == POWER_UNKNOWN) return VOLT_USB_UNKNOWN;
    return status;
}
#elif !defined(OPENFLIP_VADC_SCREEN)
int main(void)
{
    char line[64];
    int status = voltage_record(line, NULL);
    if (status == VOLT_OK) {
        puts(line);
        return 0;
    }
    return status == VOLT_RANGE || status == VOLT_NO_BMS ? 2 : 1;
}
#endif
