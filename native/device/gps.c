/* The satellite receiver. It is in the modem's processor, which runs anyway for
 * the sound, and answers over QRTR as the modem's other services do. So it needs
 * neither a SIM card nor the mobile network, and works in flight mode.
 *
 * The protocol is QMI's "LOC" service. Message and field numbers are those of
 * libqmi's data/qmi-service-loc.json and Qualcomm's location_service_v02.h.
 *
 * Its places go to GeoClue as the sentences of a satellite receiver, over a
 * Unix socket. No coordinate ever reaches the journal. */
#define _GNU_SOURCE
#include "internal.h"
#include "location.h"
#include "radio.h"
#include <endian.h>
#include <errno.h>
#include <linux/qrtr.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define SOCKET LOCATION_DIR "/gps"
#ifndef AF_QIPCRTR
#define AF_QIPCRTR 42
#endif

enum { LOC_SERVICE = 0x10, SESSION = 1 };
enum { EVENTS = 0x21, START = 0x22, STOP = 0x23, PLACE = 0x24, SKY = 0x25, WANTS_TIME = 0x28, WANTS_ORBITS = 0x29, WANTS_PLACE = 0x2A,
       ORBITS = 0x35, SOURCES = 0x36, SET_TIME = 0x38, SET_PLACE = 0x39, MODE = 0x4A, OLD_ORBITS = 0xA7 };
enum { REQUEST = 0, RESPONSE = 2, INDICATION = 4 };
enum { RESULT = 2, SATELLITES = 1, HEADER = 7, PART = 1024 };
enum { TICK_MS = 10000, RETRY_S = 30, ANSWER_S = 10, SILENT_S = 120, LISTENERS = 4, DAY_S = 86400, HOUR_S = 3600,
       FORECAST_MAX = 200 * 1024, ROUGHEST = 500 };

static struct {
    struct device *d;
    int fd;
    sd_event_source *io, *timer;
    struct sockaddr_qrtr modem;         /* its service, sq_port 0: not there */
    uint16_t number;
    bool want, ready;                   /* ready: the receiver took the last request */
    int64_t since, failed, heard;
    struct gps_fix fix;
    const char *trouble;                /* why the receiver didn't take the last request */
    char refused[32];
    uint32_t status;                    /* with which it last said that it ended or failed */
    int most;                           /* satellites heard at once, and the best of them in dB */
    double loudest;
    struct device_position hint;
    int listeners[LISTENERS];
    char *orbits;                       /* the forecast on its way into the receiver */
    size_t size, part_size;
    uint16_t part, parts, orbits_message;
    bool answered;                      /* half of what each part is waited for */
    struct load *load;
    char url[256];
    bool plain;                         /* https did not work there */
    int64_t asked;
} gps = {.fd = -1, .listeners = {-1, -1, -1, -1}, .part_size = PART};

/* ---- to GeoClue ---- */

/* Degrees and minutes, as such a receiver writes them. */
static int angle(char *out, size_t size, double value, int digits, const char *sides)
{
    double whole;
    long minutes = lround(modf(fabs(value), &whole) * 60 * 100000); /* rounded once, or there are 60 of them */
    if (minutes == 60 * 100000) minutes = 0, whole += 1;
    return snprintf(out, size, "%0*d%02ld.%05ld,%c", digits, (int)whole, minutes / 100000, minutes % 100000, sides[value < 0]);
}

/* GeoClue makes its accuracy of the field that says how well the satellites
 * stand: 3, 50, 100 or 300 metres. And it takes nothing that seems older than
 * what it has, so the time is the phone's own. */
static size_t sentence(char *out, size_t size, const struct gps_fix *f)
{
    char latitude[40], longitude[40];
    struct tm t;
    time_t now = time(NULL);
    gmtime_r(&now, &t);
    angle(latitude, sizeof latitude, f->at.latitude, 2, "NS");
    angle(longitude, sizeof longitude, f->at.longitude, 3, "EW");
    const char *steps = f->at.accuracy <= 20 ? "5.0" : f->at.accuracy <= 50 ? "10.0" : f->at.accuracy <= 100 ? "20.0" : "30.0";
    int n = snprintf(out, size, "$GPGGA,%02d%02d%02d.00,%s,%s,1,04,%s,,M,,M,,", t.tm_hour, t.tm_min, t.tm_sec,
                     latitude, longitude, steps);
    unsigned sum = 0;
    for (int i = 1; i < n; i++) sum ^= (unsigned char)out[i];
    return (size_t)(n + snprintf(out + n, size - (size_t)n, "*%02X\r\n", sum));
}

