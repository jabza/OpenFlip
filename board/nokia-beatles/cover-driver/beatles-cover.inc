/* SPDX-License-Identifier: GPL-2.0 */
/* Included only in the isolated 6.18.71 panel-mipi-dbi.c prototype. */
#include <crypto/sha2.h>
#include <linux/completion.h>
#include <linux/interrupt.h>
#include <linux/ktime.h>
#include <linux/miscdevice.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <drm/drm_damage_helper.h>
#include <drm/drm_framebuffer.h>
#include "openflip-cover.h"

#ifdef CONFIG_DEBUG_FS
#error The cover prototype must be the sole owner of DBI commands
#endif

/* Supplied only by the private built-in gpio_keys.c overlay. */
u64 openflip_beatles_hall(void);

#define MAIN_BYTES (240 * 320 * 2)

/* The main panel's SPI clock for pictures. Bananarchy saw 50 MHz disturb this
 * panel once the light's pulses got wide, above BRIGHT, so there is a speed for
 * each side of that. It looked clean on one phone: see docs/speed.md. The chip
 * makes 25, 33.3, 40 and 50 MHz and takes the next higher one. */
#define BRIGHT 10
static uint screen_hz = 50000000, screen_hz_bright = 50000000;
module_param(screen_hz, uint, 0644);
module_param(screen_hz_bright, uint, 0644);
MODULE_PARM_DESC(screen_hz, "SPI clock of the main panel up to brightness 10");
MODULE_PARM_DESC(screen_hz_bright, "SPI clock of the main panel above brightness 10");

/* The panel shows its memory 60 times a second whatever is being written, so a
 * picture that arrives meanwhile showed half old and half new, two or three
 * times over: what moves looked sheared. Now a picture starts once the refresh
 * has shown its first row. The refresh runs ahead of it, and the next one can't
 * catch up if the picture is over within two refreshes. A few rows far down are
 * sent at once, as they are finished before the refresh gets there.
 *
 * Both are measured, the time from one refresh to the next and what a picture
 * takes: this panel makes 62 a second and doesn't listen to 0xc6, which should
 * set their number, and the bus rests for two or three of its clocks behind
 * every word. A full picture has 31 ms, so only 50 MHz is quick enough. Else
 * the lowest rows can still show the seam. */
static bool screen_sync = true;
module_param(screen_sync, bool, 0644);
MODULE_PARM_DESC(screen_sync, "Send pictures in step with the main panel's refresh");

/* Two pixels to a word have half as many rests behind them. */
static bool screen_pairs = true;
static uint screen_us;
module_param(screen_pairs, bool, 0644);
module_param(screen_us, uint, 0444);
MODULE_PARM_DESC(screen_pairs, "Send the main panel two pixels in one SPI word");
MODULE_PARM_DESC(screen_us, "How long a full picture is on the bus, in microseconds");

#define SYNC_ROWS 80		/* fewer take a few milliseconds and don't wait */
#define SYNC_STALE_US 100	/* an edge from before the wait comes at once */
#define SYNC_MISSES 5
#define SYNC_START_US 300	/* from waking up to the first command */
#define SYNC_ROOM 10		/* rows that a picture starts behind the refresh */
#define PANEL_ROWS 344		/* of a refresh: 320, and a rest of 24 */
#define PANEL_FRAME_US 16050	/* until it was measured */

/* Behind a picture and before its light: one refresh shows it, and the glass
 * follows. Both panels are white without power or after a reset, and that could
 * be seen as a flash. */
#define SETTLE_MS 40

/* The main panel can sleep instead of losing its power. It keeps its picture,
 * needs no reset, and wakes up in about half the time. Settings that it got while
 * it slept turned the picture on its side, so they follow once it's awake. Off
 * until that was seen on a phone. */
#define NAP_MS 120		/* from falling asleep until it may wake up */
#define AWAKE_MS 120		/* from there until it listens again */
static bool screen_nap;
module_param(screen_nap, bool, 0644);
MODULE_PARM_DESC(screen_nap, "Leave the main panel its power while it's off");

