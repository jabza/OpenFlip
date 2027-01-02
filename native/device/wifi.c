/* Wi-Fi networks and the hotspot, through wpa_supplicant's control socket.
 *
 * wpa_supplicant keeps the saved networks and joins them by itself. This
 * file adds and removes them, tells a wrong password from a missing
 * address, and looks for networks only while the display is lit or something
 * keeps the phone awake.
 * systemd-networkd owns the addresses. Names and passwords never reach a
 * log: errors here are numbers only. */
#define _GNU_SOURCE
#include "internal.h"
#include "radio.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define NETWORK "org.freedesktop.network1"
#define NETWORK_PATH "/org/freedesktop/network1"
#define PROPERTIES "org.freedesktop.DBus.Properties"
#ifndef CONTROL_DIR
#define CONTROL_DIR "/run/openflip-wpa"
#endif
#define SECOND (UINT64_C(1000000) / hurry) /* the tests run faster */
enum { NAME_MAX_BYTES = 32, MAX_NETWORKS = 64, TICK = 10, HOTSPOT_MHZ = 2437, HOTSPOT_IDLE = 600 };

typedef void (*reply_fn)(int arg, const char *reply);
struct command {
    struct command *next;
    reply_fn done;
    int arg;
    size_t size;
    char text[];
};

static struct device *self;
static struct control {
    enum { CLOSED, STATION, ACCESS_POINT } mode;
    int fd;
    bool open;
    unsigned tries;
    sd_event_source *io, *timer;
    struct command *first, **last;
} ctl = {.fd = -1, .last = &ctl.first};

struct ssid { unsigned char bytes[NAME_MAX_BYTES]; size_t size; };
static struct network {
    struct ssid ssid;
    int signal, id;              /* 0..100, number of the saved entry or -1 */
    bool seen, secured;          /* in the last scan, needs a password */
    bool wpa2, wpa3;             /* the kinds of password we can give it */
} networks[MAX_NETWORKS];
static size_t count;

static struct {
    bool active, fresh;  /* somebody asked for it, the entry is new */
    int id, serial;
    unsigned looks;
    struct ssid ssid;
    bool secured;
    bool wpa3, wpa2_next; /* this try is WPA3, WPA2 comes after it */
    bool switching;       /* events are still those of the try before */
    char password[65];
    sd_event_source *timer;
} join = {.id = -1};
static struct {
    int link;
    bool associated, address, late;
    struct ssid ssid;
    sd_event_source *timer, *tick;
    sd_bus_slot *watch, *call;
    bool lit;
    unsigned ticks, wait, pause;
} sta = {.link = DEVICE_OFF};
static struct {
    sd_event_source *idle;
    int inhibit, serial;
} ap = {.inhibit = -1};

static void control_open(void);
static void attached(void);
static void event(const char *text);

static int after(sd_event_source **source, clockid_t clock, uint64_t usec, sd_event_time_handler_t done)
{
    sd_event_source_disable_unref(*source);
    *source = NULL;
    return sd_event_add_time_relative(self->event, source, clock, usec, usec / 10, done, NULL);
}

static void cancel(sd_event_source **source)
{
    *source = sd_event_source_disable_unref(*source);
}

/* ---- control socket: one question at a time, answers in order ---- */

static void drop_command(void)
{
    struct command *c = ctl.first;
    ctl.first = c->next;
    if (!ctl.first) ctl.last = &ctl.first;
    explicit_bzero(c->text, c->size); /* may hold a password */
    free(c);
}

static void control_close(void)
{
    cancel(&ctl.io);
    cancel(&ctl.timer);
    if (ctl.fd >= 0) close(ctl.fd);
    ctl.fd = -1;
    ctl.open = false;
    while (ctl.first) drop_command();
}

static int control_silent(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now; (void)data;
    control_open();
    return 0;
}

static void control_send(void)
{
    if (!ctl.first) return;
    if (send(ctl.fd, ctl.first->text, ctl.first->size, MSG_NOSIGNAL) < 0) {
        after(&ctl.timer, CLOCK_MONOTONIC, SECOND, control_silent);
        return;
    }
    after(&ctl.timer, CLOCK_MONOTONIC, 10 * SECOND, control_silent);
}

__attribute__((format(printf, 3, 4)))
static void say(reply_fn done, int arg, const char *format, ...)
{
    va_list list;
    va_start(list, format);
    int size = vsnprintf(NULL, 0, format, list);
    va_end(list);
    struct command *c = ctl.open && size >= 0 ? malloc(sizeof *c + size + 1) : NULL;
    if (!c) return;
    va_start(list, format);
    vsnprintf(c->text, size + 1, format, list);
    va_end(list);
    *c = (struct command){.done = done, .arg = arg, .size = size};
    bool idle = !ctl.first;
    *ctl.last = c;
    ctl.last = &c->next;
    if (idle) control_send();
}

