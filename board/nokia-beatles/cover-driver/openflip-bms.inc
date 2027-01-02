// SPDX-License-Identifier: GPL-2.0-only
/* Only the Wi-Fi RAM tree wires up the ADC. Both voltage_now and health
 * read the same published snapshot. No IIO conversions in the getter. */
static int openflip_bms_now(struct pm8916_bms_vm_battery *bat)
{
	struct openflip_bms *d = &bat->diag;
	struct openflip_bms_sample s;

	if (!d->dev)
		return READ_ONCE(bat->vbat_now);
	mutex_lock(&d->lock);
	s = d->sample;
	mutex_unlock(&d->lock);
	return openflip_bms_reading(&s, div_u64(ktime_get_boottime_ns() - s.start_ns,
						NSEC_PER_MSEC));
}

static ssize_t openflip_sample_show(struct device *dev,
				    struct device_attribute *attr, char *buf)
{
	struct pm8916_bms_vm_battery *bat = power_supply_get_drvdata(dev_get_drvdata(dev));
	struct openflip_bms *d = &bat->diag;
	struct openflip_bms_sample s;
	u64 age;

	mutex_lock(&d->lock);
	s = d->sample;
	mutex_unlock(&d->lock);
	age = div_u64(ktime_get_boottime_ns() - s.start_ns, NSEC_PER_MSEC);
	return sysfs_emit(buf, "%u %u %u %u %d %d %d %d %d %d\n",
			  s.seq, s.source, (u32)min_t(u64, age, U32_MAX), s.width_us,
			  s.raw, s.vb, s.lo, s.hi, s.estimate_uv, s.vadc_uv);
}
static DEVICE_ATTR_RO(openflip_sample);

static struct attribute *openflip_bms_attrs[] = {
	&dev_attr_openflip_sample.attr, NULL,
};
ATTRIBUTE_GROUPS(openflip_bms);

static void openflip_bms_watch(struct openflip_bms *d, unsigned int ms)
{
	/* Freezable, so no ADC read can run while the phone is suspended. */
	mod_delayed_work(system_freezable_wq, &d->quiet, msecs_to_jiffies(ms));
}

/* Read both references and VBAT, then convert the code already in the sample,
 * or VBAT itself if the gauge is silent. False leaves it without an estimate. */
static bool openflip_bms_capture(struct device *dev, struct openflip_bms_sample *s,
				 bool direct)
{
	struct iio_channel *ch = iio_channel_get_all(dev);
	bool ok;

	if (IS_ERR(ch))
		return false;
	ok = ch[0].indio_dev && ch[1].indio_dev && ch[2].indio_dev &&
	     !ch[3].indio_dev && ch[0].indio_dev == ch[1].indio_dev &&
	     ch[0].indio_dev == ch[2].indio_dev &&
	     ch[0].channel->channel == 9 && ch[1].channel->channel == 6 &&
	     ch[2].channel->channel == 10 &&
	     iio_read_channel_raw(ch, &s->lo) >= 0 &&
	     iio_read_channel_raw(ch + 1, &s->vb) >= 0 &&
	     iio_read_channel_raw(ch + 2, &s->hi) >= 0;
	if (ok && direct)
		s->raw = s->vb - 0x6000;
	ok = ok && openflip_bms_convert(s);
	iio_channel_release_all(ch);
	return ok;
}

static void openflip_bms_direct(struct work_struct *work);

static void openflip_bms_init(struct pm8916_bms_vm_battery *bat,
			      struct power_supply_config *cfg, unsigned int raw)
{
	struct openflip_bms *d = &bat->diag;

	if (!device_property_present(bat->dev, "io-channels") ||
	    devm_delayed_work_autocancel(bat->dev, &d->quiet, openflip_bms_direct))
		return;
	mutex_init(&d->lock);
	d->dev = bat->dev;
	cfg->attr_grp = openflip_bms_groups;
	d->sample.start_ns = ktime_get_boottime_ns();
	d->sample.raw = raw;
	d->sample.source = OF_BMS_BOOT;
	if (!openflip_bms_capture(bat->dev, &d->sample, false))
		dev_warn(bat->dev, "OpenFlip boot voltage is not calibrated\n");
	openflip_bms_watch(d, OF_BMS_QUIET_MS);
	dev_info(bat->dev, "OpenFlip reference-calibrated FIFO voltage\n");
}

static void openflip_bms_invalidate(struct openflip_bms *d)
{
	if (!d->dev)
		return;
	mutex_lock(&d->lock);
	d->sample = (struct openflip_bms_sample) {
		.seq = d->sample.seq + 1, .source = OF_BMS_INVALID,
		.start_ns = ktime_get_boottime_ns(),
	};
	mutex_unlock(&d->lock);
	openflip_bms_watch(d, OF_BMS_RETRY_MS);
}

/* Keep the previous complete sample visible during the brief IIO reads.
 * Publish only a complete or invalid sample. Suspend cancels a pending update. */
static void openflip_bms_publish(struct openflip_bms *d, int raw, unsigned int source)
{
	struct openflip_bms_sample s = { .raw = raw, .source = OF_BMS_INVALID };

	if (!d->dev)
		return;
	s.start_ns = ktime_get_boottime_ns();
	mutex_lock(&d->lock);
	s.seq = d->sample.seq;
	mutex_unlock(&d->lock);

	/* A failed acquisition invalidates the previous sample. */
	if (openflip_bms_capture(d->dev, &s, source == OF_BMS_ADC))
		s.source = source;
	s.width_us = min_t(u64, div_u64(ktime_get_boottime_ns() - s.start_ns,
					   NSEC_PER_USEC), U32_MAX);
	mutex_lock(&d->lock);
	if (s.seq == d->sample.seq) {
		s.seq++;
		d->sample = s;
	}
	mutex_unlock(&d->lock);
	openflip_bms_watch(d, OF_BMS_QUIET_MS);
}

static void openflip_bms_refresh(struct openflip_bms *d, int raw)
{
	openflip_bms_publish(d, raw, OF_BMS_FIFO);
}

static void openflip_bms_direct(struct work_struct *work)
{
	openflip_bms_publish(container_of(to_delayed_work(work), struct openflip_bms, quiet),
			     0, OF_BMS_ADC);
}