struct beatles_cover {
	struct mipi_dbi_dev *panel;
	struct panel_mipi_dbi_commands *inner, *outer;
	struct gpio_desc *mux, *reset;
	struct miscdevice misc;
	struct delayed_work expiry;
	struct mutex route_lock, frame_lock;
	u64 hall_token;
	unsigned long deadline;
	struct completion refresh;
	ktime_t sync_from, edge;
	int sync_irq;
	unsigned int sync_missed;
	unsigned int hz, pair_ns; /* a speed, and what two pixels take at it */
	unsigned int frame_us; /* from one refresh to the next */
	unsigned long nap_from;
	enum { INNER, OUTER, DARK, FAULT } route;
	bool opened, sleeping, registered, gone, powered, repaint, napping;
};

static bool beats_closed(struct beatles_cover *c)
{
	return c->hall_token && c->hall_token == openflip_beatles_hall() &&
		time_before(jiffies, c->deadline);
}

/* DBI cmdlock only protects one command. route_lock spans the entire switch,
 * window definition, transfer, and all competing DRM updates. */
static int beats_line(struct gpio_desc *gpio, int value)
{
	int ret = gpiod_set_value_cansleep(gpio, value);

	if (ret)
		return ret;
	return gpiod_get_value_cansleep(gpio) == value ? 0 : -EIO;
}

static int beats_init(struct mipi_dbi *dbi, struct panel_mipi_dbi_commands *cmds, bool awake)
{
	size_t i = 0;

	/* Already checked by panel_mipi_dbi_check_commands(). Propagate errors. */
	while (i < cmds->len) {
		u8 op = cmds->buf[i++], len = cmds->buf[i++];
		int ret;

		if (!op && len == 1) {
			if (!awake)
				msleep(cmds->buf[i]);
		} else if (!awake || op != MIPI_DCS_EXIT_SLEEP_MODE) {
			ret = mipi_dbi_command_stackbuf(dbi, op, cmds->buf + i, len);
			if (ret)
				return ret;
		}
		i += len;
	}
	return 0;
}

/* Commands stay at 10 MHz or less whatever this says. Nobody measured the
 * cover panel, so it keeps the speed of the board description. */
static void beats_speed(struct beatles_cover *c, bool outer)
{
	uint hz = READ_ONCE(screen_hz);

	if (c->panel->backlight->props.brightness > BRIGHT)
		hz = READ_ONCE(screen_hz_bright);
	c->panel->dbi.spi->max_speed_hz = outer ? 25000000 : clamp(hz, 16000000U, 50000000U);
}

/* What goes to the panel next, in words of two pixels if that's wanted. */
static void beats_words(struct beatles_cover *c, bool outer, unsigned int bytes)
{
	struct mipi_dbi *dbi = &c->panel->dbi;
	bool pairs = !outer && READ_ONCE(screen_pairs) && !dbi->swap_bytes && !(bytes & 3);
	u32 *pair = (u32 *)c->panel->tx_buf;
	unsigned int i, hz = dbi->spi->max_speed_hz + pairs;

	if (!dbi->swap_bytes)
		dbi->write_memory_bpw = pairs ? 32 : 16;
	for (i = 0; pairs && i < bytes / 4; i++) /* the upper half goes out first */
		pair[i] = pair[i] << 16 | pair[i] >> 16;
	if (outer || hz == c->hz)
		return;
	c->hz = hz;
	c->pair_ns = (pairs ? 35 : 38) * 1000000 / (hz / 1000);
}

static unsigned int beats_takes(struct beatles_cover *c, unsigned int bytes)
{
	return bytes / 4 * c->pair_ns / 1000;
}

/* Learn from a picture how long the next will take. One that took longer may
 * only have met a busy processor, so that counts little. */
static void beats_took(struct beatles_cover *c, unsigned int bytes, unsigned int us)
{
	unsigned int ns = us * 1000 / (bytes / 4);

	if (ns < c->pair_ns)
		c->pair_ns = ns;
	else
		c->pair_ns += min((ns - c->pair_ns + 7) / 8, c->pair_ns / 32);
	WRITE_ONCE(screen_us, beats_takes(c, MAIN_BYTES));
}