static int control_read(sd_event_source *s, int fd, uint32_t events, void *data)
{
    (void)s; (void)data;
    static char text[8192];
    ssize_t n = recv(fd, text, sizeof text - 1, MSG_DONTWAIT);
    if (n < 0 && (errno == EAGAIN || errno == EINTR) && !(events & (EPOLLERR | EPOLLHUP))) return 0;
    if (n < 0) {
        /* The unit is starting again or has gone. radio.c hears which. */
        cancel(&ctl.io);
        after(&ctl.timer, CLOCK_MONOTONIC, SECOND, control_silent);
        return 0;
    }
    text[n] = 0;
    if (text[0] == '<') { /* an event: a level, then the text */
        const char *end = strchr(text, '>');
        if (end) event(end + 1);
        return 0;
    }
    if (!ctl.first) return 0;
    reply_fn done = ctl.first->done;
    int arg = ctl.first->arg;
    cancel(&ctl.timer);
    drop_command();
    if (done) done(arg, text);
    explicit_bzero(text, n);
    if (ctl.open && ctl.first && !ctl.timer) control_send();
    return 0;
}

static void attach_done(int arg, const char *reply)
{
    (void)arg;
    if (!strncmp(reply, "OK", 2)) attached();
    else after(&ctl.timer, CLOCK_MONOTONIC, SECOND, control_silent);
}

static int control_retry(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now; (void)data;
    control_open();
    return 0;
}

static void control_open(void)
{
    control_close();
    if (ctl.mode == CLOSED) return;
    struct sockaddr_un to = {.sun_family = AF_UNIX}, from = {.sun_family = AF_UNIX};
    snprintf(to.sun_path, sizeof to.sun_path, "%s/%s", CONTROL_DIR, ctl.mode == STATION ? "wlan0" : "ap0");
    ctl.fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    /* An address of its own in the abstract namespace leaves no file. */
    if (ctl.fd < 0 || bind(ctl.fd, (struct sockaddr *)&from, sizeof from.sun_family) ||
        connect(ctl.fd, (struct sockaddr *)&to, sizeof to)) {
        control_close();
        /* The process was only just started. Then wait less often. */
        after(&ctl.timer, CLOCK_MONOTONIC, ctl.tries++ < 40 ? SECOND / 4 : 10 * SECOND, control_retry);
        return;
    }
    ctl.tries = 0;
    ctl.open = true;
    sd_event_add_io(self->event, &ctl.io, ctl.fd, EPOLLIN, control_read, NULL);
    say(attach_done, 0, "ATTACH");
}

/* ---- names ---- */

/* wpa_supplicant prints a name with \xNN, \n, \" and so on. */
static bool read_ssid(const char *text, size_t length, struct ssid *out)
{
    out->size = 0;
    for (size_t i = 0; i < length; i++) {
        unsigned value = (unsigned char)text[i];
        if (value == '\\' && i + 1 < length) {
            char c = text[++i];
            if (c == 'x' && i + 2 < length) {
                char hex[3] = {text[i + 1], text[i + 2], 0};
                value = strtoul(hex, NULL, 16);
                i += 2;
            } else value = c == 'n' ? '\n' : c == 'r' ? '\r' : c == 't' ? '\t' : c == 'e' ? 27 : (unsigned char)c;
        }
        if (out->size == NAME_MAX_BYTES) return false;
        out->bytes[out->size++] = value;
    }
    return out->size > 0;
}

static size_t utf8_length(const unsigned char *s, size_t left)
{
    unsigned c = s[0], n = c < 0x80 ? 1 : c >= 0xc2 && c < 0xe0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : c >= 0xf0 && c < 0xf5 ? 4 : 0;
    if (!n || n > left || c < ' ' || c == 0x7f) return 0;
    for (unsigned i = 1; i < n; i++)
        if ((s[i] & 0xc0) != 0x80) return 0;
    /* Overlong forms, surrogates and numbers past the last character. */
    if ((c == 0xe0 && s[1] < 0xa0) || (c == 0xed && s[1] > 0x9f) ||
        (c == 0xf0 && s[1] < 0x90) || (c == 0xf4 && s[1] > 0x8f)) return 0;
    return n;
}

/* A name is any 32 bytes. D-Bus and the screen want UTF-8 in one line, so
 * every other byte becomes a question mark. The bytes stay in the list. */
static void show_ssid(const struct ssid *s, char out[33])
{
    size_t i = 0;
    while (i < s->size) {
        size_t n = utf8_length(s->bytes + i, s->size - i);
        if (n) memcpy(out + i, s->bytes + i, n);
        else out[i] = '?';
        i += n ? n : 1;
    }
    out[i] = 0;
}

