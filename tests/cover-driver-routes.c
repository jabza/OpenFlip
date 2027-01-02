/* Offline fakes for the actual route helpers extracted by cover-driver-check.py. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "../board/nokia-beatles/cover-driver/openflip-cover.h"

typedef uint8_t u8;
typedef uint64_t u64;
typedef uint32_t atomic_t;
#define atomic_read(a) (*(a))
#define atomic_read_acquire(a) atomic_read(a)
#define atomic_inc(a) (++*(a))
#define smp_mb() ((void)0)
#define READ_ONCE(a) (a)
#define WRITE_ONCE(a,b) ((a) = (b))
#define EV_SW 5
struct device { int unused; };
struct miscdevice { int unused; };
struct mutex { int unused; };
struct work_struct { int unused; };
struct delayed_work { struct work_struct work; };
struct gpio_desc { int level; };
struct spi_device { uint32_t max_speed_hz; };
struct mipi_dbi { unsigned int sends, write_memory_bpw; bool swap_bytes; struct spi_device *spi; };
struct backlight_device { int *lit; struct { int brightness; } props; };
struct drm_device { struct device *dev; };
struct mipi_dbi_dev { struct mipi_dbi dbi; struct backlight_device *backlight; u8 *tx_buf; struct drm_device drm; void *driver_private; };
struct panel_mipi_dbi_commands { const u8 *buf; size_t len; };
#define lockdep_assert_held(m) ((void)(m))
#define mutex_lock(m) ((void)(m))
#define mutex_unlock(m) ((void)(m))
#define DEFINE_MUTEX(name) struct mutex name
#define to_delayed_work(w) ((struct delayed_work *)(w))
#define container_of(p,t,f) ((t *)((char *)(p) - offsetof(t, f)))
#define cancel_delayed_work(w) ((void)(w))
#define HZ 1000UL
#define time_before(a,b) ((long)((a)-(b)) < 0)
#define msecs_to_jiffies(ms) ((unsigned long)(ms))
typedef uint32_t u32;
typedef unsigned int uint;
typedef int64_t ktime_t, s64;
typedef int irqreturn_t;
struct completion { bool done; };
#define IRQ_HANDLED 1
#define module_param(a, b, c) struct device
#define MODULE_PARM_DESC(a, b) struct device
#define clamp(v, a, b) ((v) < (a) ? (a) : (v) > (b) ? (b) : (v))
#define dev_warn(dev, ...) ((void)(dev), warned++)
#define ktime_us_delta(a, b) ((a) - (b))
#define reinit_completion(c) ((c)->done = false)
#define completion_done(c) ((c)->done)
#define complete(c) ((c)->done = true)
#define min_t(t,a,b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define MIPI_DCS_SET_DISPLAY_ON 0x29
#define min(a,b) ((a) < (b) ? (a) : (b))
#define usleep_range(a,b) (now_us += watching ? (b) + 50 : 0 * (a))
#define MIPI_DCS_SET_COLUMN_ADDRESS 0x2a
#define MIPI_DCS_SET_PAGE_ADDRESS 0x2b
#define MIPI_DCS_WRITE_MEMORY_START 0x2c
#define MIPI_DCS_SET_DISPLAY_OFF 0x28
#define MIPI_DCS_ENTER_SLEEP_MODE 0x10
#define MIPI_DCS_EXIT_SLEEP_MODE 0x11
#define mipi_dbi_command(dbi, ...) fake_cmd(dbi, (unsigned int[]){__VA_ARGS__})

static struct gpio_desc mux, reset, lid, slide;
static struct device keys;
static int stuck, fail_transfer, light, drop_at;
static enum { ON, SILENT, ASLEEP, FRESH } inner = ON; /* the main panel. Fresh is asleep after a reset */
static bool sideways; /* as on a phone that got its settings while it slept */
static unsigned long jiffies, next;
static bool schedule_delayed_work(struct delayed_work *work, unsigned long delay)
{
	(void)work;
	next = delay;
	return true;
}
static void msleep(int ms)
{
	jiffies += ms;
	if (drop_at == ms)
		slide.level = lid.level = 0;
}
static unsigned int rows, cols, sleep_seq, transfer_ms;
static uint16_t first_pixel;
static bool watching;
static int backlight_disable(struct backlight_device *bl) { *bl->lit = 0; return 0; }
static int backlight_enable(struct backlight_device *bl) { *bl->lit = 1; return 0; }

