// Compile via scripts/cover-driver-check.py. Calls the real client and the
// isolated driver's actual file operations with simulated syscalls and pins.
#define _GNU_SOURCE
#include <fcntl.h>
#include <linux/major.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#define COVER_CLIENT_TEST
#include "cover-driver-routes.c"

typedef uint16_t u16;
struct inode { int unused; };
struct file { void *private_data; };
static int refs;
#define __user
#define stream_open(i,f) ((void)(i), (void)(f))
#define mutex_trylock(m) true
#define cancel_delayed_work_sync(w) ((void)(w))
#define drm_dev_get(p) (++refs)
#define drm_dev_put(p) (--refs)
#define copy_to_user(dst,src,n) (memcpy(dst,src,n), 0)
#define IS_ERR(p) (!(p))
#define PTR_ERR(p) (-ENOMEM)
#define kvfree(p) free(p)
#define DRM_FORMAT_RGB565 OPENFLIP_COVER_RGB565

static void *vmemdup_user(const void *src, size_t size)
{
    void *copy = malloc(size);
    assert(copy);
    return memcpy(copy, src, size);
}

static void swab16_array(u16 *data, size_t count)
{
    for (size_t i = 0; i < count; i++) data[i] = __builtin_bswap16(data[i]);
}

// Kernel callback signatures include unused inode and offset parameters.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "lease.inc"
#pragma GCC diagnostic pop

struct drm_rect { int x1, y1, x2, y2; };
struct drm_framebuffer { unsigned width, height; };
struct drm_plane_state { struct drm_framebuffer *fb; };
struct drm_shadow_plane_state { struct drm_plane_state base; int data[1], fmtcnv_state; };
#define to_drm_shadow_plane_state(s) ((struct drm_shadow_plane_state *)(s))
#define mipi_dbi_buf_copy(dst, src, fb, clip, swap, state) \
    ((void)(src), (void)(clip), (void)(swap), (void)(state), memset(dst, 0, (fb)->width * (fb)->height * 2), 0)
struct drm_crtc_state { bool active; };
struct drm_simple_display_pipe {
    struct { struct drm_device *dev; struct drm_crtc_state *state; } crtc;
    struct { struct drm_plane_state *state; } plane;
};
static struct mipi_dbi_dev *whole;
static int resets, offs;    // of the main panel: full starts, and power cuts
#define drm_to_mipi_dbi_dev(d) ((void)(d), whole)
#define drm_dev_enter(d, i) ((void)(d), *(i) = 0, true)
#define drm_dev_exit(i) ((void)(i))
#define jiffies_to_msecs(j) ((unsigned int)(j))
#define mipi_dbi_poweron_conditional_reset(p) ((void)(p), inner = FRESH, ++resets, 0)
#define mipi_dbi_pipe_disable(p) ((void)(p), light = 0, ++offs)
#define beats_changed(c, old, state) ((void)(c), (void)(old), (void)(state))
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "paint.inc"
#pragma GCC diagnostic pop

static struct file stream;
static struct beatles_cover driver;
static unsigned opens, closes, queries, sleeps, writes;
static enum {
    OK, MISSING, STAT_ERROR, REGULAR, WRONG_MAJOR, UNKNOWN, VERSION, WIDTH,
    HEIGHT, FORMAT, SIZE, INTERRUPT, SHORT, ZERO, SLEEP_ERROR, CLOSE_ERROR
} fault;

static int open_node(const char *path, int flags)
{
    assert(!strcmp(path, "/dev/openflip-cover"));
    assert(flags == (O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY));
    opens++;
    if (fault == MISSING) return -1;
    assert(!refs);
    stream.private_data = &driver.misc;
    return beats_open(NULL, &stream) ? -1 : 0; // file descriptor zero is valid
}

static int node_stat(int fd, struct stat *st)
{
    assert(fd == 0 && refs == 1);
    if (fault == STAT_ERROR) return -1;
    st->st_mode = (fault == REGULAR ? S_IFREG : S_IFCHR) | 0600;
    st->st_rdev = makedev(fault == WRONG_MAJOR ? 1 : MISC_MAJOR, 73);
    return 0;
}