static bool same_ssid(const struct ssid *a, const struct ssid *b)
{
    return a->size == b->size && !memcmp(a->bytes, b->bytes, a->size);
}

static void hex_ssid(const struct ssid *s, char out[65])
{
    out[0] = 0;
    for (size_t i = 0; i < s->size; i++) sprintf(out + 2 * i, "%02x", s->bytes[i]);
}

static struct network *find(const struct ssid *ssid, bool add)
{
    for (size_t i = 0; i < count; i++)
        if (same_ssid(&networks[i].ssid, ssid)) return &networks[i];
    if (!add || count == MAX_NETWORKS) return NULL;
    networks[count] = (struct network){.ssid = *ssid, .id = -1};
    return &networks[count++];
}

static struct network *find_shown(const char *name)
{
    char shown[33];
    for (size_t i = 0; i < count; i++) {
        show_ssid(&networks[i].ssid, shown);
        if (!strcmp(shown, name)) return &networks[i];
    }
    return NULL;
}

static void drop_unknown(void)
{
    size_t kept = 0;
    for (size_t i = 0; i < count; i++)
        if (networks[i].seen || networks[i].id >= 0) networks[kept++] = networks[i];
    count = kept;
    emit_changed(self, "WifiNetworksChanged");
}

static bool password_ok(const char *s)
{
    size_t n = strlen(s);
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)s[i] < ' ' || s[i] == 0x7f) return false;
    return (n >= 8 && n <= 63) || (n == 64 && strspn(s, "0123456789abcdefABCDEF") == 64);
}

/* A passphrase goes in quotes, which may contain quotes. 64 digits are
 * the key itself. */
static void say_key(reply_fn done, int arg, int id, const char *password)
{
    const char *quote = strlen(password) == 64 ? "" : "\"";
    say(done, arg, "SET_NETWORK %d psk %s%s%s", id, quote, password, quote);
}

/* ---- state ---- */

static void publish(int link)
{
    if (link != sta.link && (link == DEVICE_ON || link == DEVICE_OFF || link == DEVICE_STARTING)) {
        state_string(self, "wifi_name", "");
        state_int(self, "wifi_signal", DEVICE_UNKNOWN);
    }
    sta.link = link;
    state_int(self, "wifi", link);
}

static void publish_joined(void)
{
    if (!sta.associated || join.active) return;
    char shown[33];
    show_ssid(&sta.ssid, shown);
    state_string(self, "wifi_name", shown);
    publish(sta.address ? DEVICE_ONLINE : sta.late ? DEVICE_NO_ADDRESS : DEVICE_JOINING);
}

static int address_late(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now; (void)data;
    cancel(&sta.timer);
    sta.late = true;
    publish_joined();
    return 0;
}

static void set_address(const char *state)
{
    bool address = !strcmp(state, "routable");
    if (address == sta.address) return;
    sta.address = address;
    sta.late = false;
    cancel(&sta.timer);
    if (!address && sta.associated) after(&sta.timer, CLOCK_MONOTONIC, 20 * SECOND, address_late);
    publish_joined();
}

static int link_changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *interface, *key, *state;
    if (sd_bus_message_read(m, "s", &interface) < 0 || strcmp(interface, NETWORK ".Link") ||
        sd_bus_message_enter_container(m, 'a', "{sv}") < 0) return 0;
    while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
        if (sd_bus_message_read(m, "s", &key) < 0) return 0;
        if (strcmp(key, "AddressState")) sd_bus_message_skip(m, "v");
        else if (sd_bus_message_read(m, "v", "s", &state) >= 0) set_address(state);
        sd_bus_message_exit_container(m);
    }
    return 0;
}

static int link_address(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *state;
    sta.call = sd_bus_slot_unref(sta.call);
    if (!sd_bus_message_is_method_error(m, NULL) && sd_bus_message_read(m, "v", "s", &state) >= 0)
        set_address(state);
    return 0;
}

static int link_found(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    int index;
    const char *path;
    sta.call = sd_bus_slot_unref(sta.call);
    if (sd_bus_message_is_method_error(m, NULL) || sd_bus_message_read(m, "io", &index, &path) < 0) return 0;
    sta.watch = sd_bus_slot_unref(sta.watch);
    sd_bus_match_signal_async(self->bus, &sta.watch, NETWORK, path, PROPERTIES, "PropertiesChanged",
                              link_changed, NULL, NULL);
    sd_bus_call_method_async(self->bus, &sta.call, NETWORK, path, PROPERTIES, "Get", link_address, NULL,
                             "ss", NETWORK ".Link", "AddressState");
    return 0;
}

