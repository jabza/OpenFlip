/* Published values, kept settings and small file helpers. */
#define _GNU_SOURCE
#include "internal.h"
#include "client.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { VALUES = 64, SETTINGS = 64, FILE_MAX = 16384, SAVE_MS = 1000 };

static struct value { char key[32]; bool text, changed; int number; char *string; } values[VALUES];
static struct setting { char key[32]; char *value; } settings[SETTINGS];
static unsigned value_count, setting_count;
static sd_event_source *flush_source, *save_source;
static bool unsaved;
unsigned hurry = 1;

void note(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
}

int timer_arm(struct device *d, sd_event_source **source, unsigned ms, sd_event_time_handler_t handler)
{
    /* A long wait may slip by a tenth, so that it can share a wakeup. */
    uint64_t wait = (uint64_t)ms * 1000 / hurry, slack = ms >= 10000 ? wait / 10 : 1000;
    int rc = 0;
    if (!*source)
        rc = sd_event_add_time_relative(d->event, source, CLOCK_MONOTONIC, wait, slack, handler, d);
    else
        rc = sd_event_source_set_time_relative(*source, wait);
    if (rc >= 0) rc = sd_event_source_set_enabled(*source, SD_EVENT_ONESHOT);
    if (rc < 0) note("timer: %s", strerror(-rc));
    return rc;
}

void timer_stop(sd_event_source *source)
{
    if (source) sd_event_source_set_enabled(source, SD_EVENT_OFF);
}

static int attr_open(struct device *d, const char *path, int flags)
{
    char full[512];
    if (snprintf(full, sizeof full, "%s/%s", d->sysfs, path) >= (int)sizeof full) return -ENAMETOOLONG;
    int fd = open(full, flags | O_CLOEXEC);
    return fd < 0 ? -errno : fd;
}

/* No retry on EINTR: power.c uses a signal to end a read that would block. */
int attr_read(struct device *d, const char *path, char *out, size_t size)
{
    *out = 0;
    int fd = attr_open(d, path, O_RDONLY);
    if (fd < 0) return fd;
    ssize_t n = read(fd, out, size - 1);
    int error = n < 0 ? -errno : 0;
    close(fd);
    if (n < 0) n = 0;
    while (n && (out[n - 1] == '\n' || out[n - 1] == ' ')) --n;
    out[n] = 0;
    return error;
}

int attr_write(struct device *d, const char *path, const char *value)
{
    /* O_TRUNC only matters to the plain files of a test tree. */
    int fd = attr_open(d, path, O_WRONLY | O_TRUNC);
    if (fd < 0) return fd;
    int error = write(fd, value, strlen(value)) < 0 ? -errno : 0;
    close(fd);
    return error;
}

int attr_int(struct device *d, const char *path, int fallback)
{
    char text[32], *end;
    if (attr_read(d, path, text, sizeof text) < 0 || !*text) return fallback;
    errno = 0;
    long n = strtol(text, &end, 10);
    return errno || *end || n < -2147483647L || n > 2147483647L ? fallback : (int)n;
}

int class_each(struct device *d, const char *class, class_visit *visit, void *data)
{
    char path[512];
    if (snprintf(path, sizeof path, "%s/%s", d->sysfs, class) >= (int)sizeof path) return 0;
    DIR *dir = opendir(path);
    if (!dir) return 0;
    int rc = 0;
    for (struct dirent *e; !rc && (e = readdir(dir));) {
        if (e->d_name[0] == '.' ||
            snprintf(path, sizeof path, "%s/%s", class, e->d_name) >= (int)sizeof path) continue;
        rc = visit(d, path, e->d_name, data);
    }
    closedir(dir);
    return rc;
}