/* The main panel's sync signal, in microseconds. `edge` is the next one. */
static ktime_t now_us, edge, begun;
static bool listening, latched, silent;
static int warned, rests; /* of the bus, in clocks behind every word */
static ktime_t EACH = 16050; /* from one refresh to the next, 344 rows */
static void refresh(void);
static ktime_t ktime_get(void) { return now_us; }
static void enable_irq(int irq)
{
	assert(irq == 7 && !listening);
	listening = true;
	now_us += 5;
	if (latched) /* an edge that came while nobody listened */
		refresh();
	latched = false;
}
static void disable_irq(int irq) { assert(irq == 7 && listening); listening = false; }
static int wait_for_completion_timeout(struct completion *c, unsigned long ms)
{
	ktime_t end = now_us + (ktime_t)ms * 1000;

	while (!c->done && !silent && edge <= end) {
		now_us = edge;
		edge += EACH;
		refresh();
	}
	if (!c->done)
		now_us = end;
	return c->done;
}
static int gpiod_get_value_cansleep(struct gpio_desc *pin) { return pin->level; }
static int gpiod_set_value_cansleep(struct gpio_desc *pin, int level)
{
	if (pin != &mux || !stuck)
		pin->level = level;
	return 0;
}

static int fake_cmd(struct mipi_dbi *dbi, const unsigned int *op)
{
	(void)dbi;
	assert(!light || !mux.level || (mux.level && (op[0] == 0x2a || op[0] == 0x2b)));
	switch (op[0]) {
	case 0x2a: now_us += watching ? 400 : 0; /* waking up, and the commands */
		cols = 1 + op[3] * 256 + op[4] - op[1] * 256 - op[2]; break;
	case 0x2b: rows = 1 + op[3] * 256 + op[4] - op[1] * 256 - op[2]; break;
	case 0x28: assert(!light); if (!mux.level) inner = SILENT; else sleep_seq = 1; break;
	case 0x29: assert(mux.level); break;
	case 0x10:
		if (!mux.level) { assert(inner == SILENT); inner = ASLEEP; break; }
		assert(sleep_seq == 1); sleep_seq = 2; break;
	case 0x11: assert(!mux.level && inner == ASLEEP); inner = SILENT; break;
	default: assert(0);
	}
	return 0;
}

static int mipi_dbi_command_stackbuf(struct mipi_dbi *dbi, u8 op, const u8 *p, size_t n)
{
	if (!mux.level) {
		assert(!light);
		if (op == 0x36) assert(n == 1 && !*p), sideways = inner == ASLEEP;
		else if (op == 0x11) assert(inner == FRESH), inner = SILENT;
		else if (op == 0x29) assert(inner == SILENT), inner = ON;
		else assert(0);
		return 0;
	}
	assert(!reset.level && dbi->sends);
	assert(op == 0x3a && n == 1 && *p == 5);
	return 0;
}

static int mipi_dbi_command_buf(struct mipi_dbi *dbi, u8 op, const u8 *p, size_t n)
{
	assert(op == 0x2c && n == rows * cols * 2);
	begun = now_us;
	if (watching) { /* the main panel in use, not the cover's way in */
		now_us += (ktime_t)n * 8 * 1000000 / dbi->spi->max_speed_hz + (ktime_t)n * 8 / dbi->write_memory_bpw * rests * 1000000 / dbi->spi->max_speed_hz;
		memcpy(&first_pixel, p + (dbi->write_memory_bpw == 32 ? 2 : 0), sizeof(first_pixel));
		dbi->sends++;
		return 0;
	}
	assert((!light || mux.level) && cols == 240 && rows == (mux.level ? 240 : 320));
	memcpy(&first_pixel, p, sizeof(first_pixel));
	jiffies += transfer_ms;
	if (!mux.level)
		for (size_t i = 0; i < n; i++)
			assert(!p[i]);
	dbi->sends++;
	return fail_transfer ? -EIO : 0;
}

#pragma GCC diagnostic ignored "-Wunused-parameter" /* an interrupt handler has one */
#include "hall.inc"
#include "routing.inc"

static struct beatles_cover *screen;
static void refresh(void) { beats_refreshed(7, screen); }

#ifndef COVER_CLIENT_TEST
/* Does the refresh after `begun` overtake the picture before its last row? The
 * panel reads a row in 1/344 of its time, and the picture needs `long_us`. */
static bool seam(unsigned int from, unsigned int count)
{
	ktime_t each = EACH, before = edge - each, long_us = now_us - begun;

	while (before > begun) before -= each;
	for (; before < now_us; before += each) {
		int behind = 0, ahead = 0;

		for (unsigned int i = 0; i < count; i++) {
			ktime_t written = begun + long_us * i / count, shown = before + each * (from + i) / 344;

			if (shown < written) ahead++;
			else behind++;
		}
		/* One refresh that starts before the picture shows all of the old. */
		if (ahead && behind)
			return true;
	}
	return false;
}