static void watch_address(void)
{
    /* The interface gets a new number whenever the radio starts again. */
    sta.call = sd_bus_slot_unref(sta.call);
    sd_bus_call_method_async(self->bus, &sta.call, NETWORK, NETWORK_PATH, NETWORK ".Manager",
                             "GetLinkByName", link_found, NULL, "s", "wlan0");
}

/* ---- lists ---- */

static const char *value_of(const char *reply, const char *key, size_t *length)
{
    size_t n = strlen(key);
    for (const char *line = reply; line && *line; line = strchr(line, '\n'), line = line ? line + 1 : NULL)
        if (!strncmp(line, key, n) && line[n] == '=') {
            *length = strcspn(line + n + 1, "\n");
            return line + n + 1;
        }
    return NULL;
}

static int percent(int dbm)
{
    int value = 2 * (dbm + 100);
    return value < 0 ? 0 : value > 100 ? 100 : value;
}

static bool has(const char *text, size_t length, const char *word)
{
    return memmem(text, length, word, strlen(word)) != NULL;
}

static void join_with(bool wpa3);

static void scan_read(void)
{
    /* wpa_supplicant looked for WPA2 in vain, but this is WPA3: a hidden
     * network that answered now, or a saved one whose router was changed. */
    const struct network *w = join.active && join.looks && join.id >= 0 ? find(&join.ssid, false) : NULL;
    if (w && w->wpa3 && !w->wpa2 && join.secured && !join.wpa3) join_with(true);
    drop_unknown();
}

static void bss_page(int from, const char *reply)
{
    int last = -1;
    for (const char *entry = reply; *entry;) {
        const char *end = strstr(entry, "\n====\n"), *stop = strstr(entry, "\n####\n");
        if (!end || (stop && stop < end)) end = stop;
        size_t size = end ? (size_t)(end - entry) + 1 : strlen(entry);
        char *text = strndup(entry, size);
        if (!text) return;
        size_t n, f = 0;
        const char *id = value_of(text, "id", &n), *level = value_of(text, "level", &n);
        const char *flags = value_of(text, "flags", &f), *name = value_of(text, "ssid", &n);
        struct ssid ssid;
        if (id) last = atoi(id);
        /* A hidden network has an empty name or only zeros. */
        if (id && level && flags && name && read_ssid(name, n, &ssid) && ssid.bytes[0]) {
            struct network *w = find(&ssid, true);
            if (w) {
                if (!w->seen) w->signal = w->secured = w->wpa2 = w->wpa3 = 0;
                int signal = percent(atoi(level));
                if (signal > w->signal) w->signal = signal;
                w->seen = true;
                w->secured |= has(flags, f, "WPA") || has(flags, f, "WEP") || has(flags, f, "RSN");
                w->wpa2 |= has(flags, f, "PSK");
                w->wpa3 |= has(flags, f, "SAE");
            }
        }
        free(text);
        if (!end) break;
        entry = end + 6;
    }
    if (last >= from) say(bss_page, last + 1, "BSS RANGE=%d- MASK=0x21881", last + 1); /* number, level, flags, name */
    else scan_read();
}

static void read_scan(void)
{
    for (size_t i = 0; i < count; i++) networks[i].seen = false;
    say(bss_page, 0, "BSS RANGE=0- MASK=0x21881");
}

/* Entries to remove: every one of this name except `keep`. */
static struct { bool asked, active; int keep; struct ssid ssid; } prune;

static void prune_later(int keep, const struct ssid *ssid)
{
    prune.asked = true;
    prune.active = false;
    prune.keep = keep;
    prune.ssid = *ssid;
}

static void saved_page(int from, const char *reply)
{
    int last = -1;
    if (!from) {
        for (size_t i = 0; i < count; i++) networks[i].id = -1;
        /* Only with the first page. A list that was half read when somebody
         * asked would miss the entries before. */
        prune.active = prune.asked;
        prune.asked = false;
    }
    for (const char *line = strchr(reply, '\n'); line && line[1]; line = strchr(line + 1, '\n')) {
        const char *name = strchr(line + 1, '\t');
        struct ssid ssid;
        if (!name) break;
        last = atoi(line + 1);
        if (!read_ssid(name + 1, strcspn(name + 1, "\t\n"), &ssid)) continue;
        if (prune.active && last != prune.keep && same_ssid(&ssid, &prune.ssid)) {
            say(NULL, 0, "REMOVE_NETWORK %d", last);
            continue;
        }
        struct network *w = find(&ssid, true);
        if (w) w->id = last;
    }
    if (last >= 0) {
        say(saved_page, last + 1, "LIST_NETWORKS LAST_ID=%d", last);
        return;
    }
    if (prune.active) say(NULL, 0, "SAVE_CONFIG");
    prune.active = false;
    drop_unknown();
}

static void read_saved(void)
{
    say(saved_page, 0, "LIST_NETWORKS");
}

