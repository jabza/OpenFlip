/* SPDX-License-Identifier: GPL-2.0 */
/* Private built-in gpio_keys.c extension. Read the owner's descriptors.
 * Do not use input_dev->sw: a failed GPIO read leaves that cache unchanged.
 * Lock order is panel route_lock -> hall_lock, never the reverse. */
u64 openflip_beatles_hall(void);

static DEFINE_MUTEX(hall_lock);
static struct {
	struct device *owner;
	struct gpio_desc *lid, *slide;
	atomic_t epoch;
	bool suspended;
} hall;

/* Invalidate even if the contacts bounce back before the next sample.
 * IRQ context only bumps the generation and never touches the panel. */
static void hall_irq(struct device *dev, unsigned int type)
{
	if (type == EV_SW && READ_ONCE(hall.owner) == dev)
		atomic_inc(&hall.epoch);
}

/* Zero means there is no verified closure. Require two valid logical reads,
 * but either active-low Hall switch may indicate closure on the TA-1168. */
u64 openflip_beatles_hall(void)
{
	u64 token = 0;

	mutex_lock(&hall_lock);
	if (hall.owner && !hall.suspended) {
		unsigned int epoch = atomic_read_acquire(&hall.epoch);
		int lid = gpiod_get_value_cansleep(hall.lid);
		int slide = gpiod_get_value_cansleep(hall.slide);

		smp_mb();
		if (epoch == (unsigned int)atomic_read(&hall.epoch) &&
		    (unsigned int)lid <= 1 && (unsigned int)slide <= 1 && (lid || slide))
			token = ((u64)epoch << 2) | (slide << 1) | lid;
	}
	mutex_unlock(&hall_lock);
	return token;
}

static void hall_pause(struct device *dev, bool suspended)
{
	mutex_lock(&hall_lock);
	if (hall.owner == dev) {
		hall.suspended = suspended;
		atomic_inc(&hall.epoch);
	}
	mutex_unlock(&hall_lock);
}

/* The action is registered after every GPIO acquisition, so it runs first. */
static void hall_detach(void *dev)
{
	mutex_lock(&hall_lock);
	if (hall.owner == dev) {
		WRITE_ONCE(hall.owner, NULL);
		hall.lid = hall.slide = NULL;
		atomic_inc(&hall.epoch);
	}
	mutex_unlock(&hall_lock);
}

static bool hall_pin(struct device_node *np, u32 line)
{
	struct device_node *tlmm;
	struct of_phandle_args args;
	bool valid;

	if (!np || of_count_phandle_with_args(np, "gpios", "#gpio-cells") != 1 ||
	    of_parse_phandle_with_args(np, "gpios", "#gpio-cells", 0, &args))
		return false;
	tlmm = of_find_node_by_path("/soc@0/pinctrl@1000000");
	valid = args.np == tlmm && of_device_is_compatible(tlmm, "qcom,msm8909-tlmm") &&
		args.args_count == 2 && args.args[0] == line && args.args[1] == 1;
	of_node_put(tlmm);
	of_node_put(args.np);
	return valid;
}

static void hall_attach(struct device *dev, struct gpio_keys_drvdata *ddata)
{
	struct gpio_desc *lid = NULL, *slide = NULL;
	struct device_node *np;
	const char *first;
	unsigned int i = 0;
	bool enabled;

	if (dev_get_platdata(dev) || !dev->of_node || ddata->pdata->nbuttons != 4 ||
	    of_property_read_string(of_root, "compatible", &first) ||
	    strcmp(first, "nokia,beatles"))
		return;
	np = of_find_node_by_path("/gpio-keys");
	enabled = np == dev->of_node && of_device_is_compatible(np, "gpio-keys");
	of_node_put(np);
	if (!enabled)
		return;
	np = of_find_node_by_path("/soc@0/spi@78b9000/display@0");
	enabled = np && of_property_present(np, "nokia,cover-select-gpios") &&
		of_property_present(np, "nokia,cover-reset-gpios");
	of_node_put(np);
	if (!enabled)
		return;

	/* Same child iterator and order as gpio_keys_probe(). No new GPIO users. */
	device_for_each_child_node_scoped(dev, child) {
		const struct gpio_button_data *key;

		if (i >= 4)
			return;
		key = &ddata->data[i++];
		if (key->button->type != EV_SW)
			continue;
		np = to_of_node(child);
		if (!np || !key->gpiod || key->button->can_disable || !gpiod_is_active_low(key->gpiod))
			return;
		if (!lid && key->button->code == SW_LID && of_node_name_eq(np, "hall-lid-closed") &&
		    hall_pin(np, 92))
			lid = key->gpiod;
		else if (!slide && key->button->code == SW_KEYPAD_SLIDE &&
			 of_node_name_eq(np, "hall-lid-open") && hall_pin(np, 36))
			slide = key->gpiod;
		else
			return;
	}
	if (i != 4 || !lid || !slide || devm_add_action(dev, hall_detach, dev))
		return;
	mutex_lock(&hall_lock);
	WRITE_ONCE(hall.owner, dev);
	hall.lid = lid;
	hall.slide = slide;
	hall.suspended = false;
	atomic_inc(&hall.epoch);
	mutex_unlock(&hall_lock);
}