static irqreturn_t beats_refreshed(int irq, void *data)
{
	struct beatles_cover *c = data;

	ktime_t now = ktime_get();

	if (ktime_us_delta(now, c->sync_from) < SYNC_STALE_US || completion_done(&c->refresh))
		return IRQ_HANDLED;
	c->edge = now;
	complete(&c->refresh);
	return IRQ_HANDLED;
}

/* When the main panel shows a row, in microseconds after its sync signal. */
static unsigned int beats_shown(struct beatles_cover *c, unsigned int row)
{
	return row * c->frame_us / PANEL_ROWS;
}

/* Two signals are some whole number of refreshes apart. */
static void beats_frame(struct beatles_cover *c, ktime_t last)
{
	s64 us = ktime_us_delta(c->edge, last);
	unsigned int n;

	if (us < c->frame_us / 2 || us > 8 * PANEL_FRAME_US)
		return;
	n = ((unsigned int)us + c->frame_us / 2) / c->frame_us;
	us = clamp((unsigned int)us / n, PANEL_FRAME_US * 9U / 10, PANEL_FRAME_US * 11U / 10);
	c->frame_us = (3 * c->frame_us + (unsigned int)us + 2) / 4;
}

/* Sleep until rows y1 to y2 can go out without the refresh crossing them. */
static void beats_sync(struct beatles_cover *c, unsigned int y1, unsigned int y2, unsigned int bytes)
{
	unsigned int takes = beats_takes(c, bytes) + SYNC_START_US;
	ktime_t last = c->edge;
	int wait, spare;

	if (!c->sync_irq || y2 - y1 < SYNC_ROWS || !READ_ONCE(screen_sync))
		return;
	reinit_completion(&c->refresh);
	c->sync_from = ktime_get();
	enable_irq(c->sync_irq);
	if (wait_for_completion_timeout(&c->refresh, msecs_to_jiffies(45))) {
		c->sync_missed = 0;
		beats_frame(c, last);
	} else if (++c->sync_missed == SYNC_MISSES) {
		dev_warn(c->panel->drm.dev, "no sync signal from the panel, going on without\n");
		disable_irq(c->sync_irq);
		c->sync_irq = 0;
		return;
	}
	disable_irq(c->sync_irq);
	if (takes <= beats_shown(c, y2)) /* done before the refresh gets there */
		return;
	/* From behind the first row on, until the next refresh would catch up. Not
	 * right at the start of that, as no time here is exact. */
	wait = beats_shown(c, y1);
	spare = (int)beats_shown(c, PANEL_ROWS + y2) - (int)takes - wait;
	if (spare > 0)
		wait += min(spare / 2, (int)beats_shown(c, SYNC_ROOM));
	wait -= (int)ktime_us_delta(ktime_get(), c->edge);
	if (wait > 0)
		usleep_range(wait, wait + 50);
}

/* Columns and rows are the first ones and the ones behind the last. */
static int beats_part(struct beatles_cover *c, bool outer, unsigned int x1,
		      unsigned int x2, unsigned int y1, unsigned int y2)
{
	struct mipi_dbi *dbi = &c->panel->dbi;
	unsigned int bytes = (x2 - x1) * (y2 - y1) * 2;
	ktime_t from;
	int ret;

	if ((outer && !beats_closed(c)) || gpiod_get_value_cansleep(c->mux) != outer)
		return -EIO;
	beats_speed(c, outer);
	beats_words(c, outer, bytes);
	if (c->route == INNER && !c->repaint) /* there's no light yet otherwise */
		beats_sync(c, y1, y2, bytes);
	from = ktime_get();
	ret = mipi_dbi_command(dbi, MIPI_DCS_SET_COLUMN_ADDRESS, 0, x1, 0, x2 - 1);
	if (ret)
		return ret;
	ret = mipi_dbi_command(dbi, MIPI_DCS_SET_PAGE_ADDRESS,
			       y1 >> 8, y1 & 255, (y2 - 1) >> 8, (y2 - 1) & 255);
	if (ret)
		return ret;
	ret = mipi_dbi_command_buf(dbi, MIPI_DCS_WRITE_MEMORY_START, (u8 *)c->panel->tx_buf, bytes);
	if (!ret && !outer && bytes >= SYNC_ROWS * 480)
		beats_took(c, bytes, ktime_us_delta(ktime_get(), from));
	return ret;
}

