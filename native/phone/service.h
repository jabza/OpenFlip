// Inside the phone service. One thread that never waits for an answer.
#pragma once

#include "bus.h"
#include "records.h"
#include <string.h>
#include <systemd/sd-bus.h>

#define DBUS "org.freedesktop.DBus"
#define BUS_PATH "/org/freedesktop/DBus"
#define PROPERTIES DBUS ".Properties"
#define MM "org.freedesktop.ModemManager1"
#define ROOT "/org/freedesktop/ModemManager1"
#define MODEMS ROOT "/Modem"
#define MODEM MM ".Modem"
#define CELL MODEM ".Modem3gpp"
#define VOICE MODEM ".Voice"
#define MESSAGING MODEM ".Messaging"
#define SIMPLE MODEM ".Simple"
#define CLOCK MODEM ".Time"
#define SIM MM ".Sim"
#define CALL MM ".Call"
#define SMS MM ".Sms"
#define BEARER MM ".Bearer"
#define DEVICE "org.openflip.Device1"

enum { UNKNOWN = -1 };
enum { POWER_OFF = 1, POWER_LOW, POWER_ON }; // MMModemPowerState

// Modem and SIM use the numbers in phone.h. Unknown readings are -1.
struct status {
    int modem, sim, registration, signal;
    bool blocked;
    int tries, power, country;
    char operator_name[32];
};

struct service;
struct call {
    struct service *s;
    sd_bus_slot *asked;    // A question about this call that's still open.
    unsigned id;           // 0 for a free place.
    enum call_state state;
    enum call_end end;
    int64_t since, record;
    enum record_kind kind;
    bool known;            // False until ModemManager has described it.
    bool emergency, answering, starting;
    bool ending;           // To be ended as soon as the modem can.
    bool over;             // Ended, but the reason is still to come.
    bool extra;            // A third call. It's turned away and never shown.
    int tried;             // The round of reading in which the modem wasn't ready.
    char path[64], number[PHONE_NUMBER];
};

struct apn { char name[101], user[65], password[65]; };

struct link {
    char interface[16], address[46], gateway[46], dns[3][46];
    unsigned prefix, mtu;
};

struct service {
    sd_bus *bus;
    struct records records;
    char owner[256];       // ModemManager's unique name, or "".
    char modem[64];        // Its one modem, or "".
    char sim[64];          // The modem's SIM, or "".

    // The reader of status.c. Path is what it found, before it's all read.
    sd_bus_slot *pending;
    char path[64], card[64];
    struct status current, next;
    int stage, present, rounds;
    bool dirty;

    bool radio, data;      // What the owner chose.
    bool asked;            // The modem was told, and isn't told again.
    sd_bus_slot *silencing, *unlocking;
    char emergency[128];   // " 112 911 999 " and what the SIM adds.
    char sim_emergency[96];

    struct call calls[RECORDS_OPEN];
    unsigned last_call;
    int64_t give_up;       // When to stop waiting for a modem in an emergency.
    sd_bus_slot *listing, *tone;
    char tones[32];
    enum phone_route route;
    bool muted;

    sd_bus_slot *text_asked; // Reading the modem's texts, one after another.
    int64_t text_next;       // The lowest number that wasn't looked at yet.
    bool text_again;
    sd_bus_slot *send_asked; // Sending, one after another.
    int64_t outbox[8];       // Record of each, 0 after the last.
    char outgoing[64];       // The modem's copy of the first one.

    sd_bus_slot *data_asked;
    int data_state;
    bool data_tried, roaming;
    int64_t data_since;
    bool listed;             // The name came from the provider list.
    int listed_next;         // Which of its names to use. It stays at one that works.
    int64_t data_wait, data_retry; // How long to wait after a failure, and until when.
    char bearer[64];
    struct link link;
    sd_bus_slot *time_asked;
    bool time_tried;
    int64_t network_time, network_at; // At that boot time. 0 if unknown.
    int network_offset;

    int told;              // What the device was told about the radio, or -1.
    const char *audio;     // The last route the device was told, or NULL.
    int repeats;           // How often it had to be told again in these calls.
    sd_bus_slot *holding;
    bool held;
    int awake;             // Keeps the phone from standby while it's open.
};

// status.c
int64_t now_ms(void);      // Monotonic
int64_t wall_ms(void);     // 0 if the clock isn't set.
// Calls ModemManager. Without a reply function nobody waits for the outcome.
int ask(struct service *s, sd_bus_slot **slot, const char *path, const char *interface, const char *member,
        sd_bus_message_handler_t reply, void *data, int seconds, const char *types, ...);
#define GET(s, slot, path, interface, name, reply, data) \
    ask(s, slot, path, PROPERTIES, "Get", reply, data, 2, "ss", interface, name)