static void sync(void)
{
	static u8 pixels[MAIN_BYTES];
	/* `full`: no seam in a full picture either, `view`: none in the camera's */
	static const struct { u32 mhz; int rests, each; bool pairs, view, full; } speeds[] = {
		{ 25, 3, 16050, 0, 0, 0 }, { 40, 0, 16860, 0, 1, 1 }, { 40, 2, 16050, 0, 0, 0 }, { 40, 2, 16050, 1, 1, 0 },
		{ 50, 0, 16050, 0, 1, 1 }, { 50, 3, 16050, 0, 1, 1 }, { 50, 3, 16050, 1, 1, 1 }, { 50, 3, 15200, 1, 1, 1 },
		{ 50, 3, 17000, 0, 1, 1 }, { 50, 5, 16050, 1, 1, 1 },
	};
	struct spi_device spi = { 25000000 };
	struct backlight_device bl = { &light, { 14 } };
	struct mipi_dbi_dev panel = {.dbi.spi = &spi, .backlight = &bl, .tx_buf = pixels};
	struct beatles_cover c = {.panel = &panel, .mux = &mux, .reset = &reset, .sync_irq = 7, .frame_us = PANEL_FRAME_US};

	assert(!screen_nap);
	screen = &c;
	watching = true;
	mux.level = 0;
	light = 1;
	edge = 3000;
	pixels[0] = 1;
	pixels[2] = 2;
	for (unsigned int i = 0; i < sizeof(speeds) / sizeof(*speeds); i++) {
		screen_hz_bright = speeds[i].mhz * 1000000;
		screen_pairs = speeds[i].pairs;
		rests = speeds[i].rests;
		EACH = speeds[i].each;
		for (int k = -60; k < 400; k++) { /* pictures at any moment of a refresh */
			now_us += 137 + (k + 60) * 41;
			while (edge < now_us) edge += EACH, latched = true;
			/* The whole screen, the camera's view, and any other part */
			unsigned int n = k + 60, y1 = n % 3 == 0 ? 0 : n % 3 == 1 ? 28 : n * 7 % 241, y2 = n % 3 == 0 ? 320 : n % 3 == 1 ? 284 : y1 + 80 + n % (241 - y1);
			uint16_t first = pixels[0];

			assert(!beats_part(&c, false, 0, 240, y1, y2) && first_pixel == first);
			assert(panel.dbi.write_memory_bpw == (speeds[i].pairs ? 32 : 16));
			if (speeds[i].pairs) { /* as the next picture is a fresh copy */
				pixels[0] = 1;
				pixels[2] = 2;
			}
			while (edge < now_us) edge += EACH;
			if (k < 0) /* it's still learning how long they take */
				continue;
			assert((y2 - y1 > 256 ? !speeds[i].full : !speeds[i].view) || !seam(y1, y2 - y1));
		}
		unsigned int takes = MAIN_BYTES * 8 / speeds[i].mhz + MAIN_BYTES / (speeds[i].pairs ? 4 : 2) * rests / speeds[i].mhz;

		assert(screen_us > takes && screen_us < takes * 1.03);
		assert(c.frame_us > EACH * .995 && c.frame_us < EACH * 1.005);
		/* A full picture goes out with every second refresh at the speed that is
		 * quick enough, with time to copy the next one. */
		assert(!beats_send(&c, false));
		for (int k = 0; k < 20 && speeds[i].pairs && speeds[i].full && rests < 4 && EACH > 16000; k++) {
			ktime_t last = begun;

			now_us += 1500;
			while (edge < now_us) edge += EACH, latched = true;
			assert(!beats_send(&c, false) && begun - last >= 2 * EACH - 200 && begun - last <= 2 * EACH + 200);
		}
	}
	/* An odd number of pixels doesn't make pairs. */
	assert(screen_pairs && !beats_part(&c, false, 0, 1, 100, 103) && panel.dbi.write_memory_bpw == 16);
	screen_pairs = false;
	rests = 0;
	EACH = 16050;
	/* Without the wait nearly every picture has a seam, also at 40 MHz. */
	int seams = 0;

	screen_hz_bright = 40000000;
	screen_sync = false;
	for (int k = 0; k < 400; k++) {
		now_us += 137 + k * 41;
		while (edge < now_us) edge += EACH;
		assert(!beats_send(&c, false));
		while (edge < now_us) edge += EACH;
		seams += seam(0, 320);
	}
	assert(seams > 350);
	screen_sync = true;
	screen_hz_bright = 50000000;
	/* A few rows don't wait, nor does anything when it's switched off. */
	now_us = edge - 9000;
	ktime_t from = now_us;
	beats_send(&c, false);
	now_us = edge - 9000;
	from = now_us;
	assert(!beats_part(&c, false, 0, 240, 100, 130) && begun == from + 400);
	screen_sync = false;
	assert(!beats_send(&c, false) && begun == now_us - 24576);
	screen_sync = true;
	/* A panel without the signal costs a few late pictures, once. */
	silent = true;
	for (int k = 0; k < 9; k++) assert(!beats_send(&c, false));
	assert(warned == 1 && !c.sync_irq && !listening);
	watching = false;
	screen_hz_bright = 25000000;
	light = 0;
}