/* ---- joining ---- */

static void stop_join(void)
{
    join.active = join.switching = false;
    cancel(&join.timer);
    explicit_bzero(join.password, sizeof join.password);
}

static void join_failed(int link)
{
    if (!join.active) return;
    if (join.wpa2_next && join.id >= 0) {
        /* The network offers both. Whatever went wrong with WPA3, even a
         * password it did not like: WPA2 has the last word. */
        join_with(false);
        return;
    }
    stop_join();
    if (join.fresh && join.id >= 0) say(NULL, 0, "REMOVE_NETWORK %d", join.id);
    join.id = -1;
    say(NULL, 0, "ENABLE_NETWORK all"); /* back to whatever was saved */
    read_saved();
    sta.wait = 1;
    publish(link);
}

static int join_late(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now; (void)data;
    join_failed(DEVICE_FAILED);
    return 0;
}

static void signal_read(int arg, const char *reply)
{
    (void)arg;
    size_t n;
    const char *rssi = value_of(reply, "RSSI", &n);
    if (rssi && sta.associated) state_int(self, "wifi_signal", percent(atoi(rssi)));
}

static void status(int arg, const char *reply)
{
    (void)arg;
    size_t n;
    const char *state = value_of(reply, "wpa_state", &n);
    if (!state || n != 9 || strncmp(state, "COMPLETED", 9)) return;
    const char *id = value_of(reply, "id", &n), *name = value_of(reply, "ssid", &n);
    struct ssid ssid;
    if (!id || !name || !read_ssid(name, n, &ssid)) return;
    if (join.active && atoi(id) != join.id) return; /* still the previous one */
    sta.associated = true;
    sta.ssid = ssid;
    sta.address = sta.late = false;
    sta.pause = 0;
    after(&sta.timer, CLOCK_MONOTONIC, 20 * SECOND, address_late);
    watch_address();
    say(signal_read, 0, "SIGNAL_POLL");
    if (join.active) {
        stop_join();
        bool forgets = (prune.asked || prune.active) && prune.keep < 0;
        if (!forgets) prune_later(join.id, &ssid);
        say(NULL, 0, "ENABLE_NETWORK all");
    }
    read_saved();
    publish_joined();
}

static void set_done(int serial, const char *reply)
{
    if (serial == join.serial && strncmp(reply, "OK", 2)) join_failed(DEVICE_FAILED);
}

static void select_network(void)
{
    join.looks = 0;
    after(&join.timer, CLOCK_MONOTONIC, (join.wpa2_next ? 15 : 30) * SECOND, join_late);
    say(set_done, join.serial, "SELECT_NETWORK %d", join.id);
}

/* WPA3 cannot do without protected management frames. The radio's driver
 * has them only since kernel patch 0402, so WPA2 leaves them off. */
static void set_security(void)
{
    say(set_done, join.serial, "SET_NETWORK %d key_mgmt %s", join.id,
        !join.secured ? "NONE" : join.wpa3 ? "SAE" : "WPA-PSK");
    if (join.secured) say(set_done, join.serial, "SET_NETWORK %d ieee80211w %d", join.id, join.wpa3 ? 2 : 0);
}

static void switched(int serial, const char *reply)
{
    (void)reply;
    if (serial == join.serial) join.switching = false;
}

/* Try again the other way. The entry already has the password. */
static void join_with(bool wpa3)
{
    join.serial++; /* answers to the first try count no more */
    join.wpa3 = wpa3;
    join.wpa2_next = false;
    join.switching = true;
    /* Selecting the entry it is busy with would do nothing. */
    say(switched, join.serial, "DISABLE_NETWORK %d", join.id);
    set_security();
    select_network();
}

static void added(int serial, const char *reply)
{
    char hex[65], *end;
    int id = strtol(reply, &end, 10);
    if (end == reply || id < 0) {
        if (serial == join.serial) join_failed(DEVICE_FAILED);
        return;
    }
    if (serial != join.serial || !join.active) { /* asked for another one meanwhile */
        say(NULL, 0, "REMOVE_NETWORK %d", id);
        return;
    }
    join.id = id;
    hex_ssid(&join.ssid, hex);
    say(set_done, serial, "SET_NETWORK %d ssid %s", id, hex);
    /* Ask for it by name too. A hidden network answers nothing else. */
    const struct network *w = find(&join.ssid, false);
    if (!w || !w->seen) say(set_done, serial, "SET_NETWORK %d scan_ssid 1", id);
    set_security();
    if (join.secured) say_key(set_done, serial, id, join.password);
    explicit_bzero(join.password, sizeof join.password);
    select_network();
}

