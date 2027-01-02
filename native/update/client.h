#pragma once

#include "update.h"
#include <poll.h>
#include <stdbool.h>

struct update_snapshot {
    bool known;
    enum update_state state;
    char current[24], available[24];
    int progress;
    char problem[16];   // "", "wifi", "power", "space", "download" or "bundle"
    bool automatic;
};

enum update_request {
    UPDATE_REFRESH, UPDATE_CHECK, UPDATE_INSTALL, UPDATE_RESTART,
    UPDATE_AUTOMATIC_ON, UPDATE_AUTOMATIC_OFF
};

struct update_client;
struct update_client *update_client_open(void);
void update_client_close(struct update_client *client);
// Nonblocking. The service starts on the first request and stops by itself,
// so open the client with the screen and send UPDATE_REFRESH.
bool update_client_send(struct update_client *client, enum update_request request);
// Same loop as phone_client_update and phone_client_poll.
bool update_client_update(struct update_client *client, struct update_snapshot *snapshot);
int update_client_poll(struct update_client *client, struct pollfd *peer, int timeout_ms);

// One line for a Settings row, at most 22 characters, and what OK does on it.
// UPDATE_REFRESH means that OK does nothing right now.
enum { UPDATE_LABEL = 64 };
void update_label(const struct update_snapshot *snapshot, char text[UPDATE_LABEL]);
enum update_request update_action(const struct update_snapshot *snapshot);
