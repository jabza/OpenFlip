/* Where are these Wi-Fi routers and radio masts? GeoClue asks that as browsers
 * ask an online service, but it asks here, on an address inside the phone.
 *
 * The phone's own list answers first. It learns from the satellites, and from
 * what it was told online. A router counts once it was in the same place on two
 * different days: one on a train or in somebody's pocket never is. Only if too
 * few are known does BeaconDB get the question, with the addresses and strengths
 * of the routers in reach and the number of the mast, but no names. And only if
 * the owner left that on. Nothing that the phone learned is ever sent.
 *
 * No address, name or coordinate ever reaches the journal. */
#define _GNU_SOURCE
#include "internal.h"
#include "location.h"
#include "radio.h"
#include "../spotify/json.h"
#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef ONLINE
#define ONLINE "https://api.beacondb.net/v1/geolocate"
#endif
#define ADDRESS_FILE LOCATION_DIR "/geoclue.conf"

enum { SPOTS = 4000, HEARD = 48, SENT = 24, VISITORS = 4, QUESTION_MAX = 64 * 1024, ANSWER_MAX = 4096,
       LATE_MS = 15000, KEEP_S = 300, PAUSE_S = 8, DAYS = 2, OLD_DAYS = 180 };
enum { TOGETHER_M = 300, ROUTER_M = 500, MAST_M = 20000, SHARP_M = 25, PRECISE_M = 50 };
static const char magic[8] = "OFnear1";
static const uint64_t mast_bit = UINT64_C(1) << 63;

/* One router or mast and its place. The file is an array of these, private and
 * for this phone alone. */
struct spot {
    uint64_t key;                       /* a router's address, or a mast's numbers */
    int32_t latitude, longitude;        /* millionths of a degree */
    uint16_t metres;                    /* how far around it was heard */
    uint16_t day;                       /* when it was last found there */
    uint8_t days, samples;              /* on how many, and how often */
    uint8_t moved;                      /* so many more days until it is believed again */
    uint8_t satellites;                 /* who says so: these, or the online service */
};

/* What is in reach now. The strongest first. */
struct heard { uint64_t key; double weight; int signal; };
struct around { struct heard list[HEARD]; int count, routers; };

struct visitor {
    int fd;
    sd_event_source *io, *timer;
    char *text;
    size_t size;
    bool waits;                         /* for the online service */
    struct around around;
};

static struct {
    struct device *d;
    char token[33];
    struct spot *spots;
    int count;
    bool unsaved;
    int64_t saved, asked;               /* when, in seconds since the start of the phone */
    struct visitor visitors[VISITORS];
    struct load *load;
    int fd;
    sd_event_source *io;
    bool on;
} near = {.fd = -1};

/* ---- what the phone knows ---- */

static struct spot *known(uint64_t key)
{
    for (int i = 0; i < near.count; i++) if (near.spots[i].key == key) return near.spots + i;
    return NULL;
}

static uint16_t today(void) { return (uint16_t)(time(NULL) / 86400); }

static double spot_apart(const struct spot *s, double latitude, double longitude)
{
    return apart(s->latitude / 1e6, s->longitude / 1e6, latitude, longitude);
}

static bool trusted(const struct spot *s) { return s && !s->moved && s->days >= DAYS && today() - s->day <= OLD_DAYS; }

static void save(void)
{
    char path[512];
    if (!near.unsaved) return;
    size_t size = sizeof magic + (size_t)near.count * sizeof *near.spots;
    char *data = malloc(size);
    if (!data) return;
    memcpy(data, magic, sizeof magic);
    memcpy(data + sizeof magic, near.spots, size - sizeof magic);
    kept_path(near.d, "nearby", path);
    int rc = file_write(path, data, size, 0, false);
    if (rc < 0) note("location: known routers not kept: %s", strerror(-rc));
    free(data);
    near.unsaved = false;
    near.saved = uptime();
}

