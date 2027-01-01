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
struct mipi_dbi { unsigned int sends; bool swap_bytes; };
struct mipi_dbi_dev { struct mipi_dbi dbi; int *backlight; u8 *tx_buf; };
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
#define min_t(t,a,b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define MIPI_DCS_SET_DISPLAY_ON 0x29
#define usleep_range(a,b) ((void)(a))
#define MIPI_DCS_SET_COLUMN_ADDRESS 0x2a
#define MIPI_DCS_SET_PAGE_ADDRESS 0x2b
#define MIPI_DCS_WRITE_MEMORY_START 0x2c
#define MIPI_DCS_SET_DISPLAY_OFF 0x28
#define MIPI_DCS_ENTER_SLEEP_MODE 0x10
#define mipi_dbi_command(dbi, ...) fake_cmd(dbi, (unsigned int[]){__VA_ARGS__})

static struct gpio_desc mux, reset, lid, slide;
static struct device keys;
static int stuck, fail_transfer, light, drop_at;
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
static int backlight_disable(int *bl) { *bl = 0; return 0; }
static int backlight_enable(int *bl) { *bl = 1; return 0; }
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
	assert(!light || (mux.level && (op[0] == 0x2a || op[0] == 0x2b)));
	switch (op[0]) {
	case 0x2a: cols = 1 + op[3] * 256 + op[4]; break;
	case 0x2b: rows = 1 + op[3] * 256 + op[4]; break;
	case 0x28: assert(mux.level); sleep_seq = 1; break;
	case 0x29: assert(mux.level); break;
	case 0x10: assert(mux.level && sleep_seq == 1); sleep_seq = 2; break;
	default: assert(0);
	}
	return 0;
}

static int mipi_dbi_command_stackbuf(struct mipi_dbi *dbi, u8 op, const u8 *p, size_t n)
{
	assert(mux.level && !reset.level && dbi->sends);
	assert(op == 0x3a && n == 1 && *p == 5);
	return 0;
}

static int mipi_dbi_command_buf(struct mipi_dbi *dbi, u8 op, const u8 *p, size_t n)
{
	assert((!light || mux.level) && op == 0x2c && cols == 240 && rows == (mux.level ? 240 : 320));
	assert(n == rows * cols * 2);
	memcpy(&first_pixel, p, sizeof(first_pixel));
	jiffies += transfer_ms;
	if (!mux.level)
		for (size_t i = 0; i < n; i++)
			assert(!p[i]);
	dbi->sends++;
	return fail_transfer ? -EIO : 0;
}

#include "hall.inc"
#include "routing.inc"

#ifndef COVER_CLIENT_TEST
int main(void)
{
	static u8 pixels[MAIN_BYTES];
	static const u8 fixture[] = {0x3a, 1, 5, 0, 1, 1};
	struct panel_mipi_dbi_commands init = {fixture, sizeof(fixture)};
	struct mipi_dbi_dev panel = {.backlight = &light, .tx_buf = pixels};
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
	drop_at = 100;
	assert(beats_wake(&c) == -EIO && !mux.level && !light);
	assert(!beats_park(&c));
	c.route = INNER;
	lid.level = 1;
	drop_at = 0;
	assert(!beats_wake(&c));
	drop_at = 20;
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