static int beats_send(struct beatles_cover *c, bool outer)
{
	return beats_part(c, outer, 0, 240, 0, outer ? 240 : 320);
}

static int beats_park(struct beatles_cover *c)
{
	struct mipi_dbi_dev *p = c->panel;
	int ret;

	lockdep_assert_held(&c->route_lock);
	c->hall_token = 0;
	if (c->route == INNER)
		return 0;
	cancel_delayed_work(&c->expiry);
	ret = backlight_disable(p->backlight);
	if (c->route == OUTER && gpiod_get_value_cansleep(c->mux) == 1) {
		if (mipi_dbi_command(&p->dbi, MIPI_DCS_SET_DISPLAY_OFF))
			ret = -EIO;
		msleep(120);
		if (mipi_dbi_command(&p->dbi, MIPI_DCS_ENTER_SLEEP_MODE))
			ret = -EIO;
	}
	if (beats_line(c->reset, 0))
		ret = -EIO;
	if (beats_line(c->mux, 0)) {
		c->route = FAULT;
		return -EIO;
	}
	c->route = DARK;
	return ret;
}

/* This work runs only while the cover is lit. Never extend the first frame
 * deadline, even if frames are continuously arriving. */
static bool beats_watch(struct beatles_cover *c)
{
	unsigned long now;

	if (!beats_closed(c))
		return false;
	now = jiffies;
	if (!time_before(now, c->deadline))
		return false;
	return schedule_delayed_work(&c->expiry,
		min_t(unsigned long, msecs_to_jiffies(40), c->deadline - now));
}

static void beats_expire(struct work_struct *work)
{
	struct beatles_cover *c = container_of(to_delayed_work(work),
					       struct beatles_cover, expiry);

	mutex_lock(&c->route_lock);
	if (!c->gone && c->route == OUTER && !beats_watch(c))
		beats_park(c);
	mutex_unlock(&c->route_lock);
}

static int beats_wake(struct beatles_cover *c)
{
	struct mipi_dbi_dev *p = c->panel;

	c->deadline = jiffies + 6 * HZ; /* guard startup before first light */
	c->hall_token = openflip_beatles_hall();
	if (!c->hall_token)
		return -EACCES;
	msleep(20);
	if (!beats_closed(c))
		return -EACCES;

	/* Normally-white inner glass must keep scanning black while both
	 * panels share the same backlight. All these SPI writes are synchronous.
	 * It has many refreshes to turn black before there is light again. */
	c->route = DARK;
	if (backlight_disable(p->backlight) || beats_line(c->mux, 0) ||
	    beats_line(c->reset, 0))
		return -EIO;
	memset(p->tx_buf, 0, MAIN_BYTES);
	if (beats_send(c, false) || !beats_closed(c) || beats_line(c->mux, 1))
		return -EIO;
	c->route = OUTER;
	usleep_range(1000, 1500);
	if (beats_line(c->reset, 1)) /* active low */
		return -EIO;
	msleep(10);
	if (beats_line(c->reset, 0))
		return -EIO;
	msleep(10);
	if (!beats_closed(c) || beats_init(&p->dbi, c->outer, false))
		return -EIO;
	msleep(80);
	return beats_closed(c) ? 0 : -EACCES;
}

static int beats_light(struct beatles_cover *c)
{
	struct mipi_dbi_dev *p = c->panel;

	msleep(SETTLE_MS);
	if (!beats_closed(c) || gpiod_get_value_cansleep(c->mux) != 1 ||
	    mipi_dbi_command(&p->dbi, MIPI_DCS_SET_DISPLAY_ON) ||
	    !beats_closed(c) || backlight_enable(p->backlight) || !beats_closed(c))
		return -EIO;
	/* Match the shell's visible interval, excluding initialisation. Only the
	 * first complete frame may establish this deadline. */
	c->deadline = jiffies + 6 * HZ;
	return beats_watch(c) ? 0 : -EIO;
}