static void load_spots(void)
{
    char path[512];
    size_t max = sizeof magic + SPOTS * sizeof *near.spots + 1;
    char *data = malloc(max);
    near.spots = calloc(SPOTS, sizeof *near.spots);
    if (!data || !near.spots) {
        free(data);
        return;
    }
    kept_path(near.d, "nearby", path);
    ssize_t n = file_read(path, data, max);
    if (n > (ssize_t)sizeof magic && !memcmp(data, magic, sizeof magic)) {
        near.count = (int)(((size_t)n - sizeof magic) / sizeof *near.spots);
        memcpy(near.spots, data + sizeof magic, (size_t)near.count * sizeof *near.spots);
    }
    free(data);
}

static struct spot *room(void)
{
    if (near.count < SPOTS) return near.spots + near.count++;
    struct spot *oldest = near.spots;
    for (int i = 1; i < near.count; i++) {
        struct spot *s = near.spots + i;
        if (s->day < oldest->day || (s->day == oldest->day && s->days < oldest->days)) oldest = s;
    }
    return oldest;
}

static void learn(const struct heard *h, double latitude, double longitude, double metres, bool satellites)
{
    struct spot *s = known(h->key), fresh = {
        .key = h->key, .latitude = (int32_t)lround(latitude * 1e6), .longitude = (int32_t)lround(longitude * 1e6),
        .metres = (uint16_t)fmin(metres, 60000), .day = today(), .days = 1, .samples = 1, .satellites = satellites};
    bool mast = h->key & mast_bit;
    if (!near.spots) return;
    near.unsaved = true;
    if (!s) {
        *room() = fresh;
        return;
    }
    double far = spot_apart(s, latitude, longitude);
    if (far > (mast ? MAST_M : ROUTER_M) + metres + s->metres) {
        /* It moved, or the online service was wrong about it. */
        if (s->satellites && !satellites) return;
        fresh.moved = s->satellites == satellites ? (uint8_t)(s->moved > 20 ? 30 : s->moved + 10) : s->moved;
        *s = fresh;
        return;
    }
    if (s->day != fresh.day) {
        s->day = fresh.day;
        if (s->days < 255) s->days++;
        if (s->moved) s->moved--;
    }
    if (s->satellites && !satellites) return;       /* those know it better */
    if (satellites && !s->satellites) s->samples = 0, s->metres = fresh.metres, s->satellites = true;
    /* The middle of where it was heard, and more of where it was loud. */
    double part = h->weight / (h->weight + (s->samples < 12 ? s->samples : 12) * 0.5);
    s->latitude += (int32_t)lround((latitude * 1e6 - s->latitude) * part);
    s->longitude += (int32_t)lround((longitude * 1e6 - s->longitude) * part);
    if (far > s->metres) s->metres = (uint16_t)fmin(far, 60000);
    if (s->samples < 255) s->samples++;
}

/* Of the known routers those count that are close together, if they are most of
 * them. false: it takes the online service, or a mast. */
static bool place_known(const struct around *a, struct device_position *out)
{
    const struct spot *spots[HEARD];
    double best = 0, all = 0, latitude = 0, longitude = 0, off = 0, metres = 0;
    int middle = -1, n = 0;
    for (int i = 0; i < a->count; i++) {
        spots[i] = a->list[i].key & mast_bit ? NULL : known(a->list[i].key);
        if (!trusted(spots[i])) spots[i] = NULL;
        else all += a->list[i].weight;
    }
    #define CLOSE(i) (spots[i] && spot_apart(spots[i], spots[middle]->latitude / 1e6, spots[middle]->longitude / 1e6) < TOGETHER_M)
    for (int m = 0, was = -1; m < a->count; m++) {
        double sum = 0;
        if (!spots[m]) continue;
        middle = m;
        for (int i = 0; i < a->count; i++) if (CLOSE(i)) sum += a->list[i].weight;
        if (sum > best) best = sum, was = m;
        middle = was;
    }
    if (middle < 0 || best < all * 0.6) return false;
    /* Measured from the middle one, so that it also works at the edge of the map. */
    for (int i = 0; i < a->count; i++) {
        if (!CLOSE(i)) continue;
        double w = a->list[i].weight / best;
        latitude += w * (spots[i]->latitude - spots[middle]->latitude);
        longitude += w * (spots[i]->longitude - spots[middle]->longitude);
        metres += w * spots[i]->metres;
        n++;
    }
    if (n < 2) return false;
    out->latitude = (spots[middle]->latitude + latitude) / 1e6;
    out->longitude = (spots[middle]->longitude + longitude) / 1e6;
    for (int i = 0; i < a->count; i++)
        if (CLOSE(i)) off += a->list[i].weight / best * spot_apart(spots[i], out->latitude, out->longitude);
    #undef CLOSE
    out->accuracy = fmax(SHARP_M, fmax(off, metres));
    return true;
}