#define GET_ALL(s, slot, path, interface, reply, data) \
    ask(s, slot, path, PROPERTIES, "GetAll", reply, data, 2, "s", interface)
// Reads the named entries of an a{sv}, the last name being NULL. Strings point
// into the message. For a dictionary inside it, value is another such list.
struct field { const char *name, *type; void *value; };
int read_fields(sd_bus_message *m, const struct field *fields);
bool failed(sd_bus_message *m);
int refuse(sd_bus_error *error, const char *name);
#define INVALID SD_BUS_ERROR_INVALID_ARGS
int done(sd_bus_message *m, int r);  // Answers a command, or passes an error on.
// What a Get method returns and its signal carries.
typedef int append_fn(sd_bus_message *m, const struct service *s);
int answer(sd_bus_message *m, struct service *s, append_fn *append);
void announce(struct service *s, const char *signal, append_fn *append);
void records_changed(struct service *s, unsigned tables);
void event(struct service *s, int kind, const char *number, const char *text);
void detail_changed(struct service *s);
void radio_set(struct service *s, bool on);
void radio_again(struct service *s); // Somebody new has to be told.
bool registered(const struct service *s);

// calls.c
int calls_get(sd_bus_message *m, void *data, sd_bus_error *error);
int call_dial(sd_bus_message *m, void *data, sd_bus_error *error);
int call_answer(sd_bus_message *m, void *data, sd_bus_error *error);
int call_hang_up(sd_bus_message *m, void *data, sd_bus_error *error);
int call_swap(sd_bus_message *m, void *data, sd_bus_error *error);
int call_tone(sd_bus_message *m, void *data, sd_bus_error *error);
int call_mute(sd_bus_message *m, void *data, sd_bus_error *error);
int call_route(sd_bus_message *m, void *data, sd_bus_error *error);
int call_added(sd_bus_message *m, void *data, sd_bus_error *error);
int call_changed(sd_bus_message *m, void *data, sd_bus_error *error);
void calls_scan(struct service *s); // Finds calls that were there before.
void calls_next(struct service *s); // Goes on with a call that waits for the modem.
void calls_end(struct service *s);  // Hangs up everything.
void calls_lost(struct service *s); // The modem is gone, and its calls with it.
int64_t calls_deadline(const struct service *s); // Wait in ms, or INT64_MAX.
bool calls_busy(const struct service *s);
const char *calls_audio(const struct service *s);

// texts.c
int text_send(sd_bus_message *m, void *data, sd_bus_error *error);
int text_retry(sd_bus_message *m, void *data, sd_bus_error *error);
int text_changed(sd_bus_message *m, void *data, sd_bus_error *error);
void texts_scan(struct service *s);
void texts_lost(struct service *s);
bool texts_busy(const struct service *s);

// store.c: commands that only change what's saved.
int contact_save(sd_bus_message *m, void *data, sd_bus_error *error);
int contact_delete(sd_bus_message *m, void *data, sd_bus_error *error);
int text_delete(sd_bus_message *m, void *data, sd_bus_error *error);
int draft_save(sd_bus_message *m, void *data, sd_bus_error *error);
int conversation_read(sd_bus_message *m, void *data, sd_bus_error *error);
int conversation_delete(sd_bus_message *m, void *data, sd_bus_error *error);
int log_seen(sd_bus_message *m, void *data, sd_bus_error *error);
int log_delete(sd_bus_message *m, void *data, sd_bus_error *error);

// data.c
int data_set(sd_bus_message *m, void *data, sd_bus_error *error);
int apn_set(sd_bus_message *m, void *data, sd_bus_error *error);
int link_get(sd_bus_message *m, void *data, sd_bus_error *error);
int time_get(sd_bus_message *m, void *data, sd_bus_error *error);
int link_changed(sd_bus_message *m, void *data, sd_bus_error *error);
int time_changed(sd_bus_message *m, void *data, sd_bus_error *error);
int64_t read_time(const char *text, int *offset); // ISO 8601, 0 if it's not.
void data_update(struct service *s);
void data_again(struct service *s); // The owner changed something.
void data_lost(struct service *s);
void data_next(struct service *s);              // Tries again once it's time.
int64_t data_deadline(const struct service *s); // Wait in ms, or INT64_MAX.
void time_update(struct service *s);

// provider.c: internet access point n of the operator with this code, from 0 on.
bool provider_apn(const char *code, int n, struct apn *out);

// device.c: org.openflip.Device1. It may be missing. Nothing depends on it.
int device_appeared(sd_bus_message *m, void *data, sd_bus_error *error);
int device_changed(sd_bus_message *m, void *data, sd_bus_error *error);
void device_radio(struct service *s, bool on);
void device_land(struct service *s);   // Ends flight mode, for an emergency call.
void device_mute(struct service *s, bool on);
void device_update(struct service *s); // Call audio and standby, as needed now.