int wifi_join_network(struct device *d, const char *name, const char *password)
{
    (void)d;
    if (ctl.mode != STATION || !ctl.open) return -ENETDOWN;
    struct network *w = find_shown(name);
    struct ssid ssid = {.size = strlen(name)};
    if (w) ssid = w->ssid;
    else if (!ssid.size || ssid.size > NAME_MAX_BYTES) return -EINVAL;
    else memcpy(ssid.bytes, name, ssid.size);
    bool given = password && *password, seen = w && w->seen;
    bool secured = seen ? w->secured : given, fresh = given || !w || w->id < 0;
    if (fresh && seen && secured && !w->wpa2 && !w->wpa3) {
        /* A company login or WEP. */
        publish(DEVICE_FAILED);
        return -EOPNOTSUPP;
    }
    if (fresh && secured && !(given && password_ok(password))) {
        publish(DEVICE_WRONG_PASSWORD);
        return -EINVAL;
    }

    /* Replace an attempt that still runs. */
    if (join.active && join.fresh && join.id >= 0) say(NULL, 0, "REMOVE_NETWORK %d", join.id);
    stop_join();
    join.serial++;
    join.id = -1;
    join.active = true;
    join.fresh = fresh;
    join.ssid = ssid;
    join.secured = secured;
    join.wpa3 = fresh && seen && w->wpa3;
    join.wpa2_next = join.wpa3 && w->wpa2;
    sta.associated = false;
    cancel(&sta.timer);
    char shown[33];
    show_ssid(&ssid, shown);
    publish(DEVICE_JOINING);
    state_string(self, "wifi_name", shown);
    if (join.fresh) {
        if (secured) snprintf(join.password, sizeof join.password, "%s", password);
        say(added, join.serial, "ADD_NETWORK");
    } else {
        join.id = w->id;
        select_network();
    }
    return 0;
}

int wifi_forget_network(struct device *d, const char *name)
{
    (void)d;
    if (ctl.mode != STATION || !ctl.open) return -ENETDOWN;
    struct network *w = find_shown(name);
    if (!w || w->id < 0) return -ENOENT;
    if (join.active && same_ssid(&join.ssid, &w->ssid)) join_failed(DEVICE_FAILED);
    prune_later(-1, &w->ssid);
    read_saved();
    return 0;
}

static void scan_done(int arg, const char *reply)
{
    (void)arg;
    /* One is running already, or the driver is busy joining. */
    if (strncmp(reply, "OK", 2)) sta.wait = 1;
}

int wifi_scan_start(struct device *d)
{
    (void)d;
    if (ctl.mode != STATION || !ctl.open) return -ENETDOWN;
    say(scan_done, 0, "SCAN");
    return 0;
}

static int by_rank(const void *a, const void *b)
{
    const struct network *x = *(struct network *const *)a, *y = *(struct network *const *)b;
    bool jx = sta.associated && same_ssid(&x->ssid, &sta.ssid), jy = sta.associated && same_ssid(&y->ssid, &sta.ssid);
    if (jx != jy) return jy - jx;
    return (y->seen ? y->signal : -1) - (x->seen ? x->signal : -1);
}

int wifi_networks(struct device *d, sd_bus_message *reply)
{
    (void)d;
    struct network *order[MAX_NETWORKS];
    for (size_t i = 0; i < count; i++) order[i] = &networks[i];
    qsort(order, count, sizeof *order, by_rank);
    int r = sd_bus_message_open_container(reply, 'a', "(subbb)");
    for (size_t i = 0; r >= 0 && i < count; i++) {
        const struct network *w = order[i];
        char shown[33];
        show_ssid(&w->ssid, shown);
        r = sd_bus_message_append(reply, "(subbb)", shown, w->seen ? (unsigned)w->signal : 0u,
                                  w->secured, w->id >= 0, sta.associated && same_ssid(&w->ssid, &sta.ssid));
    }
    return r < 0 ? r : sd_bus_message_close_container(reply);
}

/* ---- every ten seconds, while the display is lit or the phone is kept awake ---- */

static int tick(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now; (void)data;
    after(&sta.tick, CLOCK_MONOTONIC, TICK * SECOND, tick);
    bool was = sta.lit;
    sta.lit = !lights_dark(self) || power_held();
    if (!sta.lit || !ctl.open) return 0;
    if (sta.associated) {
        publish_joined(); /* a refused request was shown long enough */
        if (!was || sta.ticks++ % 3 == 0) say(signal_read, 0, "SIGNAL_POLL");
        return 0;
    }
    bool saved = false;
    for (size_t i = 0; i < count; i++) saved |= networks[i].id >= 0;
    if (join.active || !saved) return 0;
    /* Out of reach: look after 10 s, 20 s, 40 s and at last every 5
     * minutes. Opening the phone starts over. */
    if (!was) sta.wait = sta.pause = 0;
    if (sta.wait) sta.wait--;
    if (sta.wait) return 0;
    sta.pause = sta.pause ? (sta.pause < 16 ? 2 * sta.pause : 30) : 1;
    sta.wait = sta.pause;
    say(scan_done, 0, "SCAN");
    return 0;
}