static bool place_mast(const struct around *a, struct device_position *out)
{
    for (int i = 0; i < a->count; i++) {
        const struct spot *s = a->list[i].key & mast_bit ? known(a->list[i].key) : NULL;
        if (!s || s->moved) continue;
        *out = (struct device_position){s->latitude / 1e6, s->longitude / 1e6, fmax(1000, s->metres * 2), 0};
        return true;
    }
    return false;
}

/* ---- what GeoClue writes ---- */

static double decimal(const char *value, double otherwise)
{
    return value && strchr("-0123456789", *value) ? strtod(value, NULL) : otherwise;
}

static uint64_t router(const char *text)
{
    unsigned b[6];
    int end = 0;
    uint64_t key = 0;
    if (sscanf(text, "%2x:%2x:%2x:%2x:%2x:%2x%n", b, b + 1, b + 2, b + 3, b + 4, b + 5, &end) != 6 || text[end]) return 0;
    for (int i = 0; i < 6; i++) key = key << 8 | b[i];
    return key;
}

/* An address that somebody made up, as phones do that share their network. */
static bool made_up(uint64_t key) { return key >> 40 & 3; }

static uint64_t mast(const char *tower)
{
    static const char *const names[] = {"mobileCountryCode", "mobileNetworkCode", "locationAreaCode", "cellId"};
    uint64_t key = UINT64_C(14695981039346656037);
    for (int i = 0; i < 4; i++) {
        int64_t n = json_number(json_at(tower, names[i]), -1);
        if (n < 0) return 0;
        for (int byte = 0; byte < 8; byte++) key = (key ^ (uint64_t)(n >> byte * 8 & 255)) * UINT64_C(1099511628211);
    }
    return key | mast_bit;
}

static int louder(const void *a, const void *b) { return ((const struct heard *)b)->signal - ((const struct heard *)a)->signal; }

static void look_around(const char *question, struct around *a)
{
    char text[24];
    struct heard all[256];
    int n = 0;
    *a = (struct around){0};
    for (const char *r = json_first(json_at(question, "wifiAccessPoints")); r && n < 256; r = json_next(r)) {
        int signal = (int)json_number(json_at(r, "signalStrength"), -80);
        json_text(json_at(r, "macAddress"), text, sizeof text);
        uint64_t key = router(text);
        if (key) all[n++] = (struct heard){key, fmin(1, fmax(0.1, (signal + 95) / 50.0)), signal};
    }
    qsort(all, (size_t)n, sizeof *all, louder);
    a->routers = a->count = n < HEARD - 2 ? n : HEARD - 2;
    memcpy(a->list, all, (size_t)a->count * sizeof *all);
    for (const char *t = json_first(json_at(question, "cellTowers")); t && a->count < HEARD; t = json_next(t)) {
        uint64_t key = mast(t);
        if (key) a->list[a->count++] = (struct heard){key, 1, 0};
    }
}