static int beats_open(struct inode *inode, struct file *file)
{
	struct beatles_cover *c = container_of(file->private_data, struct beatles_cover, misc);
	int ret = 0;

	mutex_lock(&c->route_lock);
	if (c->gone || c->route == FAULT)
		ret = -ENODEV;
	else if (c->opened)
		ret = -EBUSY;
	else {
		drm_dev_get(&c->panel->drm);
		c->opened = true;
		c->sleeping = false;
		file->private_data = c;
		stream_open(inode, file);
	}
	mutex_unlock(&c->route_lock);
	return ret;
}

static long beats_ioctl(struct file *file, unsigned int op, unsigned long arg)
{
	struct beatles_cover *c = file->private_data;
	static const struct openflip_cover_caps caps = {
		OPENFLIP_COVER_ABI, 240, 240, DRM_FORMAT_RGB565, OPENFLIP_COVER_BYTES
	};
	int ret;

	if (op != OPENFLIP_COVER_SLEEP && op != OPENFLIP_COVER_GET_CAPS)
		return -ENOTTY;
	mutex_lock(&c->route_lock);
	ret = c->gone ? -ENODEV : 0;
	if (!ret && op == OPENFLIP_COVER_SLEEP) {
		/* Also cancel a first frame still copying from userspace. */
		c->sleeping = true;
		ret = beats_park(c);
	}
	mutex_unlock(&c->route_lock);
	if (!ret && op == OPENFLIP_COVER_GET_CAPS &&
	    copy_to_user((void __user *)arg, &caps, sizeof(caps)))
		return -EFAULT;
	return ret;
}

static ssize_t beats_write(struct file *file, const char __user *src, size_t len, loff_t *pos)
{
	struct beatles_cover *c = file->private_data;
	struct mipi_dbi_dev *p = c->panel;
	u16 *data;
	bool waking;
	int ret;

	if (len != OPENFLIP_COVER_BYTES)
		return -EINVAL;
	/* Bound staging to one frame even with a shared fd. No user page
	 * faults under route_lock, which is also needed for forced sleep. */
	if (!mutex_trylock(&c->frame_lock))
		return -EBUSY;
	data = vmemdup_user(src, len);
	if (IS_ERR(data)) {
		mutex_unlock(&c->frame_lock);
		return PTR_ERR(data);
	}
	mutex_lock(&c->route_lock);
	if (c->gone || c->sleeping || !c->powered ||
	    (c->route != INNER && c->route != OUTER)) {
		ret = -EPIPE;
		goto out;
	}
	waking = c->route == INNER;
	if (waking) {
		ret = beats_wake(c);
		if (ret)
			goto fail;
	}
	if (p->dbi.swap_bytes)
		swab16_array(data, len / 2);
	memcpy(p->tx_buf, data, len);
	ret = beats_send(c, true);
	if (ret)
		goto fail;
	if (!c->hall_token || c->hall_token != openflip_beatles_hall() ||
	    (waking && beats_light(c))) {
		ret = -EIO;
		goto fail;
	}
	/* The last valid animation frame can cross the deadline while the
	 * synchronous SPI transfer owns route_lock. Park before acknowledging. */
	if (!time_before(jiffies, c->deadline)) {
		ret = beats_park(c);
		if (ret)
			goto out;
	}
	ret = len;
	goto out;
fail:
	c->sleeping = true;
	beats_park(c);
out:
	mutex_unlock(&c->route_lock);
	kvfree(data);
	mutex_unlock(&c->frame_lock);
	return ret;
}

static int beats_release(struct inode *inode, struct file *file)
{
	struct beatles_cover *c = file->private_data;

	mutex_lock(&c->route_lock);
	if (!c->gone && c->route != INNER) {
		beats_park(c);
		if (c->route == DARK) {
			c->route = INNER;
			c->repaint = true;
		}
	}
	mutex_unlock(&c->route_lock);
	cancel_delayed_work_sync(&c->expiry);
	mutex_lock(&c->route_lock);
	c->opened = false;
	mutex_unlock(&c->route_lock);
	drm_dev_put(&c->panel->drm);
	return 0;
}

static const struct file_operations beats_fops = {
	.owner = THIS_MODULE,
	.open = beats_open,
	.release = beats_release,
	.unlocked_ioctl = beats_ioctl,
	.write = beats_write,
};

