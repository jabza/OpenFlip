#pragma once
// Shared by the update service and its client. D-Bus carries these numbers.

#define UPDATE "org.openflip.Update1"
#define UPDATE_PATH "/org/openflip/Update1"
#define UPDATE_STATUS "ussusb"  // state, current, available, progress, problem, automatic

enum update_state {
    UPDATE_IDLE,         // no newer release known
    UPDATE_CHECKING,
    UPDATE_AVAILABLE,
    UPDATE_DOWNLOADING,  // progress is 0..100
    UPDATE_INSTALLING,   // progress is 0..100
    UPDATE_READY,        // starts with the next restart
    UPDATE_TRIAL,        // just restarted into it, confirmed after about a minute
    UPDATE_ROLLED_BACK,  // "available" did not start, "current" took over again
    UPDATE_STATES
};
