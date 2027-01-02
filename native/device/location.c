/* Where the phone is, only while somebody with permission wants to know.
 *
 * GeoClue weighs all there is: satellites, which it gets from gps.c, and the
 * Wi-Fi routers and radio masts in reach, for which it asks nearby.c. It runs
 * only for this service, which asked the owner. The last known place is kept in
 * one small file. No coordinate ever reaches the journal. */
#define _GNU_SOURCE
#include "internal.h"
#include "location.h"
#include <errno.h>
#include <grp.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define GEOCLUE "org.freedesktop.GeoClue2"
#define MANAGER "/org/freedesktop/GeoClue2/Manager"
#define AGENT "/org/freedesktop/GeoClue2/Agent"
#define PROPERTIES "org.freedesktop.DBus.Properties"
#define NAME "openflip-device"          /* in etc/geoclue/geoclue.conf, and its agent "openflip" */

/* GeoClue holds on to a sharp place until there's a sharper one, also once it's
 * out of date, such as the satellites' from before the front door. It forgets
 * that when nobody asks any more. So this service asks anew RENEW_S after the
 * satellites went quiet. In all other cases it waits for STUCK_S, because a look
 * at the Wi-Fi around takes up to 10 seconds, comes 10 after the last one, and
 * starts from the beginning when it's asked anew. */
enum { TICK_MS = 1000, FRESH_S = 60, RENEW_S = 20, STUCK_S = 45, RETRY_S = 10, KEEP_S = 300, OLD_S = 600,
       EXACT = 8, ROUGH_M = 2000 };

static struct {
    struct device *d;
    sd_bus_track *callers;
    bool paused;
    char client[96];                /* GeoClue's object for this service */
    sd_bus_slot *asking, *reading;
    sd_event_source *timer;
    struct device_position last;
    bool satellites;                /* say so */
    int64_t asked, fixed, saved, failed; /* when, in seconds since the start of the phone */
} here;

/* ---- places ---- */

int64_t uptime(void)
{
    struct timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);
    return t.tv_sec * hurry + t.tv_nsec * (int64_t)hurry / 1000000000;
}

unsigned geoclue_group(void)
{
    const struct group *g = getgrnam(GEOCLUE_USER);
    return g ? g->gr_gid : 0;
}

double apart(double latitude, double longitude, double latitude2, double longitude2)
{
    const double degree = M_PI / 180;
    double north = sin((latitude2 - latitude) * degree / 2), east = sin((longitude2 - longitude) * degree / 2);
    double a = north * north + cos(latitude * degree) * cos(latitude2 * degree) * east * east;
    return 2 * 6371000 * asin(fmin(1, sqrt(a)));
}

/* No more digits than were measured. */
static void keep_place(void)
{
    char path[512], text[128];
    const struct device_position *p = &here.last;
    int digits = p->accuracy < 20 ? 5 : p->accuracy < 200 ? 4 : p->accuracy < 2000 ? 3 : 2;
    int n = snprintf(text, sizeof text, "%.*f %.*f %.0f %lld\n", digits, p->latitude, digits, p->longitude,
                     p->accuracy, (long long)p->time);
    kept_path(here.d, "location", path);
    int rc = file_write(path, text, (size_t)n, 0, false);
    if (rc < 0) note("location: not kept: %s", strerror(-rc));
    here.saved = uptime();
}

bool sane(const struct device_position *p)
{
    return isfinite(p->latitude) && isfinite(p->longitude) && isfinite(p->accuracy) &&
           fabs(p->latitude) <= 90 && fabs(p->longitude) <= 180 && p->accuracy > 0 && p->accuracy <= 100000;
}

static void found(struct device_position p, bool satellites)
{
    const struct gps_fix *f = gps_last();
    int64_t now = time(NULL);
    if (satellites && f && uptime() - f->when < RENEW_S) p = f->at;     /* GeoClue knows its accuracy only in steps */
    if (!sane(&p)) return;
    /* A mast that is still the same one says nothing new, but isn't out of date. */
    if (p.time > now || now - p.time < OLD_S) p.time = now;
    else if (here.last.time >= p.time) return;
    if (p.accuracy <= ROUGH_M) gps_hint(&p);
    here.last = p;
    here.satellites = satellites;
    if (p.time == now) here.fixed = uptime();
    if (!here.saved || uptime() - here.saved >= KEEP_S) keep_place();
    emit_changed(here.d, "PositionChanged");
}

static bool fresh(void) { return here.fixed && uptime() - here.fixed < FRESH_S; }

static bool wanted(void) { return here.callers && sd_bus_track_count(here.callers) > 0; }

/* ---- GeoClue ---- */

/* It asks back whether a program may know the place. It did ask the owner. */
static int authorize(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *program;
    uint32_t level;
    int rc = sd_bus_message_read(m, "su", &program, &level);
    return rc < 0 ? rc : sd_bus_reply_method_return(m, "bu", (int)!strcmp(program, NAME), level);
}

static int exact(sd_bus *bus, const char *path, const char *interface, const char *property, sd_bus_message *reply,
                 void *data, sd_bus_error *error)
{
    (void)bus; (void)path; (void)interface; (void)property; (void)data; (void)error;
    return sd_bus_message_append(reply, "u", (uint32_t)EXACT);
}

