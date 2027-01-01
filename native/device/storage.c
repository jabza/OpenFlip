/* Memory card and free space. udev and media-card.mount do the mounting.
 * This only watches, so it never holds a card that was pulled out. */
#define _GNU_SOURCE
#include "internal.h"
#include "client.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/statvfs.h>

#define CARD "/media/card"
#define MOUNTS "/proc/self/mountinfo"

static int sd_card(struct device *d, const char *path, const char *name, void *data)
{
    (void)name; (void)data;
    char file[600], text[16];
    /* The phone's own flash is on the same bus. Its type is MMC. */
    snprintf(file, sizeof file, "%s/type", path);
    return !attr_read(d, file, text, sizeof text) && !strcmp(text, "SD");
}

static bool mounted(void)
{
    FILE *file = fopen(MOUNTS, "re");
    char line[1024], where[512];
    bool found = false;
    while (file && !found && fgets(line, sizeof line, file))
        found = sscanf(line, "%*s %*s %*s %*s %511s", where) == 1 && !strcmp(where, CARD);
    if (file) fclose(file);
    return found;
}

static void space(struct device *d, const char *path, const char *free_key, const char *size_key)
{
    struct statvfs fs;
    uint64_t left = 0, size = 0;
    bool known = path && !statvfs(path, &fs);
    if (known) {
        left = (uint64_t)fs.f_bavail * fs.f_frsize >> 20;
        size = (uint64_t)fs.f_blocks * fs.f_frsize >> 20;
    }
    state_int(d, free_key, !known ? DEVICE_UNKNOWN : left > INT_MAX ? INT_MAX : (int)left);
    state_int(d, size_key, !known ? DEVICE_UNKNOWN : size > INT_MAX ? INT_MAX : (int)size);
}

void storage_refresh(struct device *d)
{
    int card = class_each(d, "bus/mmc/devices", sd_card, NULL);
    state_int(d, "card", card);
    /* A card that is gone may stay mounted for a moment. Don't ask it. */
    space(d, card && mounted() ? CARD : NULL, "card_free_mb", "card_mb");
    space(d, d->state_dir, "data_free_mb", "data_mb");
}

static int mounts_changed(sd_event_source *source, int fd, uint32_t events, void *data)
{
    (void)source; (void)fd; (void)events;
    storage_refresh(data);
    return 0;
}

int storage_start(struct device *d)
{
    storage_refresh(d);
    int fd = open(MOUNTS, O_RDONLY | O_CLOEXEC);
    sd_event_source *source = NULL;
    /* proc reports a changed mount table as a priority event. */
    int rc = fd < 0 ? -errno : sd_event_add_io(d->event, &source, fd, EPOLLPRI, mounts_changed, d);
    if (rc >= 0) rc = sd_event_source_set_io_fd_own(source, true);
    if (rc < 0) note("mounts: %s", strerror(-rc));
    return 0;
}