static void learn_all(const struct around *a, const struct device_position *p, bool satellites)
{
    for (int i = 0; i < a->count; i++) {
        bool tower = a->list[i].key & mast_bit;
        if (!tower && made_up(a->list[i].key)) continue;
        /* What the online service says is the place of them all. A precise one says nothing about the mast. */
        if (tower && !satellites && a->routers) continue;
        double metres = satellites ? p->accuracy + (tower ? 500 : 30) : p->accuracy;
        learn(a->list + i, p->latitude, p->longitude, metres, satellites);
    }
    if (near.unsaved && (!near.saved || uptime() - near.saved >= KEEP_S)) save();
}

/* GeoClue sends what was in reach at a place from the satellites. Their accuracy
 * is known here. In a car the two are from different places. */
static void learned(const char *text)
{
    const struct gps_fix *f = gps_last();
    if (!f || uptime() - f->when > 10 || f->at.accuracy > PRECISE_M || f->speed > 8) return;
    for (const char *item = json_first(json_at(text, "items")); item; item = json_next(item)) {
        struct around a;
        look_around(item, &a);
        learn_all(&a, &f->at, true);
    }
}

/* ---- visitors ---- */

static void leave(struct visitor *v)
{
    sd_event_source_disable_unref(v->io);
    sd_event_source_disable_unref(v->timer);
    if (v->fd >= 0) close(v->fd);
    free(v->text);
    *v = (struct visitor){.fd = -1};
}

static void say(struct visitor *v, const char *status, const char *text)
{
    char out[512];
    int n = snprintf(out, sizeof out, "HTTP/1.1 %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n"
                     "Connection: close\r\n\r\n%s", status, strlen(text), text);
    if (send(v->fd, out, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT) < 0) {}   /* then it asks again */
    leave(v);
}

static void answer(struct visitor *v, const struct device_position *p)
{
    char text[160];
    snprintf(text, sizeof text, "{\"location\":{\"lat\":%.6f,\"lng\":%.6f},\"accuracy\":%.0f}",
             p ? p->latitude : 0, p ? p->longitude : 0, p ? p->accuracy : 0);
    say(v, "200 OK", p ? text : "{\"error\":{\"code\":404,\"message\":\"Not found\"}}");
}

static void told(struct device *d, char *data, size_t size)
{
    struct device_position p = {.time = 1};
    struct visitor *v = near.visitors;
    (void)d;
    while (v < near.visitors + VISITORS && !v->waits) v++;
    if (v == near.visitors + VISITORS) return;
    bool good = size && json_good(data);
    if (good) {
        p.latitude = decimal(json_at(data, "location/lat"), NAN);
        p.longitude = decimal(json_at(data, "location/lng"), NAN);
        p.accuracy = decimal(json_at(data, "accuracy"), 0);
        /* A guess from the internet address is the place of some computer centre. */
        good = sane(&p) && !json_is(json_at(data, "fallback"), "ipf");
    }
    if (good) {
        bool cell = json_is(json_at(data, "fallback"), "lacf");
        if (!cell && (p.accuracy <= TOGETHER_M || !v->around.routers)) learn_all(&v->around, &p, false);
        answer(v, &p);
    } else answer(v, place_mast(&v->around, &p) ? &p : NULL);
}

__attribute__((format(printf, 3, 4))) static void put(char out[ANSWER_MAX], size_t *n, const char *format, ...)
{
    va_list list;
    va_start(list, format);
    if (*n < ANSWER_MAX) *n += (size_t)vsnprintf(out + *n, ANSWER_MAX - *n, format, list);
    va_end(list);
}