static int node_ioctl(int fd, unsigned long op, unsigned long arg)
{
    assert(fd == 0 && refs == 1);
    if (op == OPENFLIP_COVER_SLEEP) {
        assert(!arg);
        sleeps++;
        if (fault == SLEEP_ERROR) return -1;
        return beats_ioctl(&stream, op, arg);
    }
    assert(op == OPENFLIP_COVER_GET_CAPS && arg);
    queries++;
    if (fault == UNKNOWN || beats_ioctl(&stream, op, arg)) return -1;
    struct openflip_cover_caps *caps = (void *)arg;
    if (fault == VERSION) caps->version++;
    if (fault == WIDTH) caps->width--;
    if (fault == HEIGHT) caps->height++;
    if (fault == FORMAT) caps->fourcc = 0;
    if (fault == SIZE) caps->frame_bytes--;
    return 0;
}

static ssize_t node_write(int fd, const void *buf, size_t len)
{
    assert(fd == 0 && refs == 1 && len == 115200);
    writes++;
    if (fault == INTERRUPT) { errno = EINTR; return -1; }
    if (fault == SHORT) return len - 1;
    if (fault == ZERO) return 0;
    return beats_write(&stream, buf, len, NULL);
}

static int close_node(int fd)
{
    assert(fd == 0 && refs == 1);
    closes++;
    assert(!beats_release(NULL, &stream) && !refs);
    return fault == CLOSE_ERROR ? -1 : 0;
}

#define OPENFLIP_COVER_DRIVER 1
#define open open_node
#define fstat node_stat
#define ioctl(fd,req,arg) node_ioctl(fd,req,(unsigned long)(arg))
#define write node_write
#define close close_node
#include "../native/cover.c"

