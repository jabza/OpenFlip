/* SPDX-License-Identifier: GPL-2.0-only */
/* TA-1168 voltage conversion. No charger configuration. */
#ifndef OPENFLIP_BMS_H
#define OPENFLIP_BMS_H
#ifdef __KERNEL__
#include <linux/devm-helpers.h>
#include <linux/math64.h>
#include <linux/iio/consumer.h>
#include <linux/iio/iio.h>
#include <linux/mutex.h>
#endif

struct openflip_bms_sample {
	unsigned int seq, source, width_us;
	unsigned long long start_ns;
	int raw, vb, lo, hi, estimate_uv, vadc_uv;
};

enum { OF_BMS_BOOT, OF_BMS_FIFO, OF_BMS_INVALID, OF_BMS_PENDING, OF_BMS_ADC };

/* The range native/power.h accepts. The charger stops at 4.375 V. */
enum { OF_BMS_MIN_UV = 3400000, OF_BMS_MAX_UV = 4405000 };

/* The gauge reports every 53-54 s, but it can fall silent near the end of a
 * charge. After this long, measure VBAT_SNS through the ADC instead. */
enum { OF_BMS_QUIET_MS = 60000, OF_BMS_RETRY_MS = 1000 };

/* Wall time includes scheduling and IIO contention. Allow one interval
 * of the separate 1 Hz VBAT monitor to complete a reference capture.
 * Both channels must still pass all range and consistency checks. */
enum { OF_BMS_CAPTURE_US = 1000000 };

/* Qualcomm's qpnp-vm-bms.c, before its separate temperature compensation.
 * The BMS already removed 0x6000. Keep both integer truncation stages.
 * Never feed the upstream raw * 300 value into this calculation. */
static inline int openflip_bms_div(long long n, int d)
{
#ifdef __KERNEL__
	return div_s64(n, d);
#else
	return (int)(n / d);
#endif
}

static inline int openflip_bms_convert(struct openflip_bms_sample *s)
{
	int ref_lo, ref_hi, input, span;

	s->estimate_uv = 0;
	s->vadc_uv = 0;
	if (s->lo <= 0x6000 || s->hi >= 0xa800 || s->lo >= s->hi ||
	    s->vb <= s->lo || s->vb >= 0xa800 ||
	    s->raw <= s->lo - 0x6000 || s->raw >= 0x4800)
		return 0;
	/* Nominal spacing is 6400 counts. Reject grossly malformed references
	 * before division. This is a sanity check, not a calibration tolerance. */
	span = s->hi - s->lo;
	if (span < 3200 || span > 9600)
		return 0;
	ref_lo = (s->lo - 0x6000) * 97656 / 1000;
	ref_hi = (s->hi - 0x6000) * 97656 / 1000;
	input = s->raw * 97656 / 1000;
	s->estimate_uv = 3 * (625000 + openflip_bms_div(
		625000LL * (input - ref_lo), ref_hi - ref_lo));
	/* Direct VBAT_SNS follows the existing two-point VADC diagnostic. */
	s->vadc_uv = 3 * (625000 + openflip_bms_div(625000LL * (s->vb - s->lo), span));
	return 1;
}

/* Constrain both reference codes as well as their nominal 6400-count
 * spacing. A common offset could move both channels together. */
static inline int openflip_bms_references(const struct openflip_bms_sample *s)
{
	int span = s->hi - s->lo;

	return s->lo >= 30976 - 320 && s->lo <= 30976 + 320 &&
	       s->hi >= 37376 - 320 && s->hi <= 37376 + 320 &&
	       span >= 6080 && span <= 6720;
}

/* Return microvolts, or zero for unavailable data. Never substitute the
 * nominal multiplier for a failed FIFO conversion. Retain the boot OCV
 * until the first FIFO IRQ, with the same freshness bound as live data.
 * The OCV predates the ADC reads, so it takes their references but is not
 * compared with their VBAT. Without good references it keeps the nominal
 * multiplier, which reads higher. */
static inline int openflip_bms_reading(const struct openflip_bms_sample *s,
				      unsigned long long age_ms)
{
	long long numerator;
	int span, delta;

	/* The handset gave a FIFO update every 53-54 s. */
	if (age_ms >= 90000 || s->raw <= 0 || s->raw >= 0x4800)
		return 0;
	if (s->source == OF_BMS_BOOT)
		return s->estimate_uv > 0 && openflip_bms_references(s) ?
			s->estimate_uv : s->raw * 300;
	if ((s->source != OF_BMS_FIFO && s->source != OF_BMS_ADC) ||
	    !s->width_us || s->width_us > OF_BMS_CAPTURE_US ||
	    s->estimate_uv <= 0 || s->vadc_uv <= 0)
		return 0;
	if (!openflip_bms_references(s))
		return 0;
	span = s->hi - s->lo;
	/* Preserve an out-of-range BMS indication. A conflicting or out-of-
	 * range ADC makes an otherwise normal BMS value unusable. */
	if (s->estimate_uv < OF_BMS_MIN_UV || s->estimate_uv > OF_BMS_MAX_UV)
		return s->estimate_uv;
	numerator = 1875000LL * (span + s->vb - s->lo);
	delta = s->estimate_uv - s->vadc_uv;
	if (numerator < (long long)OF_BMS_MIN_UV * span ||
	    numerator > (long long)OF_BMS_MAX_UV * span ||
	    delta < -25000 || delta > 25000)
		return 0;
	return s->estimate_uv;
}

#ifdef __KERNEL__
struct openflip_bms {
	struct mutex lock;
	struct openflip_bms_sample sample;
	struct device *dev;
	struct delayed_work quiet;
};
#endif
#endif