static void tell(int i)
{
    char text[128];
    size_t n = sentence(text, sizeof text, &gps.fix);
    if (send(gps.listeners[i], text, n, MSG_NOSIGNAL | MSG_DONTWAIT) == (ssize_t)n) return;
    close(gps.listeners[i]);
    gps.listeners[i] = -1;
}

static int visitor(sd_event_source *s, int fd, uint32_t events, void *data)
{
    (void)s; (void)events; (void)data;
    int who = accept4(fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK), i = 0;
    if (who < 0) return 0;
    /* One that left without a word is still in its place. */
    for (int j = 0; j < LISTENERS; j++) {
        char c;
        if (gps.listeners[j] < 0 || recv(gps.listeners[j], &c, 1, MSG_DONTWAIT)) continue;
        close(gps.listeners[j]);
        gps.listeners[j] = -1;
    }
    while (i < LISTENERS && gps.listeners[i] >= 0) i++;
    if (i == LISTENERS) {
        close(who);
        return 0;
    }
    gps.listeners[i] = who;
    if (gps.fix.when && uptime() - gps.fix.when < 5) tell(i);
    return 0;
}

static int listen_here(void)
{
    struct sockaddr_un at = {.sun_family = AF_UNIX, .sun_path = SOCKET};
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    unlink(SOCKET);
    if (fd < 0) return -errno;
    if (bind(fd, (struct sockaddr *)&at, sizeof at) || chmod(SOCKET, 0660) || listen(fd, LISTENERS) ||
        (geoclue_group() && chown(SOCKET, (uid_t)-1, geoclue_group()))) {
        int error = -errno;
        close(fd);
        return error;
    }
    return sd_event_add_io(gps.d->event, NULL, fd, EPOLLIN, visitor, NULL);
}

/* ---- to the receiver ---- */

struct message { uint16_t id; size_t size; uint8_t bytes[HEADER + PART + 64]; };

static void add(struct message *m, uint8_t type, const void *value, size_t size)
{
    uint16_t length = htole16((uint16_t)size);
    m->bytes[HEADER + m->size] = type;
    memcpy(m->bytes + HEADER + m->size + 1, &length, 2);
    memcpy(m->bytes + HEADER + m->size + 3, value, size);
    m->size += 3 + size;
}
#define ADD(message, type, kind, value) add(message, type, &(kind){value}, sizeof(kind))

/* The kernel takes no other flag here, and with this one it still waits for a
 * modem that reads nothing. The signal ends that, as in power.c. */
static bool ask(struct message *m)
{
    struct itimerval limit = {{0, 500000}, {0, 500000}}, off = {0};
    uint16_t head[3] = {htole16(++gps.number), htole16(m->id), htole16((uint16_t)m->size)};
    m->bytes[0] = REQUEST;
    memcpy(m->bytes + 1, head, sizeof head);
    setitimer(ITIMER_REAL, &limit, NULL);
    bool sent = sendto(gps.fd, m->bytes, HEADER + m->size, MSG_DONTWAIT, (struct sockaddr *)&gps.modem, sizeof gps.modem) >= 0;
    if (!sent && errno != EINTR) gps.trouble = strerror(errno);
    setitimer(ITIMER_REAL, &off, NULL);
    return sent;
}

/* One field of a message. NULL if it isn't there or has another size. */
static const uint8_t *field(const uint8_t *bytes, size_t size, uint8_t type, size_t wanted, size_t *length)
{
    for (size_t at = 0; at + 3 <= size;) {
        size_t n = (size_t)bytes[at + 1] | (size_t)bytes[at + 2] << 8;
        if (at + 3 + n > size) break;
        if (bytes[at] == type) {
            if (length) *length = n;
            return wanted && n != wanted ? NULL : bytes + at + 3;
        }
        at += 3 + n;
    }
    return NULL;
}
#define TAKE(type, out) ((found = field(bytes, size, type, sizeof(out), NULL)) && memcpy(&(out), found, sizeof(out)))