int main(void)
{
    static u8 tx[MAIN_BYTES];
    static u16 pixels[240 * 240] = { 0xf81f, 0x1234 };
    static const u8 fixture[] = { 0x3a, 1, 5 };
    struct panel_mipi_dbi_commands init = { fixture, sizeof(fixture) };
    struct spi_device spi = { 25000000 };
    struct backlight_device bl = { &light, { 14 } };
    struct mipi_dbi_dev panel = { .dbi.spi = &spi, .backlight = &bl, .tx_buf = tx };
    driver = (struct beatles_cover){
        .panel = &panel, .mux = &mux, .reset = &reset, .outer = &init, .powered = true
    };
    assert(cover_draw(pixels) < 0 && cover_draw(NULL) < 0 && !opens);
    for (fault = MISSING; fault <= SIZE; fault++) {
        assert(cover_open() == (fault == MISSING ? 14 : fault <= WRONG_MAJOR ? 15 : 16));
        cover_close();
        assert(!refs && !writes && !sleeps);
    }
    fault = OK;
    assert(!cover_open() && cover_open() == 3);
    assert(!light && !mux.level && !driver.hall_token);
    assert(beats_ioctl(&stream, 0, 0) == -ENOTTY);
    assert(beats_write(&stream, NULL, 8, NULL) == -EINVAL);
    assert(cover_draw(pixels) < 0 && !refs && !mux.level); // no Hall provider

    hall.owner = &keys;
    hall.lid = &lid;
    hall.slide = &slide;
    slide.level = 1;
    assert(!cover_open() && !cover_draw(pixels));
    assert(light && mux.level && !memcmp(pixels, tx, sizeof pixels));
    unsigned long deadline = driver.deadline;
    assert(deadline == jiffies + 6000);
    panel.dbi.swap_bytes = true;
    jiffies += 30;
    assert(!cover_draw(pixels) && first_pixel == 0x1ff8 && pixels[0] == 0xf81f);
    assert(driver.deadline == deadline);
    unsigned before = sleeps;
    assert(!cover_draw(NULL) && !cover_draw(NULL) && sleeps == before + 1);
    assert(driver.route == DARK && refs && !light && !mux.level);
    before = queries;
    assert(!cover_draw(pixels) && queries == before + 1 && light && mux.level);
    /* Last frame crosses expiry during a successful transfer. */
    jiffies = driver.deadline - 1;
    transfer_ms = 35;
    assert(!cover_draw(pixels) && driver.route == DARK && !light && !mux.level);
    transfer_ms = 0;
    assert(!cover_draw(NULL) && !cover_draw(pixels));
    hall_irq(&keys, EV_SW);
    beats_expire(&driver.expiry.work);
    assert(cover_draw(pixels) < 0 && !refs && !light && !mux.level);
    assert(driver.repaint && driver.route == INNER);
    assert(!cover_open() && !cover_draw(pixels));
    hall_pause(&keys, true);
    assert(cover_draw(pixels) < 0 && !refs && !light && !mux.level);
    hall_pause(&keys, false);

    for (fault = INTERRUPT; fault <= ZERO; fault++) {
        before = writes;
        assert(!cover_open() && cover_draw(pixels) < 0);
        assert(cover_draw(pixels) < 0 && writes == before + 1 && !refs);
    }
    fault = SLEEP_ERROR;
    assert(!cover_open() && !cover_draw(pixels) && cover_draw(NULL) < 0);
    assert(!refs && !light && !mux.level);
    fault = CLOSE_ERROR;
    assert(!cover_open() && !cover_draw(NULL));
    before = opens;
    assert(cover_draw(pixels) < 0 && !refs && opens == before);
    fault = OK;
    assert(!cover_open() && !cover_draw(pixels) && !cover_draw(NULL));
    fault = VERSION;
    assert(cover_draw(pixels) < 0 && !refs && !light && !mux.level);
    fault = OK;
    assert(!cover_open() && !cover_draw(pixels));
    cover_close();
    cover_close();
    assert(!cover_open() && !cover_draw(pixels));
    hall_detach(&keys);
    beats_expire(&driver.expiry.work);
    assert(cover_draw(pixels) < 0);
    assert(!refs && !light && !mux.level && closes == opens - 1);

    /* The main panel wakes up for the cover: no light until the cover has its
     * picture, and again none when it ends. For itself it lights at once. */
    struct drm_framebuffer screen_fb = { 240, 320 };
    struct drm_shadow_plane_state black = { .base.fb = &screen_fb };
    hall.owner = &keys;
    hall.lid = &lid;
    hall.slide = &slide;
    slide.level = 1;
    panel.dbi.swap_bytes = false;
    driver.repaint = true;
    assert(!cover_open());
    beats_restore(&driver, &black.base);
    assert(!light && driver.repaint);
    assert(!cover_draw(pixels) && light && mux.level);
    assert(!cover_draw(NULL) && !light && refs);
    cover_close();
    assert(!light && !refs && driver.route == INNER && driver.repaint);
    beats_restore(&driver, &black.base);
    assert(light && !driver.repaint);

    /* Off and on again. The main panel sleeps, and its light waits for the glass. */
    struct drm_crtc_state crtc = { true };
    struct drm_simple_display_pipe pipe = { .crtc.state = &crtc, .plane.state = &black.base };
    static const u8 start[] = { 0x36, 1, 0, 0x11, 0, 0, 1, 120, 0x29, 0 };
    struct panel_mipi_dbi_commands settings = { start, sizeof(start) };
    whole = &panel;
    panel.driver_private = &driver;
    driver.inner = &settings;
    screen_nap = true;
    unsigned long from = jiffies;
    beats_disable(&pipe);
    assert(!light && inner == ASLEEP && driver.napping && !driver.powered && !offs);
    jiffies += 50;
    beats_enable(&pipe, &crtc, &black.base);
    assert(light && driver.powered && !driver.napping && !resets);
    assert(inner == ON && !sideways && jiffies == from + NAP_MS + AWAKE_MS + SETTLE_MS);
    /* The cover wakes it as well, and then it sleeps again. */
    beats_disable(&pipe);
    jiffies += 5000;
    assert(!cover_open());
    beats_enable(&pipe, &crtc, &black.base);
    assert(!light && !resets && !cover_draw(pixels) && light && mux.level);
    assert(!cover_draw(NULL));
    beats_disable(&pipe);
    cover_close();
    assert(!light && driver.napping && driver.route == INNER);
    /* Without that it loses its power and starts from nothing. */
    beats_enable(&pipe, &crtc, &black.base);
    screen_nap = false;
    beats_disable(&pipe);
    assert(!driver.napping && offs == 1);
    beats_enable(&pipe, &crtc, &black.base);
    assert(light && resets == 1 && inner == ON && !sideways);
    light = 0;
    driver.repaint = true;
    beats_update(&pipe, &black.base);
    assert(light && !driver.repaint);
    screen_nap = driver.gone = true;
    beats_disable(&pipe);
    assert(!driver.napping && offs == 2);
    return 0;
}
