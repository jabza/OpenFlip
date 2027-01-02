#pragma once
/* What main.c, state.c, battery.c, lights.c, power.c, storage.c, vpn.c,
 * the files of the location and netlink.c share
 * among themselves. Everything another module may use is in module.h. */
#include "module.h"
#include <sys/types.h>

#define DEVICE "org.openflip.Device1"
#define DEVICE_PATH "/org/openflip/Device1"

/* One line in the journal. Never a password, a network name or a number. */
void note(const char *format, ...) __attribute__((format(printf, 1, 2)));

/* Arms *source once, ms from now. None of these wakes a sleeping phone.
 * Tests divide every delay by `hurry`. */
extern unsigned hurry;
int timer_arm(struct device *, sd_event_source **source, unsigned ms, sd_event_time_handler_t);
void timer_stop(sd_event_source *source);

/* Visits every entry of a class directory until visit returns nonzero. */
typedef int class_visit(struct device *, const char *path, const char *name, void *data);
int class_each(struct device *, const char *class, class_visit *visit, void *data);
int attr_int(struct device *, const char *path, int fallback);

int state_start(struct device *);               /* reads the kept settings */
int state_append(struct device *, sd_bus_message *reply); /* a{sv} */
void settings_flush(struct device *);

/* Files of their own, complete before they take the old one's name. kept:
 * also on the flash. group: may read it, 0 for root alone. */
int file_write(const char *path, const void *data, size_t size, unsigned group, bool kept);
void public_dir(const char *path);               /* one that systemd-networkd can read */
ssize_t file_read(const char *path, char *out, size_t size); /* ends it with a 0, -EFBIG if it doesn't fit */
void kept_path(struct device *, const char *name, char out[512]); /* beside the service's own folder */

/* netlink.c: what systemd-networkd does not tell. 0 or -errno. */
int link_delete(const char *interface);
int tunnel_guard(bool closed, const char *through); /* nothing beside the tunnel */
#define TUNNEL_MARK 0xca6c      /* 51820, as wg-quick has it. On the tunnel's own traffic */
int64_t tunnel_handshake(const char *interface); /* Unix seconds of the last one, 0 for none */
int tunnel_endpoint(const char *interface, const uint8_t key[32], int family, const void *address, uint16_t port);

void battery_refresh(struct device *);
unsigned battery_next_look(void);                /* seconds a phone asleep may go without one, 0: for ever */
void storage_refresh(struct device *);
void lights_refresh(struct device *);           /* a LED, backlight or vibrator came or went */
void lights_stop(struct device *);
bool lights_busy(void);                         /* torch on or vibrator running */
void lights_screen(struct device *);            /* the screen may have gone dark or come back */
bool lights_dark(struct device *);              /* the screen is blank. False when unknown */
void power_check(struct device *);              /* something that keeps the phone awake changed */