/* Discard queued damage while the mux is borrowed. The first real main
 * commit afterwards must refresh every row before the shared light comes on.
 * It stays off while a program holds the cover: that one wakes the main panel
 * only for its own, and the glow would show there before the picture. */
static void beats_restore(struct beatles_cover *c, struct drm_plane_state *state)
{
	struct drm_shadow_plane_state *shadow = to_drm_shadow_plane_state(state);
	struct mipi_dbi_dev *p = c->panel;
	struct drm_rect full = { .x2 = 240, .y2 = 320 };
	int ret;

	if (!state->fb || state->fb->width != 240 || state->fb->height != 320)
		return;
	ret = mipi_dbi_buf_copy(p->tx_buf, &shadow->data[0], state->fb, &full,
				p->dbi.swap_bytes, &shadow->fmtcnv_state);
	if (!ret)
		ret = beats_send(c, false);
	if (!ret && !c->opened) {
		msleep(SETTLE_MS);
		ret = backlight_enable(p->backlight);
	}
	if (ret) {
		backlight_disable(p->backlight);
		return;
	}
	c->repaint = c->opened;
}

/* What mipi_dbi_pipe_update() does, but always from a copy. That one sent a full
 * picture straight from the program's memory, and the next one was drawn into
 * it on the way. */
static void beats_changed(struct beatles_cover *c, struct drm_plane_state *old,
			  struct drm_plane_state *state)
{
	struct drm_shadow_plane_state *shadow = to_drm_shadow_plane_state(state);
	struct mipi_dbi_dev *p = c->panel;
	struct drm_rect r;
	int idx;

	if (!state->fb || !drm_atomic_helper_damage_merged(old, state, &r) ||
	    !drm_dev_enter(&p->drm, &idx))
		return;
	if (mipi_dbi_buf_copy(p->tx_buf, &shadow->data[0], state->fb, &r,
			      p->dbi.swap_bytes, &shadow->fmtcnv_state) ||
	    beats_part(c, false, r.x1, r.x2, r.y1, r.y2))
		drm_err_once(&p->drm, "Failed to update display\n");
	drm_dev_exit(idx);
}

static void beats_enable(struct drm_simple_display_pipe *pipe,
			 struct drm_crtc_state *crtc, struct drm_plane_state *state)
{
	struct mipi_dbi_dev *p = drm_to_mipi_dbi_dev(pipe->crtc.dev);
	struct beatles_cover *c = p->driver_private;
	bool awake = false;
	int ret, idx;

	if (!drm_dev_enter(pipe->crtc.dev, &idx))
		return;
	mutex_lock(&c->route_lock);
	if (c->gone || c->powered || c->route == FAULT ||
	    gpiod_get_value_cansleep(c->mux) != 0)
		goto out;
	if (c->napping) {
		unsigned int ms = jiffies_to_msecs(jiffies - c->nap_from);

		if (ms < NAP_MS)
			msleep(NAP_MS - ms);
		c->napping = false;
		ret = 0;
		awake = !mipi_dbi_command(&p->dbi, MIPI_DCS_EXIT_SLEEP_MODE);
		if (awake)
			msleep(AWAKE_MS);
	} else {
		ret = mipi_dbi_poweron_conditional_reset(p);
	}
	if (ret < 0)
		goto out;
	if (!ret && beats_init(&p->dbi, c->inner, awake)) {
		mipi_dbi_pipe_disable(pipe);
		goto out;
	}
	c->powered = true;
	c->repaint = true;
	c->frame_us = PANEL_FRAME_US;
	if (c->route == INNER)
		beats_restore(c, state);
out:
	mutex_unlock(&c->route_lock);
	drm_dev_exit(idx);
}

static void beats_update(struct drm_simple_display_pipe *pipe, struct drm_plane_state *old)
{
	struct mipi_dbi_dev *p = drm_to_mipi_dbi_dev(pipe->crtc.dev);
	struct beatles_cover *c = p->driver_private;

	mutex_lock(&c->route_lock);
	if (!c->gone && c->powered && c->route == INNER && pipe->crtc.state->active &&
	    gpiod_get_value_cansleep(c->mux) == 0) {
		if (c->repaint) {
			beats_restore(c, pipe->plane.state);
		} else {
			beats_changed(c, old, pipe->plane.state);
		}
	}
	mutex_unlock(&c->route_lock);
}