/* No names of networks, no kind of device, and no guess from the internet address. */
static bool ask_online(struct visitor *v)
{
    static const char *const names[] = {"mobileCountryCode", "mobileNetworkCode", "locationAreaCode", "cellId"};
    const struct gps_fix *f = gps_last();
    char text[ANSWER_MAX], kind[16];
    size_t n = 0;
    int routers = 0, masts = 0;
    if (!setting_get(near.d, "location_lookup", 1) || !radio_network(near.d) || near.load) return false;
    if (near.asked && uptime() - near.asked < PAUSE_S) return false;
    if (f && uptime() - f->when < 10 && f->at.accuracy <= PRECISE_M) return false;     /* no need */
    put(text, &n, "{\"considerIp\":false,\"wifiAccessPoints\":[");
    if (v->around.routers >= 2)
        for (; routers < v->around.routers && routers < SENT; routers++) {
            uint64_t key = v->around.list[routers].key;
            put(text, &n, "%s{\"macAddress\":\"%02x:%02x:%02x:%02x:%02x:%02x\",\"signalStrength\":%d}", routers ? "," : "",
                (unsigned)(key >> 40 & 255), (unsigned)(key >> 32 & 255), (unsigned)(key >> 24 & 255),
                (unsigned)(key >> 16 & 255), (unsigned)(key >> 8 & 255), (unsigned)(key & 255), v->around.list[routers].signal);
        }
    put(text, &n, "],\"cellTowers\":[");
    for (const char *t = json_first(json_at(v->text, "cellTowers")); t && masts < 2; t = json_next(t)) {
        json_text(json_at(t, "radioType"), kind, sizeof kind);
        if (!mast(t) || kind[strspn(kind, "abcdefghijklmnopqrstuvwxyz")]) continue;
        put(text, &n, "%s{\"radioType\":\"%s\"", masts++ ? "," : "", kind);
        for (int i = 0; i < 4; i++) put(text, &n, ",\"%s\":%lld", names[i], (long long)json_number(json_at(t, names[i]), 0));
        put(text, &n, "}");
    }
    put(text, &n, "]}");
    if (n >= sizeof text || (!routers && !masts)) return false;
    near.asked = uptime();
    return v->waits = load_start(near.d, &near.load, ONLINE, text, ANSWER_MAX, told);
}

/* POST /TOKEN/v1/geolocate or /v2/geosubmit, and JSON. */
static void serve(struct visitor *v, char *body)
{
    char path[64];
    size_t n = strcspn(v->text, "\r\n");
    bool learns = false, found = false;
    v->text[n] = 0;
    for (int i = 0; i < 2 && !found; i++) {
        snprintf(path, sizeof path, "POST /%s/%s ", near.token, i ? "v2/geosubmit" : "v1/geolocate");
        found = !strncmp(v->text, path, strlen(path));
        learns = i;
    }
    if (!found || !json_good(body)) {
        say(v, "404 Not Found", "{}");
        return;
    }
    memmove(v->text, body, strlen(body) + 1);
    if (learns) {
        learned(v->text);
        say(v, "200 OK", "{}");
        return;
    }
    struct device_position p = {.time = 1};
    look_around(v->text, &v->around);
    if (place_known(&v->around, &p)) answer(v, &p);
    else if (!ask_online(v)) answer(v, place_mast(&v->around, &p) ? &p : NULL);
}

static int reads(sd_event_source *s, int fd, uint32_t events, void *data)
{
    (void)s; (void)events;
    struct visitor *v = data;
    ssize_t n = recv(fd, v->text + v->size, QUESTION_MAX - v->size, MSG_DONTWAIT);
    if (n < 0 && errno == EAGAIN) return 0;
    if (n <= 0) {
        leave(v);       /* also one that fills the room */
        return 0;
    }
    if (v->waits) return 0;
    v->text[v->size += (size_t)n] = 0;
    char *body = strstr(v->text, "\r\n\r\n"), *length = strcasestr(v->text, "\r\ncontent-length:");
    if (!body || !length || length > body) return 0;
    body += 4;
    if (v->size - (size_t)(body - v->text) >= strtoul(length + 17, NULL, 10)) serve(v, body);
    return 0;
}

static int late(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now;
    leave(data);
    return 0;
}