/* ---- hotspot ---- */

static char random_letter(void)
{
    static const char letters[] = "abcdefghjkmnpqrstuvwxyz23456789"; /* nothing that looks alike */
    unsigned char byte;
    do if (getrandom(&byte, 1, 0) != 1) abort();
    while (byte >= 256 - 256 % (sizeof letters - 1));
    return letters[byte % (sizeof letters - 1)];
}

int hotspot_read(struct device *d, char name[33], char password[64])
{
    if (!setting_string(d, "hotspot_name", name, 33) || !name[0]) {
        strcpy(name, "OpenFlip");
        setting_set_string(d, "hotspot_name", name);
    }
    if (!setting_string(d, "hotspot_password", password, 64) || !password_ok(password)) {
        for (int i = 0; i < 10; i++) password[i] = random_letter();
        password[10] = 0;
        setting_set_string(d, "hotspot_password", password);
    }
    return 0;
}

static void hotspot_failed(void)
{
    state_int(self, "hotspot", DEVICE_FAILED);
}

static void ap_set(int serial, const char *reply)
{
    if (serial == ap.serial && strncmp(reply, "OK", 2)) hotspot_failed();
}

static void ap_added(int serial, const char *reply)
{
    char name[33], password[64], hex[65], *end;
    int id = strtol(reply, &end, 10);
    if (end == reply) hotspot_failed();
    if (end == reply || serial != ap.serial) return;
    hotspot_read(self, name, password);
    struct ssid ssid = {.size = strlen(name)};
    memcpy(ssid.bytes, name, ssid.size);
    hex_ssid(&ssid, hex);
    say(ap_set, serial, "SET_NETWORK %d ssid %s", id, hex);
    say(ap_set, serial, "SET_NETWORK %d mode 2", id);
    say(ap_set, serial, "SET_NETWORK %d frequency %d", id, HOTSPOT_MHZ);
    say(ap_set, serial, "SET_NETWORK %d key_mgmt WPA-PSK", id);
    say(ap_set, serial, "SET_NETWORK %d proto RSN", id);
    say(ap_set, serial, "SET_NETWORK %d pairwise CCMP", id);
    say(ap_set, serial, "SET_NETWORK %d group CCMP", id);
    say_key(ap_set, serial, id, password);
    explicit_bzero(password, sizeof password);
    say(ap_set, serial, "SELECT_NETWORK %d", id);
}

static void hotspot_setup(void)
{
    ap.serial++;
    say(NULL, 0, "REMOVE_NETWORK all");
    say(ap_added, ap.serial, "ADD_NETWORK");
}

int hotspot_settings(struct device *d, const char *name, const char *password)
{
    size_t n = strlen(name);
    /* No password keeps the one there is. An open hotspot is not offered. */
    if (!n || n > NAME_MAX_BYTES || (password && (!password_ok(password) || strlen(password) > 63))) return -EINVAL;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)name[i] < ' ' || name[i] == 0x7f) return -EINVAL;
    setting_set_string(d, "hotspot_name", name);
    if (password) setting_set_string(d, "hotspot_password", password);
    if (ctl.mode == ACCESS_POINT && ctl.open) hotspot_setup();
    return 0;
}

static int hotspot_idle(sd_event_source *s, uint64_t now, void *data);

static void first_client(int arg, const char *reply)
{
    (void)arg;
    /* The first line is the address of a client, if there is one. */
    if (strchr(reply, ':')) after(&ap.idle, CLOCK_BOOTTIME, HOTSPOT_IDLE * SECOND, hotspot_idle);
    else radio_set(self, "hotspot", false);
}

static int hotspot_idle(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now; (void)data;
    cancel(&ap.idle);
    if (ctl.open) say(first_client, 0, "STA-FIRST");
    else radio_set(self, "hotspot", false);
    return 0;
}

/* ---- events ---- */

static const char *begins(const char *text, const char *word)
{
    size_t n = strlen(word);
    return strncmp(text, word, n) ? NULL : text + n;
}

