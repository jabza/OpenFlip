#pragma once

#include <poll.h>
#include <stdbool.h>

enum phone_modem_state {
    PHONE_MODEM_ABSENT, PHONE_MODEM_DISABLED, PHONE_MODEM_TRANSITION,
    PHONE_MODEM_LOCKED, PHONE_MODEM_ENABLED, PHONE_MODEM_FAILED
};
enum phone_sim_state { PHONE_SIM_ABSENT, PHONE_SIM_LOCKED, PHONE_SIM_READY };

// A known snapshot came from the current Phone1 service. "available"
// means it sees ModemManager, not that the phone can make a call.
// Unknown readings are -1. Registration retains 3GPP codes; signal is 0..100.
struct phone_snapshot {
    bool known, available;
    int modem, sim, registration, signal;
};
#define PHONE_SNAPSHOT_UNKNOWN ((struct phone_snapshot){false, false, -1, -1, -1, -1})

struct phone_client;
struct phone_client *phone_client_open(void);
void phone_client_close(struct phone_client *client);
// On each loop, dispatch bounded nonblocking work. Returns true on change.
// Initialise *snapshot to PHONE_SNAPSHOT_UNKNOWN. A NULL client is offline.
bool phone_client_update(struct phone_client *client, struct phone_snapshot *snapshot);
// Before sleeping, include *peer in poll and use the returned timeout in ms
// (negative means unlimited). Call update again after any wake or timeout.
int phone_client_poll(struct phone_client *client, struct pollfd *peer, int timeout_ms);