static int visitor(sd_event_source *s, int fd, uint32_t events, void *data)
{
    (void)s; (void)events; (void)data;
    struct visitor *v = near.visitors;
    int who = accept4(fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (who < 0) return 0;
    while (v < near.visitors + VISITORS && v->fd >= 0) v++;
    if (v == near.visitors + VISITORS) {
        close(who);
        return 0;
    }
    *v = (struct visitor){.fd = who, .text = malloc(QUESTION_MAX + 1)};
    if (!v->text || sd_event_add_io(near.d->event, &v->io, who, EPOLLIN, reads, v) < 0 ||
        timer_arm(near.d, &v->timer, LATE_MS, late) < 0) leave(v);
    else sd_event_source_set_userdata(v->timer, v);
    return 0;
}

/* Inside the phone alone. Port 0 is any that is free. */
static int bound(unsigned *port)
{
    struct sockaddr_in at = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK), .sin_port = htons((uint16_t)*port)};
    socklen_t size = sizeof at;
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -errno;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &(int){1}, sizeof(int));
    if (!bind(fd, (struct sockaddr *)&at, sizeof at) && !getsockname(fd, (struct sockaddr *)&at, &size)) {
        *port = ntohs(at.sin_port);
        return fd;
    }
    int rc = -errno;
    close(fd);
    return rc;
}

/* GeoClue reads the address once. So another start of this service keeps it.
 * The word in it keeps others out, such as a web page that tries all numbers. */
static int take_address(void)
{
    char text[512];
    unsigned port = 0;
    uint64_t word[2];
    if (file_read(ADDRESS_FILE, text, sizeof text) <= 0 ||
        sscanf(text, "[wifi]\nurl=http://127.0.0.1:%5u/%32[0-9a-f]/", &port, near.token) != 2 || strlen(near.token) != 32) port = 0;
    int fd = port ? bound(&port) : -1;
    if (fd < 0) {
        port = 0;
        fd = bound(&port);
        /* Once more by its number, or the kernel gives it away at the end of each use. */
        if (fd >= 0) close(fd), fd = bound(&port);
        if (fd < 0) return fd;
        if (getrandom(word, sizeof word, 0) != sizeof word) goto failed;
        snprintf(near.token, sizeof near.token, "%016llx%016llx", (unsigned long long)word[0], (unsigned long long)word[1]);
    }
    int n = snprintf(text, sizeof text, "[wifi]\nurl=http://127.0.0.1:%u/%s/v1/geolocate\nsubmission-url=http://127.0.0.1:%u/%s/v2/geosubmit\n",
                     port, near.token, port, near.token);
    if (file_write(ADDRESS_FILE, text, (size_t)n, geoclue_group(), false) < 0 ||
        sd_event_add_io(near.d->event, &near.io, fd, EPOLLIN, visitor, NULL) < 0) goto failed;
    sd_event_source_set_enabled(near.io, SD_EVENT_OFF);
    return fd;
failed:
    close(fd);
    return -EIO;
}

/* It listens only while somebody looks for the place. */
void nearby_run(bool on)
{
    if (near.on == on || near.fd < 0) return;
    near.on = on;
    if (on ? listen(near.fd, VISITORS) : shutdown(near.fd, SHUT_RD)) note("location: no answers about routers: %s", strerror(errno));
    sd_event_source_set_enabled(near.io, on ? SD_EVENT_ON : SD_EVENT_OFF);
    if (on) return;
    load_cancel(&near.load);
    for (struct visitor *v = near.visitors; v < near.visitors + VISITORS; v++) if (v->fd >= 0) leave(v);
    save();
}

void nearby_forget(void)
{
    char path[512];
    near.count = 0;
    near.unsaved = false;
    kept_path(near.d, "nearby", path);
    unlink(path);
}

int nearby_start(struct device *d)
{
    near.d = d;
    for (int i = 0; i < VISITORS; i++) near.visitors[i].fd = -1;
    load_spots();
    near.fd = take_address();
    if (near.fd < 0) note("location: no answers about routers: %s", strerror(-near.fd));
    return 0;
}