static void event(const char *text)
{
    const char *rest;
    if (ctl.mode == ACCESS_POINT) {
        if (begins(text, "AP-ENABLED")) state_int(self, "hotspot", DEVICE_ON);
        else if (begins(text, "AP-DISABLED")) state_int(self, "hotspot", DEVICE_STARTING);
        else if (!begins(text, "AP-STA-CONNECTED") && !begins(text, "AP-STA-DISCONNECTED")) return;
        after(&ap.idle, CLOCK_BOOTTIME, HOTSPOT_IDLE * SECOND, hotspot_idle);
        return;
    }
    if (begins(text, "CTRL-EVENT-CONNECTED")) say(status, 0, "STATUS");
    else if (begins(text, "CTRL-EVENT-SCAN-RESULTS")) read_scan();
    else if (begins(text, "CTRL-EVENT-DISCONNECTED")) {
        sta.associated = sta.address = false;
        cancel(&sta.timer);
        if (!join.active && (sta.link == DEVICE_ONLINE || sta.link == DEVICE_JOINING || sta.link == DEVICE_NO_ADDRESS))
            publish(DEVICE_ON);
        drop_unknown();
    } else if (join.switching) {
        /* One refusal can bring several events. The rest of them must not
         * end the try that follows. */
    } else if (begins(text, "CTRL-EVENT-NETWORK-NOT-FOUND")) {
        if (!join.active) return;
        if (++join.looks < 4) say(scan_done, 0, "SCAN");
        else join_failed(DEVICE_FAILED);
    } else if ((rest = begins(text, "CTRL-EVENT-SSID-TEMP-DISABLED id="))) {
        /* The name stands in quotes and cannot contain one unescaped. Look
         * for the reason behind it, or a neighbour could write his own. */
        const char *quote = strrchr(rest, '"');
        bool key = quote && strstr(quote, "reason=WRONG_KEY");
        int link = key ? DEVICE_WRONG_PASSWORD : DEVICE_FAILED;
        if (join.active && atoi(rest) == join.id) join_failed(link);
        else if (!join.active && !sta.associated && key) publish(link);
    } else if ((rest = begins(text, "CTRL-EVENT-AUTH-REJECT "))) {
        /* WPA3 checks the password before it connects. In the second step a
         * refusal (15, from some routers 1) means the password. WPA2 never
         * gets here: its first step has no password. */
        const char *sae = strstr(rest, " auth_type=3 auth_transaction=");
        unsigned step, code;
        if (!sae || sscanf(sae, " auth_type=3 auth_transaction=%u status_code=%u", &step, &code) != 2) return;
        bool key = step == 2 && (code == 15 || code == 1);
        if (join.active && (key || join.wpa2_next)) join_failed(key ? DEVICE_WRONG_PASSWORD : DEVICE_FAILED);
        else if (!join.active && !sta.associated && key) publish(DEVICE_WRONG_PASSWORD);
    }
}

static void attached(void)
{
    if (ctl.mode == ACCESS_POINT) {
        hotspot_setup();
        return;
    }
    /* This file decides when to look again, see tick(). */
    say(NULL, 0, "SCAN_INTERVAL 3600");
    /* Both ways to turn a WPA3 password into a point. Routers want either. */
    say(NULL, 0, "SET sae_pwe 2");
    publish(DEVICE_ON);
    say(status, 0, "STATUS"); /* joined before this service started */
    read_saved();
    read_scan();
    sta.lit = false;
    after(&sta.tick, CLOCK_MONOTONIC, TICK * SECOND, tick);
}

/* ---- units ---- */

void wifi_unit(struct device *d, int link)
{
    self = d;
    stop_join();
    join.id = -1;
    prune.asked = prune.active = false;
    sta.associated = sta.address = sta.late = false;
    cancel(&sta.timer);
    cancel(&sta.tick);
    sta.call = sd_bus_slot_unref(sta.call);
    sta.watch = sd_bus_slot_unref(sta.watch);
    if (ctl.mode == STATION || link == DEVICE_ON) {
        ctl.mode = link == DEVICE_ON ? STATION : CLOSED;
        ctl.tries = 0;
        control_open();
    }
    publish(link == DEVICE_ON ? DEVICE_STARTING : link);
    if (link != DEVICE_ON && count) {
        count = 0;
        emit_changed(self, "WifiNetworksChanged");
    }
}

void hotspot_unit(struct device *d, int link)
{
    self = d;
    cancel(&ap.idle);
    if (ctl.mode == ACCESS_POINT || link == DEVICE_ON) {
        ctl.mode = link == DEVICE_ON ? ACCESS_POINT : CLOSED;
        ctl.tries = 0;
        control_open();
    }
    /* Clients lose the network when the phone sleeps. */
    if (link == DEVICE_ON) {
        if (ap.inhibit < 0) ap.inhibit = power_inhibit(d, "hotspot");
        after(&ap.idle, CLOCK_BOOTTIME, HOTSPOT_IDLE * SECOND, hotspot_idle);
    } else if (ap.inhibit >= 0) {
        close(ap.inhibit);
        ap.inhibit = -1;
    }
    state_int(d, "hotspot", link == DEVICE_ON ? DEVICE_STARTING : link);
}

int wifi_start(struct device *d)
{
    self = d; /* radio_start() has already told both units */
    return 0;
}