int main(void)
{
	sync();
	static u8 pixels[MAIN_BYTES];
	static const u8 fixture[] = {0x3a, 1, 5, 0, 1, 1};
	struct panel_mipi_dbi_commands init = {fixture, sizeof(fixture)};
	struct spi_device spi = { 25000000 };
	struct backlight_device bl = { &light, { 14 } };
	struct mipi_dbi_dev panel = {.dbi.spi = &spi, .backlight = &bl, .tx_buf = pixels};
	struct beatles_cover c = {.panel = &panel, .mux = &mux, .reset = &reset, .outer = &init};

	/* Unknown or errored sensors cannot authorize a wake. Either verified
	 * Hall switch is sufficient, including the observed slide-only closure. */
	assert(!beats_closed(&c) && beats_wake(&c) == -EACCES);
	hall.owner = &keys;
	hall.lid = &lid;
	hall.slide = &slide;
	atomic_inc(&hall.epoch);
	assert(beats_wake(&c) == -EACCES);
	lid.level = -EIO;
	slide.level = 1;
	assert(beats_wake(&c) == -EACCES);
	lid.level = 0;
	drop_at = 20;
	assert(beats_wake(&c) == -EACCES && !mux.level && !panel.dbi.sends);
	slide.level = 1;
	drop_at = 0;
	light = 1;
	memset(pixels, 0xff, sizeof(pixels));
	jiffies = (unsigned long)-500;
	assert(!beats_wake(&c) && c.route == OUTER && mux.level && !light);
	assert(c.deadline == 5500);
	assert(beats_send(&c, false) == -EIO && panel.dbi.sends == 1);
	assert(!beats_send(&c, true) && panel.dbi.sends == 2);
	assert(!beats_light(&c) && light && next == 40);
	assert(c.deadline == jiffies + 6000);
	jiffies = c.deadline - 7;
	beats_expire(&c.expiry.work);
	assert(next == 7 && light);
	jiffies = c.deadline;
	beats_expire(&c.expiry.work);
	assert(c.route == DARK && !light && !mux.level && sleep_seq == 2);
	assert(beats_send(&c, true) == -EIO && panel.dbi.sends == 2);

	/* Re-open during init, during light delay, and while already lit. */
	c.route = INNER;
	drop_at = 10;
	assert(beats_wake(&c) == -EIO && mux.level && !light);
	assert(!beats_park(&c) && !mux.level);
	c.route = INNER;
	lid.level = 1;
	drop_at = 0;
	assert(!beats_wake(&c));
	drop_at = SETTLE_MS;
	assert(beats_light(&c) == -EIO && !light && !beats_park(&c));
	c.route = INNER;
	drop_at = 0;
	lid.level = 1;
	assert(!beats_wake(&c) && !beats_light(&c));
	lid.level = 0;
	beats_expire(&c.expiry.work);
	assert(c.route == DARK && !mux.level && !light);

	c.route = INNER;
	slide.level = 1;
	assert(!beats_wake(&c) && !beats_light(&c));
	hall_irq(&keys, 1); /* volume key */
	assert(beats_closed(&c));
	hall_irq(&keys, EV_SW); /* an edge between samples, same final levels */
	assert(!beats_closed(&c));
	beats_expire(&c.expiry.work);
	assert(c.route == DARK && !mux.level && !light);

	c.route = INNER;
	assert(!beats_wake(&c) && !beats_light(&c));
	hall_pause(&keys, true);
	assert(!openflip_beatles_hall());
	hall_pause(&keys, false);
	assert(!beats_closed(&c)); /* stale pre-suspend token */
	beats_expire(&c.expiry.work);
	assert(c.route == DARK && !mux.level && !light);

	c.route = INNER;
	fail_transfer = 1;
	assert(beats_wake(&c) == -EIO && !mux.level && !light);
	assert(!beats_park(&c) && c.route == DARK);
	fail_transfer = 0;
	c.route = INNER;
	assert(!beats_wake(&c) && !beats_light(&c));
	hall_detach(&keys);
	beats_expire(&c.expiry.work);
	assert(!openflip_beatles_hall() && c.route == DARK && !mux.level && !light);
	c.route = OUTER;
	mux.level = light = stuck = 1;
	assert(beats_park(&c) == -EIO && c.route == FAULT && !light);
	return 0;
}
#endif
