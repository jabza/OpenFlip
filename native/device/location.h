#pragma once
/* Shared only by location.c, gps.c, nearby.c and load.c.
 *
 * location.c  who wants to know, and GeoClue, which weighs all there is
 * gps.c       the satellite receiver. Gives GeoClue what it finds
 * nearby.c    what GeoClue asks about Wi-Fi routers and radio masts
 * load.c      a page from the internet */
#include "client.h"
#include "module.h"

/* Here are the receiver's socket and the address of nearby.c. Only GeoClue's
 * own user can read them. */
#ifndef LOCATION_DIR
#define LOCATION_DIR "/run/openflip-location"
#endif
#define GEOCLUE_USER "geoclue"

int64_t uptime(void);                   /* seconds since the phone started, also of sleep. Tests hurry it */
bool sane(const struct device_position *);
double apart(double latitude, double longitude, double latitude2, double longitude2); /* metres */
unsigned geoclue_group(void);           /* 0 if there is none, as on a computer */

int gps_start(struct device *);
void gps_run(bool on);
bool gps_missing(void);                 /* the receiver doesn't answer, or refuses */
void gps_check(void);                   /* a network may have come, for the satellite forecast */
void gps_hint(const struct device_position *); /* a rough place helps it to start */
/* The last place from satellites and how long ago that was. GeoClue knows its
 * accuracy only in steps. */
struct gps_fix { struct device_position at; double speed; int64_t when; };
const struct gps_fix *gps_last(void);   /* NULL if it had none since it was turned on */

int nearby_start(struct device *);
void nearby_run(bool on);
void nearby_forget(void);

/* curl, as a child, so that a slow server holds up nothing. body: NULL for a
 * plain request, else JSON, and https only. *self is the owner's, and NULL
 * again before done is called. size 0: it failed. */
struct load;
typedef void load_done(struct device *, char *data, size_t size);
bool load_start(struct device *, struct load **self, const char *url, const char *body, size_t max, load_done *);
void load_cancel(struct load **self);   /* done isn't called */