static const sd_bus_vtable agent[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("AuthorizeApp", "su", "bu", authorize, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("MaxAccuracyLevel", "u", exact, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_VTABLE_END
};

static void hang_up(void)
{
    here.reading = sd_bus_slot_unref(here.reading);
    /* One that is still being made has to be dropped once it's there, or GeoClue never ends. */
    if (!*here.client) return;
    here.asking = sd_bus_slot_unref(here.asking);
    sd_bus_call_method_async(here.d->bus, NULL, GEOCLUE, MANAGER, GEOCLUE ".Manager", "DeleteClient", NULL, NULL, "o", here.client);
    *here.client = 0;
}

static int answer_failed(sd_bus_message *m)
{
    const sd_bus_error *error = sd_bus_message_get_error(m);
    if (!here.failed) note("location: GeoClue: %s", error && error->name ? error->name : "no answer");
    hang_up();
    here.failed = uptime();
    return 0;
}

static int started(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    here.asking = sd_bus_slot_unref(here.asking);
    if (sd_bus_message_is_method_error(m, NULL)) return answer_failed(m);
    here.failed = 0;
    location_check(here.d);
    return 0;
}

static int client_given(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *path;
    sd_bus *bus = here.d->bus;
    here.asking = sd_bus_slot_unref(here.asking);
    if (sd_bus_message_is_method_error(m, NULL) || sd_bus_message_read(m, "o", &path) < 0) return answer_failed(m);
    snprintf(here.client, sizeof here.client, "%s", path);
    if (!wanted() || here.paused) {
        hang_up();
        return 0;
    }
    /* If one of these fails, so does the last. */
    sd_bus_call_method_async(bus, NULL, GEOCLUE, path, PROPERTIES, "Set", NULL, NULL, "ssv", GEOCLUE ".Client", "DesktopId", "s", NAME);
    sd_bus_call_method_async(bus, NULL, GEOCLUE, path, PROPERTIES, "Set", NULL, NULL, "ssv", GEOCLUE ".Client",
                             "RequestedAccuracyLevel", "u", (uint32_t)EXACT);
    if (sd_bus_call_method_async(bus, &here.asking, GEOCLUE, path, GEOCLUE ".Client", "Start", started, NULL, NULL) < 0)
        here.failed = uptime();
    return 0;
}

static void call_geoclue(void)
{
    sd_bus *bus = here.d->bus;
    hang_up();
    here.asked = uptime();
    /* It may be a new one, which knows no agent. Without one it never answers. */
    sd_bus_call_method_async(bus, NULL, GEOCLUE, MANAGER, GEOCLUE ".Manager", "AddAgent", NULL, NULL, "s", "openflip");
    if (sd_bus_call_method_async(bus, &here.asking, GEOCLUE, MANAGER, GEOCLUE ".Manager", "CreateClient", client_given, NULL, NULL) < 0)
        here.failed = uptime();
}

static int place_read(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    struct device_position p = {NAN, NAN, NAN, 0};
    const char *key, *from = "";
    uint64_t seconds = 0, micros;
    here.reading = sd_bus_slot_unref(here.reading);
    int rc = sd_bus_message_is_method_error(m, NULL) ? -EIO : sd_bus_message_enter_container(m, 'a', "{sv}");
    while (rc >= 0 && (rc = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        rc = sd_bus_message_read(m, "s", &key);
        if (rc >= 0) rc = !strcmp(key, "Latitude") ? sd_bus_message_read(m, "v", "d", &p.latitude) :
                          !strcmp(key, "Longitude") ? sd_bus_message_read(m, "v", "d", &p.longitude) :
                          !strcmp(key, "Accuracy") ? sd_bus_message_read(m, "v", "d", &p.accuracy) :
                          !strcmp(key, "Description") ? sd_bus_message_read(m, "v", "s", &from) :
                          !strcmp(key, "Timestamp") ? sd_bus_message_read(m, "v", "(tt)", &seconds, &micros) :
                          sd_bus_message_skip(m, "v");
        if (rc >= 0) rc = sd_bus_message_exit_container(m);
    }
    if (rc < 0 || !wanted() || here.paused) return 0;
    p.time = (int64_t)seconds;
    found(p, !strncmp(from, "GPS", 3));
    return 0;
}

static int place_changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *before, *now, *client = sd_bus_message_get_path(m);
    if (!client || !*here.client || strcmp(client, here.client) || sd_bus_message_read(m, "oo", &before, &now) < 0) return 0;
    here.reading = sd_bus_slot_unref(here.reading);
    sd_bus_call_method_async(here.d->bus, &here.reading, GEOCLUE, now, PROPERTIES, "GetAll", place_read, NULL, "s", GEOCLUE ".Location");
    return 0;
}

/* It ended, as it also does a minute after the last question. */
static int owner_changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    const char *name, *before, *now;
    if (sd_bus_message_read(m, "sss", &name, &before, &now) < 0 || !*before || !*here.client) return 0;
    *here.client = 0;
    here.asking = sd_bus_slot_unref(here.asking);
    hang_up();
    here.failed = uptime();
    return 0;
}

/* ---- who wants what ---- */

static int tick(sd_event_source *s, uint64_t now, void *data)
{
    (void)s; (void)now;
    struct device *d = data;
    here.timer = sd_event_source_disable_unref(here.timer);
    location_check(d);
    if (!here.timer) return 0;
    gps_check();
    /* Radios that are on may still find something. */
    bool hopeless = gps_missing() && (here.failed || (state_get(d, "wifi") <= DEVICE_OFF && state_get(d, "cellular") <= DEVICE_OFF));
    state_int(d, "location", fresh() ? DEVICE_ONLINE : hopeless ? DEVICE_FAILED : DEVICE_STARTING);
    return 0;
}

void location_check(struct device *d)
{
    bool want = wanted() && !here.paused;
    int64_t now = uptime(), heard = here.fixed > here.asked ? here.fixed : here.asked;
    gps_run(want);
    nearby_run(want);
    if (want && !here.asking && (here.failed ? now - here.failed >= RETRY_S : !*here.client ||
                                 now - heard >= (here.satellites && heard == here.fixed ? RENEW_S : STUCK_S))) call_geoclue();
    if (want && !here.timer) timer_arm(d, &here.timer, TICK_MS, tick);
    if (!want) {
        hang_up();
        here.failed = 0;
        here.timer = sd_event_source_disable_unref(here.timer);
    }
    if (!wanted()) state_int(d, "location", DEVICE_OFF);
    else if (state_get(d, "location") <= DEVICE_OFF) state_int(d, "location", DEVICE_STARTING);
}

/* A track without names calls its handler again and again, so it goes too. */
static void nobody(void)
{
    here.callers = sd_bus_track_unref(here.callers);
    if (here.fixed > here.saved) keep_place();
    here.fixed = 0;
    location_check(here.d);
}

static int callers_gone(sd_bus_track *track, void *data)
{
    (void)track; (void)data;
    nobody();
    return 0;
}

int location_want(struct device *d, sd_bus_message *caller, bool on)
{
    int rc = on && !here.callers ? sd_bus_track_new(d->bus, &here.callers, callers_gone, NULL) : 0;
    if (rc >= 0 && here.callers)
        rc = on ? sd_bus_track_add_sender(here.callers, caller) : sd_bus_track_remove_sender(here.callers, caller);
    if (here.callers && !wanted()) nobody();
    if (on && here.last.time) gps_hint(&here.last);
    location_check(d);
    return rc < 0 ? rc : 0;
}

int location_position(struct device *d, sd_bus_message *caller, sd_bus_message *reply)
{
    (void)d;
    struct device_position none = {0}, *p = &here.last;
    /* Only for those who switched it on, so that the owner was asked. */
    bool valid = p->time && here.callers && sd_bus_track_contains(here.callers, sd_bus_message_get_sender(caller));
    if (!valid) p = &none;
    return sd_bus_message_append(reply, "bdddx", (int)valid, p->latitude, p->longitude, p->accuracy, p->time);
}

int location_lookup(struct device *d, bool on)
{
    setting_set(d, "location_lookup", on);
    state_int(d, "location_lookup", on);
    return 0;
}

/* What the phone keeps of where it was. */
int location_forget(struct device *d)
{
    char path[512];
    memset(&here.last, 0, sizeof here.last);
    here.fixed = here.saved = 0;
    gps_hint(&here.last);
    nearby_forget();
    kept_path(d, "location", path);
    return unlink(path) && errno != ENOENT ? -errno : 0;
}

void location_pause(struct device *d, bool pause)
{
    if (here.paused == pause) return;
    here.paused = pause;
    location_check(d);
}

void location_stop(struct device *d)
{
    if (here.fixed > here.saved) keep_place();
    here.callers = sd_bus_track_unref(here.callers);
    location_check(d);
}

int location_start(struct device *d)
{
    char path[512], text[128];
    long long when;
    int n = 0;
    struct device_position p;
    here.d = d;
    kept_path(d, "location", path);
    if (file_read(path, text, sizeof text) > 0 &&
        sscanf(text, "%lf %lf %lf %lld%n", &p.latitude, &p.longitude, &p.accuracy, &when, &n) == 4 &&
        text[n] == '\n' && when > 0 && sane(&p)) {
        p.time = when;
        here.last = p;
    }
    public_dir(LOCATION_DIR);
    gps_start(d);
    nearby_start(d);
    state_int(d, "location", DEVICE_OFF);
    state_int(d, "location_lookup", setting_get(d, "location_lookup", 1));
    int rc = sd_bus_add_object_vtable(d->bus, NULL, AGENT, GEOCLUE ".Agent", agent, NULL);
    if (rc < 0) return rc;
    sd_bus_match_signal_async(d->bus, NULL, GEOCLUE, NULL, GEOCLUE ".Client", "LocationUpdated", place_changed, NULL, NULL);
    sd_bus_add_match_async(d->bus, NULL, "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
                           "member='NameOwnerChanged',arg0='" GEOCLUE "'", owner_changed, NULL, NULL);
    return 0;
}