/* Only if the main panel is the one that hears it. It keeps its picture, too. */
static bool beats_nap(struct beatles_cover *c)
{
	struct mipi_dbi *dbi = &c->panel->dbi;

	c->napping = READ_ONCE(screen_nap) && c->route != FAULT &&
		gpiod_get_value_cansleep(c->mux) == 0 &&
		!backlight_disable(c->panel->backlight) &&
		!mipi_dbi_command(dbi, MIPI_DCS_SET_DISPLAY_OFF) &&
		!mipi_dbi_command(dbi, MIPI_DCS_ENTER_SLEEP_MODE);
	c->nap_from = jiffies;
	return c->napping;
}

static void beats_disable(struct drm_simple_display_pipe *pipe)
{
	struct mipi_dbi_dev *p = drm_to_mipi_dbi_dev(pipe->crtc.dev);
	struct beatles_cover *c = p->driver_private;

	mutex_lock(&c->route_lock);
	if (c->powered) {
		c->sleeping = true;
		beats_park(c);
		if (c->gone || !beats_nap(c))
			mipi_dbi_pipe_disable(pipe);
		c->powered = false;
	}
	mutex_unlock(&c->route_lock);
}

static const struct drm_simple_display_pipe_funcs beats_pipe = {
	.mode_valid = mipi_dbi_pipe_mode_valid,
	.enable = beats_enable,
	.disable = beats_disable,
	.update = beats_update,
	.begin_fb_access = mipi_dbi_pipe_begin_fb_access,
	.end_fb_access = mipi_dbi_pipe_end_fb_access,
	.reset_plane = mipi_dbi_pipe_reset_plane,
	.duplicate_plane_state = mipi_dbi_pipe_duplicate_plane_state,
	.destroy_plane_state = mipi_dbi_pipe_destroy_plane_state,
};

static bool beats_pin(struct device_node *np, const char *name, u32 line, u32 flags)
{
	struct of_phandle_args a;
	struct device_node *tlmm;
	bool match;

	if (of_count_phandle_with_args(np, name, "#gpio-cells") != 1 ||
	    of_parse_phandle_with_args(np, name, "#gpio-cells", 0, &a))
		return false;
	tlmm = of_find_node_by_path("/soc@0/pinctrl@1000000");
	match = a.np == tlmm && of_device_is_compatible(a.np, "qcom,msm8909-tlmm") &&
		a.args_count == 2 && a.args[0] == line && a.args[1] == flags;
	of_node_put(tlmm);
	of_node_put(a.np);
	return match;
}

/* Optional. The board's pin setting for the main panel has GPIO24 next to its
 * reset and D/C, like 21 for the cover's sync signal next to the cover's. */
static void beats_sync_line(struct beatles_cover *c, struct device *dev)
{
	struct gpio_desc *line;
	int irq;

	init_completion(&c->refresh);
	if (!beats_pin(dev->of_node, "nokia,screen-sync-gpios", 24, 0))
		return;
	line = devm_gpiod_get(dev, "nokia,screen-sync", GPIOD_IN);
	irq = IS_ERR(line) ? PTR_ERR(line) : gpiod_to_irq(line);
	/* High between two refreshes, so the falling edge is the start of one. */
	if (irq > 0 && !devm_request_irq(dev, irq, beats_refreshed,
					 IRQF_TRIGGER_FALLING | IRQF_NO_AUTOEN, "screen-sync", c))
		c->sync_irq = irq;
	else
		dev_warn(dev, "no screen sync (%d)\n", irq);
}

static struct panel_mipi_dbi_commands *beats_firmware(struct device *dev)
{
	const char *pin = "a6db9c35e1283ac34464c22c3240dd1cd54d9c1e11cf4479bd31f6d3e834f567";
	u8 expected[SHA256_DIGEST_SIZE], digest[SHA256_DIGEST_SIZE];
	struct panel_mipi_dbi_commands *cmds = NULL;
	const struct firmware *fw;