/* With the time it knows at once which satellites to look for. */
static void give_time(void)
{
    struct timespec now;
    struct message m = {.id = SET_TIME};
    if (!radio_clock_right()) return;
    clock_gettime(CLOCK_REALTIME, &now);
    ADD(&m, 0x01, uint64_t, (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000);
    ADD(&m, 0x02, uint32_t, 1000);
    ask(&m);
}

static void give_place(void)
{
    const struct device_position *p = &gps.hint;
    struct message m = {.id = SET_PLACE};
    int64_t age = time(NULL) - p->time;
    if (!p->time || age < 0 || (gps.fix.when && uptime() - gps.fix.when < SILENT_S)) return;
    /* As far as a car gets. What is too old for that helps no more. */
    double metres = p->accuracy + (double)age * 30;
    if (metres > 200000) return;
    ADD(&m, 0x10, double, p->latitude);
    ADD(&m, 0x11, double, p->longitude);
    ADD(&m, 0x12, float, (float)fmax(metres, 50));
    ADD(&m, 0x13, uint8_t, 68);
    ADD(&m, 0x1B, uint64_t, (uint64_t)time(NULL) * 1000);
    ADD(&m, 0x1D, uint32_t, 6); /* from elsewhere */
    ask(&m);
}

/* ---- the forecast of the satellites' orbits, which saves the receiver minutes ---- */

static void orbits_end(void)
{
    free(gps.orbits);
    gps.orbits = NULL;
}

static void orbits_part(void)
{
    struct message m = {.id = gps.orbits_message};
    size_t at = (size_t)(gps.part - 1) * gps.part_size, n = gps.size - at < gps.part_size ? gps.size - at : gps.part_size;
    uint8_t data[2 + PART] = {(uint8_t)n, (uint8_t)(n >> 8)};
    memcpy(data + 2, gps.orbits + at, n);
    ADD(&m, 0x01, uint32_t, (uint32_t)gps.size);
    ADD(&m, 0x02, uint16_t, gps.parts);
    ADD(&m, 0x03, uint16_t, gps.part);
    add(&m, 0x04, data, 2 + n);
    if (m.id == ORBITS) ADD(&m, 0x10, uint32_t, 0); /* the "XTRA" kind */
    gps.answered = false;
    if (!ask(&m)) orbits_end();
}

static void give_orbits(uint16_t message)
{
    char path[512];
    struct stat s;
    ssize_t n = 0;
    orbits_end();
    kept_path(gps.d, "satellites", path);
    if (!gps.ready || stat(path, &s) || time(NULL) - s.st_mtime >= 7 * DAY_S || !(gps.orbits = malloc(FORECAST_MAX + 1)) ||
        (n = file_read(path, gps.orbits, FORECAST_MAX + 1)) <= 0) {
        orbits_end();
        return;
    }
    gps.size = (size_t)n;
    gps.orbits_message = message;
    gps.parts = (uint16_t)((gps.size + gps.part_size - 1) / gps.part_size);
    gps.part = 1;
    orbits_part();
}

/* Each part is answered twice: that it came, and that it was taken. */
static void orbits_answer(uint16_t id, bool good, uint16_t error)
{
    enum { NO_SUCH_MESSAGE = 71, NOT_SUPPORTED = 94 };
    if (!gps.orbits || id != gps.orbits_message) return;
    if (!good) {
        bool older = id == ORBITS && gps.part == 1 && (error == NO_SUCH_MESSAGE || error == NOT_SUPPORTED);
        if (older) give_orbits(OLD_ORBITS);
        else {
            note("location: the receiver did not take the satellite forecast: %u", error);
            orbits_end();
        }
    } else if (!gps.answered) gps.answered = true;
    else if (gps.part == gps.parts) orbits_end();
    else gps.part++, orbits_part();
}

static void forecast_loaded(struct device *d, char *data, size_t size)
{
    char path[512];
    if (!size) {
        /* Some of these servers have no https. Once more without. */
        if (!gps.plain) gps.asked = 0;
        gps.plain = true;
        return;
    }
    kept_path(d, "satellites", path);
    int rc = file_write(path, data, size, 0, false);
    if (rc < 0) note("location: satellite forecast: %s", strerror(-rc));
    else give_orbits(ORBITS);
}

static void forecast_from(const uint8_t *list, size_t size)
{
    *gps.url = 0;
    for (size_t at = 1, left = size ? list[0] : 0; left && at < size; left--) {
        const char *url = (const char *)list + at + 1;
        size_t n = list[at];
        bool good = at + 1 + n <= size;
        at += 1 + n;
        for (size_t i = 0; good && i < n; i++) good = url[i] > ' ' && url[i] <= '~';
        bool secure = good && n > 8 && !memcmp(url, "https://", 8);
        if (!good || !(secure || (!*gps.url && n > 7 && !memcmp(url, "http://", 7)))) continue;
        memcpy(gps.url, url, n);
        gps.url[n] = 0;
        if (secure) break;
    }
    /* Try https first, even where the receiver names no such address. */
    char safe[sizeof gps.url + 1] = "https";
    strcat(safe, gps.url + strcspn(gps.url, ":"));
    bool plain = gps.plain && !strncmp(gps.url, "http://", 7);
    if (*gps.url) load_start(gps.d, &gps.load, plain ? gps.url : safe, NULL, FORECAST_MAX, forecast_loaded);
    else note("location: the receiver names no server for the satellite forecast");
}

void gps_check(void)
{
    char path[512];
    struct stat s;
    struct message m = {.id = SOURCES};
    if (!gps.ready || gps.load || !radio_network(gps.d) || (gps.asked && uptime() - gps.asked < HOUR_S)) return;
    gps.asked = uptime();
    kept_path(gps.d, "satellites", path);
    if (!stat(path, &s) && time(NULL) - s.st_mtime < DAY_S && time(NULL) >= s.st_mtime) return;
    ask(&m);
}

/* ---- from the receiver ---- */

static void begin(void)
{
    struct message events = {.id = EVENTS}, mode = {.id = MODE}, start = {.id = START};
    gps.ready = false;
    gps.failed = 0;
    gps.heard = uptime();
    gps.trouble = "it did not answer";
    ADD(&events, 0x01, uint64_t, 0x01 | 0x02 | 0x10 | 0x20 | 0x40); /* places, satellites, and what it asks for */
    ADD(&mode, 0x01, uint32_t, 4);                           /* alone: nothing over the mobile network */
    ADD(&start, 0x01, uint8_t, SESSION);
    ADD(&start, 0x10, uint32_t, 1);                          /* again and again */
    ADD(&start, 0x11, uint32_t, 3);                          /* as precise as it can */
    ADD(&start, 0x12, uint32_t, 1);                          /* also rough ones on the way there */
    ADD(&start, 0x13, uint32_t, 1000);                       /* ms */
    bool sent = ask(&events) && ask(&mode);
    if (sent) give_time(), give_place();
    if (!sent || !ask(&start)) gps.failed = uptime();
}

/* Once each time it runs. This is all that tells a bad spot from a receiver that doesn't work. */
static void report(const char *what)
{
    int seconds = (int)(uptime() - gps.since);
    char status[32] = "";
    if (gps.status) snprintf(status, sizeof status, ", status %u", gps.status);
    if (what) note("location: %s from satellites after %d s, %d heard, the best at %.0f dB%s", what, seconds, gps.most, gps.loudest, status);
    else note("location: nothing from satellites after %d s, %s", seconds, gps.trouble);
}

static void sky(const uint8_t *bytes, size_t size)
{
    enum { ONE = 28, LOUDNESS = 24, KNOWN = 0x80 };
    size_t n = 0;
    int hears = 0;
    const uint8_t *all = field(bytes, size, 0x10, 0, &n);
    for (size_t i = 1; all && i + ONE <= n && i < 1 + (size_t)all[0] * ONE; i += ONE) {
        uint32_t valid;
        float loud;
        memcpy(&valid, all + i, sizeof valid);
        memcpy(&loud, all + i + LOUDNESS, sizeof loud);
        if (!(le32toh(valid) & KNOWN) || !(loud > 0 && loud < 100)) continue;
        hears++;
        gps.loudest = fmax(gps.loudest, loud);
    }
    if (hears > gps.most) gps.most = hears;
}

static void place(const uint8_t *bytes, size_t size)
{
    const uint8_t *found;
    struct gps_fix f = {0};
    uint32_t status = 0, how = 0;
    uint8_t percent = 0;
    float metres = 0, speed = 0;
    gps.heard = uptime();
    if (TAKE(0x01, status) && le32toh(status) > 1) gps.status = le32toh(status);
    if (!found || le32toh(status) > 1 || !TAKE(0x10, f.at.latitude) || !TAKE(0x11, f.at.longitude) ||
        !TAKE(0x12, metres)) return;
    /* On its way there it also repeats what it was told. That is no news. */
    if (TAKE(0x23, how) && !(le32toh(how) & SATELLITES)) return;
    /* The circle holds so many percent. Ours hold 68. */
    if (!TAKE(0x16, percent) || percent < 5) percent = 50;
    f.at.accuracy = fmax(3, metres * sqrt(log(1 - 0.68) / log(1 - fmin(percent, 99) / 100)));
    if (f.at.accuracy > ROUGHEST || !sane(&f.at)) return;
    if (TAKE(0x18, speed) && speed >= 0) f.speed = speed;
    f.at.time = time(NULL);
    f.when = uptime();
    if (!gps.fix.when) report("a place");
    gps.fix = f;
    for (int i = 0; i < LISTENERS; i++) if (gps.listeners[i] >= 0) tell(i);
}

static void from_modem(const uint8_t *bytes, size_t size)
{
    uint16_t head[3], result[2] = {0};
    uint32_t status = 0;
    size_t n;
    const uint8_t *found;
    if (size < HEADER) return;
    uint8_t kind = bytes[0];
    memcpy(head, bytes + 1, sizeof head);
    uint16_t id = le16toh(head[1]);
    if (le16toh(head[2]) > size - HEADER) return;
    size = le16toh(head[2]);
    bytes += HEADER;
    if (kind == RESPONSE) {
        bool good = TAKE(RESULT, result) && !result[0];
        uint16_t error = le16toh(result[1]);
        if (id == ORBITS || id == OLD_ORBITS) orbits_answer(id, good, error);
        if (id != START && (good || id != EVENTS)) return;
        gps.ready = good && !gps.failed;
        if (!good) {
            gps.failed = uptime();
            snprintf(gps.refused, sizeof gps.refused, "it refused, error %u", error);
            gps.trouble = gps.refused;
        } else if (gps.ready) {
            give_orbits(ORBITS);
            gps_check();
        }
    } else if (kind == INDICATION && gps.want) {
        if (id == PLACE) place(bytes, size);
        else if (id == SKY) sky(bytes, size);
        else if (id == WANTS_TIME) give_time();
        else if (id == WANTS_PLACE) give_place();
        else if (id == WANTS_ORBITS && !gps.orbits) give_orbits(ORBITS);
        else if (id == ORBITS || id == OLD_ORBITS) orbits_answer(id, TAKE(0x01, status) && !status, 0);
        else if (id == SOURCES) {
            uint32_t sizes[2];
            /* The parts are counted in 16 bits. */
            if (TAKE(0x10, sizes) && le32toh(sizes[1]) > FORECAST_MAX / UINT16_MAX && le32toh(sizes[1]) < PART && !gps.orbits)
                gps.part_size = le32toh(sizes[1]);
            found = field(bytes, size, 0x11, 0, &n);
            forecast_from(found, found ? n : 0);
        }
    }
}

static void lost(void)
{
    memset(&gps.modem, 0, sizeof gps.modem);
    gps.ready = false;
    orbits_end();
}

static void hang_up(void)
{
    gps.io = sd_event_source_disable_unref(gps.io);
    if (gps.fd >= 0) close(gps.fd);     /* the modem hears of that, and forgets what this one asked for */
    gps.fd = -1;
    lost();
}

static int heard(sd_event_source *s, int fd, uint32_t events, void *data)
{
    (void)s; (void)events; (void)data;
    uint8_t bytes[4096];
    struct sockaddr_qrtr from = {0};
    socklen_t size = sizeof from;
    ssize_t n = recvfrom(fd, bytes, sizeof bytes, MSG_DONTWAIT, (struct sockaddr *)&from, &size);
    if (n < 0) {
        if (errno == EAGAIN || errno == EINTR) return 0;
        gps.trouble = strerror(errno);
        hang_up();
        gps.failed = uptime();
        return 0;
    }
    if (from.sq_port == QRTR_PORT_CTRL) {
        struct qrtr_ctrl_pkt p;
        if ((size_t)n < sizeof p) return 0;
        memcpy(&p, bytes, sizeof p);
        uint32_t what = le32toh(p.cmd), node = le32toh(p.server.node), port = le32toh(p.server.port);
        if (le32toh(p.server.service) != LOC_SERVICE) return 0; /* also the end of the list */
        if (what == QRTR_TYPE_NEW_SERVER && !gps.modem.sq_port) {
            gps.modem = (struct sockaddr_qrtr){.sq_family = AF_QIPCRTR, .sq_node = node, .sq_port = port};
            begin();
        } else if (what == QRTR_TYPE_DEL_SERVER && gps.modem.sq_node == node && gps.modem.sq_port == port) {
            lost();
            gps.trouble = "it went away";
        }
    } else if (gps.modem.sq_port && from.sq_node == gps.modem.sq_node && from.sq_port == gps.modem.sq_port)
        from_modem(bytes, (size_t)n);
    return 0;
}

/* Asks the kernel who offers the service, now and later. */
static void dial(void)
{
    struct sockaddr_qrtr at = {0};
    socklen_t size = sizeof at;
    struct qrtr_ctrl_pkt p = {.cmd = htole32(QRTR_TYPE_NEW_LOOKUP), .server = {.service = htole32(LOC_SERVICE)}};
    gps.fd = socket(AF_QIPCRTR, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    bool good = gps.fd >= 0 && !getsockname(gps.fd, (struct sockaddr *)&at, &size);
    at.sq_family = AF_QIPCRTR;
    at.sq_port = QRTR_PORT_CTRL;
    good = good && sd_event_add_io(gps.d->event, &gps.io, gps.fd, EPOLLIN, heard, NULL) >= 0 &&
           sendto(gps.fd, &p, sizeof p, MSG_DONTWAIT, (struct sockaddr *)&at, sizeof at) == (ssize_t)sizeof p;
    gps.failed = good ? 0 : uptime();
    gps.trouble = good ? "there is no receiver" : strerror(errno);
    if (!good) hang_up();
}

static int tick(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now;
    int64_t t = uptime();
    if (gps.failed && t - gps.failed >= RETRY_S) {
        if (gps.fd < 0) dial();
        else if (gps.modem.sq_port) begin();
    } else if (gps.modem.sq_port && t - gps.heard >= (gps.ready ? SILENT_S : RETRY_S)) begin(); /* it speaks every second, also without a place */
    timer_arm(data, &gps.timer, TICK_MS, tick);
    return 0;
}

void gps_run(bool on)
{
    if (gps.want == on) return;
    if (!on && !gps.fix.when) report(gps.ready ? "no place" : NULL);
    gps.want = on;
    gps.fix = (struct gps_fix){0};
    gps.most = 0;
    gps.loudest = 0;
    gps.status = 0;
    if (on) {
        gps.since = uptime();
        dial();
        timer_arm(gps.d, &gps.timer, TICK_MS, tick);
        return;
    }
    struct message stop = {.id = STOP};
    ADD(&stop, 0x01, uint8_t, SESSION);
    if (gps.ready) ask(&stop);
    hang_up();
    load_cancel(&gps.load);
    gps.timer = sd_event_source_disable_unref(gps.timer);
}

bool gps_missing(void) { return gps.want && !gps.ready && (gps.failed || uptime() - gps.since >= ANSWER_S); }

const struct gps_fix *gps_last(void) { return gps.fix.when ? &gps.fix : NULL; }

void gps_hint(const struct device_position *p)
{
    bool better = !gps.hint.time || p->time - gps.hint.time > 60 || p->accuracy < gps.hint.accuracy;
    gps.hint = *p;
    if (better && gps.ready) give_place();
}

int gps_start(struct device *d)
{
    gps.d = d;
    int rc = listen_here();
    if (rc < 0) note("location: no way to GeoClue: %s", strerror(-rc));
    return 0;
}