int file_write(const char *path, const void *data, size_t size, unsigned group, bool kept)
{
    char fresh[512];
    if (snprintf(fresh, sizeof fresh, "%s.new", path) >= (int)sizeof fresh) return -ENAMETOOLONG;
    unlink(fresh);
    int fd = open(fresh, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return -errno;
    bool good = write(fd, data, size) == (ssize_t)size;
    if (good && group) good = !fchown(fd, (uid_t)-1, group) && !fchmod(fd, 0640);
    if (good && kept) good = !fsync(fd);
    int error = good ? 0 : errno ? -errno : -EIO;
    close(fd);
    if (!error && rename(fresh, path)) error = -errno;
    if (error) unlink(fresh);
    return error;
}

/* systemd-networkd reads as a user of its own, and this service's umask keeps
 * others out of what it makes. networkd then goes on without a word. */
void public_dir(const char *path)
{
    if (!mkdir(path, 0755)) chmod(path, 0755);
}

ssize_t file_read(const char *path, char *out, size_t size)
{
    *out = 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -errno;
    ssize_t n = read(fd, out, size);
    close(fd);
    if (n < 0 || (size_t)n == size) {
        *out = 0;
        return n < 0 ? -EIO : -EFBIG;
    }
    out[n] = 0;
    return n;
}

void kept_path(struct device *d, const char *name, char out[512])
{
    if (snprintf(out, 512, "%s/../%s", d->state_dir, name) >= 512) *out = 0;
}

/* ---- published values ---- */

static int flush(sd_event_source *source, void *data)
{
    (void)source;
    struct device *d = data;
    sd_bus_message *m = NULL;
    int rc = sd_bus_message_new_signal(d->bus, &m, DEVICE_PATH, DEVICE, "Changed");
    if (rc >= 0) rc = sd_bus_message_open_container(m, 'a', "{sv}");
    for (unsigned i = 0; rc >= 0 && i < value_count; ++i) {
        struct value *v = values + i;
        if (!v->changed) continue;
        v->changed = false;
        rc = v->text ? sd_bus_message_append(m, "{sv}", v->key, "s", v->string) :
                       sd_bus_message_append(m, "{sv}", v->key, "i", v->number);
    }
    if (rc >= 0) rc = sd_bus_message_close_container(m);
    if (rc >= 0) rc = sd_bus_send(d->bus, m, NULL);
    sd_bus_message_unref(m);
    if (rc < 0) note("state signal: %s", strerror(-rc));
    /* A call that ended or a cable that went may let the phone sleep now. */
    power_check(d);
    vpn_check(d);
    location_check(d);
    return 0;
}

static struct value *value_slot(const char *key)
{
    for (unsigned i = 0; i < value_count; ++i)
        if (!strcmp(values[i].key, key)) return values + i;
    if (value_count == VALUES || strlen(key) >= sizeof values->key) {
        note("state: no room for %s", key);
        return NULL;
    }
    struct value *v = values + value_count++;
    *v = (struct value){.number = DEVICE_UNKNOWN};
    strcpy(v->key, key);
    return v;
}

static void changed(struct device *d, struct value *v)
{
    v->changed = true;
    /* After everything else that is ready, so one turn makes one signal. */
    if (!flush_source && (sd_event_add_defer(d->event, &flush_source, flush, d) < 0 ||
                          sd_event_source_set_priority(flush_source, SD_EVENT_PRIORITY_NORMAL + 10) < 0))
        return;
    sd_event_source_set_enabled(flush_source, SD_EVENT_ONESHOT);
}

void state_int(struct device *d, const char *key, int number)
{
    struct value *v = value_slot(key);
    if (!v || v->number == number) return;
    v->number = number;
    changed(d, v);
}

void state_string(struct device *d, const char *key, const char *text)
{
    struct value *v = value_slot(key);
    if (!v || (v->string && !strcmp(v->string, text))) return;
    char *copy = strdup(text);
    if (!copy) return;
    bool first = !v->string;
    free(v->string);
    v->string = copy;
    v->text = true;
    if (!first || *text) changed(d, v);
}

int state_get(struct device *d, const char *key)
{
    (void)d;
    for (unsigned i = 0; i < value_count; ++i)
        if (!strcmp(values[i].key, key)) return values[i].number;
    return DEVICE_UNKNOWN;
}

int state_append(struct device *d, sd_bus_message *m)
{
    (void)d;
    int rc = sd_bus_message_open_container(m, 'a', "{sv}");
    for (unsigned i = 0; rc >= 0 && i < value_count; ++i)
        rc = values[i].text ? sd_bus_message_append(m, "{sv}", values[i].key, "s", values[i].string) :
                              sd_bus_message_append(m, "{sv}", values[i].key, "i", values[i].number);
    return rc < 0 ? rc : sd_bus_message_close_container(m);
}

void emit_changed(struct device *d, const char *signal)
{
    int rc = sd_bus_emit_signal(d->bus, DEVICE_PATH, DEVICE, signal, NULL);
    if (rc < 0) note("%s: %s", signal, strerror(-rc));
}

/* ---- kept settings ---- */

static struct setting *setting_slot(const char *key)
{
    for (unsigned i = 0; i < setting_count; ++i)
        if (!strcmp(settings[i].key, key)) return settings + i;
    return NULL;
}

static bool setting_store(const char *key, char *value)
{
    struct setting *s = setting_slot(key);
    if (!s) {
        if (setting_count == SETTINGS || !*key || strlen(key) >= sizeof s->key || strpbrk(key, " \n")) {
            note("settings: cannot keep %s", key);
            free(value);
            return false;
        }
        s = settings + setting_count++;
        strcpy(s->key, key);
    }
    free(s->value);
    s->value = value;
    return true;
}

/* The new file is complete on the flash before it takes the old one's name. */
void settings_flush(struct device *d)
{
    if (!unsaved) return;
    unsaved = false;
    timer_stop(save_source);
    int dir = open(d->state_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int fd = dir < 0 ? -1 : openat(dir, "settings.new", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    FILE *file = fd < 0 ? NULL : fdopen(fd, "w");
    if (!file && fd >= 0) close(fd);
    for (unsigned i = 0; file && i < setting_count; ++i) {
        fprintf(file, "%s ", settings[i].key);
        for (const char *c = settings[i].value; *c; ++c)
            if (*c == '\n') fputs("\\n", file);
            else if (*c == '\\') fputs("\\\\", file);
            else fputc(*c, file);
        fputc('\n', file);
    }
    bool good = file && !fflush(file) && !ferror(file) && !fsync(fileno(file));
    if (file && fclose(file)) good = false;
    if (!good || renameat(dir, "settings.new", dir, "settings") || fsync(dir))
        note("settings: not saved: %s", strerror(errno));
    if (dir >= 0) close(dir);
}

static int save(sd_event_source *source, uint64_t now, void *data)
{
    (void)source; (void)now;
    settings_flush(data);
    return 0;
}

void setting_set_string(struct device *d, const char *key, const char *value)
{
    struct setting *s = setting_slot(key);
    if (s && !strcmp(s->value, value)) return;
    char *copy = strdup(value);
    if (!copy || !setting_store(key, copy)) return;
    /* A held volume key makes one write to the flash, not twenty. */
    if (!unsaved) timer_arm(d, &save_source, SAVE_MS, save);
    unsaved = true;
}

void setting_set(struct device *d, const char *key, int value)
{
    char text[16];
    snprintf(text, sizeof text, "%d", value);
    setting_set_string(d, key, text);
}

bool setting_string(struct device *d, const char *key, char *out, size_t size)
{
    (void)d;
    struct setting *s = setting_slot(key);
    if (!s || strlen(s->value) >= size) return false;
    strcpy(out, s->value);
    return true;
}

int setting_get(struct device *d, const char *key, int fallback)
{
    char text[16], *end;
    if (!setting_string(d, key, text, sizeof text) || !*text) return fallback;
    errno = 0;
    long n = strtol(text, &end, 10);
    return errno || *end || n < -2147483647L || n > 2147483647L ? fallback : (int)n;
}

int state_start(struct device *d)
{
    if (mkdir(d->state_dir, 0700) && errno != EEXIST)
        note("settings: %s: %s", d->state_dir, strerror(errno));
    char path[512], text[FILE_MAX];
    if (snprintf(path, sizeof path, "%s/settings", d->state_dir) >= (int)sizeof path) return -ENAMETOOLONG;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return 0;
    ssize_t n = read(fd, text, sizeof text - 1);
    close(fd);
    text[n > 0 ? n : 0] = 0;
    char *rest = text, *line;
    /* A line cut short by the size limit has no newline and is dropped. */
    while ((line = rest) && (rest = strchr(line, '\n'))) {
        *rest++ = 0;
        char *value = strchr(line, ' ');
        if (!value || value == line) continue;
        *value++ = 0;
        char *out = value;
        for (const char *c = value; *c; ++c)
            *out++ = *c != '\\' || !c[1] ? *c : *++c == 'n' ? '\n' : *c;
        *out = 0;
        char *copy = strdup(value);
        if (copy) setting_store(line, copy);
    }
    return 0;
}