	if (request_firmware_direct(&fw, "nokia,beatles-gc9305-ext-panel.bin", dev))
		return NULL;
	if (fw->size == 49 && !hex2bin(expected, pin, sizeof(expected))) {
		sha256(fw->data, fw->size, digest);
		if (!memcmp(digest, expected, sizeof(digest)))
			cmds = panel_mipi_dbi_check_commands(dev, fw);
	}
	release_firmware(fw);
	return cmds;
}

/* A DT without both explicit, exact opt-in properties takes the unchanged
 * generic path. Never touch a GPIO or request secondary firmware there. */
static struct beatles_cover *beats_prepare(struct mipi_dbi_dev *p,
					 const struct drm_display_mode *mode, u32 format)
{
	struct device *dev = p->drm.dev;
	struct device_node *np = dev->of_node, *panel;
	const char *first;
	struct beatles_cover *c;

	if (of_property_read_string(of_root, "compatible", &first) ||
	    strcmp(first, "nokia,beatles") ||
	    of_property_read_string(np, "compatible", &first) ||
	    strcmp(first, "nokia,beatles-gc9305-panel") ||
	    !beats_pin(np, "nokia,cover-select-gpios", 13, 0) ||
	    !beats_pin(np, "nokia,cover-reset-gpios", 23, 1) ||
	    !beats_pin(np, "dc-gpios", 110, 0) || !beats_pin(np, "reset-gpios", 25, 0) ||
	    mode->hdisplay != 240 || mode->vdisplay != 320 || p->left_offset || p->top_offset ||
	    format != DRM_FORMAT_RGB565 || !p->backlight ||
	    p->backlight->props.max_brightness != 14 || !p->dbi.dc || !p->dbi.reset ||
	    spi_get_chipselect(p->dbi.spi, 0) || p->dbi.spi->max_speed_hz != 25000000)
		return NULL;
	panel = of_find_node_by_path("/soc@0/spi@78b9000/display@0");
	if (np != panel) {
		of_node_put(panel);
		return NULL;
	}
	of_node_put(panel);
	c = drmm_kzalloc(&p->drm, sizeof(*c), GFP_KERNEL);
	if (!c)
		return NULL;
	c->outer = beats_firmware(dev);
	if (IS_ERR_OR_NULL(c->outer))
		return NULL;

	/* Once actively driving the mux, fail probe if inner cannot be verified. */
	c->mux = devm_gpiod_get(dev, "nokia,cover-select", GPIOD_OUT_LOW);
	if (IS_ERR(c->mux))
		return ERR_CAST(c->mux);
	if (beats_line(c->mux, 0))
		return ERR_PTR(-EIO);
	c->reset = devm_gpiod_get(dev, "nokia,cover-reset", GPIOD_OUT_LOW);
	if (IS_ERR(c->reset))
		return ERR_CAST(c->reset);
	if (beats_line(c->reset, 0))
		return ERR_PTR(-EIO);
	c->panel = p;
	c->inner = p->driver_private;
	p->driver_private = c;
	mutex_init(&c->route_lock);
	mutex_init(&c->frame_lock);
	INIT_DELAYED_WORK(&c->expiry, beats_expire);
	beats_sync_line(c, dev);
	return c;
}

static void beats_register(struct beatles_cover *c)
{
	c->misc.name = "openflip-cover";
	c->misc.minor = MISC_DYNAMIC_MINOR;
	c->misc.mode = 0600;
	c->misc.parent = c->panel->drm.dev;
	c->misc.fops = &beats_fops;
	c->registered = !misc_register(&c->misc);
}

static void beats_unregister(struct drm_device *drm)
{
	struct mipi_dbi_dev *p = drm_to_mipi_dbi_dev(drm);
	struct beatles_cover *c;

	if (p->pipe.funcs != &beats_pipe)
		return;
	c = p->driver_private;
	p->dbi.spi->max_speed_hz = 25000000; /* as beats_prepare expects it */
	if (c->registered) {
		misc_deregister(&c->misc);
		c->registered = false;
	}
	mutex_lock(&c->route_lock);
	c->gone = true;
	beats_park(c);
	if (c->napping)
		mipi_dbi_pipe_disable(&p->pipe);
	c->napping = false;
	mutex_unlock(&c->route_lock);
	cancel_delayed_work_sync(&c->expiry);
}
