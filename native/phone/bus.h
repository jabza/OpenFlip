// What the phone service and the shell say to each other over D-Bus.
#pragma once

#define PHONE "org.openflip.Phone1"
#define PHONE_PATH "/org/openflip/Phone1"
#ifndef PHONE_RECORDS
#define PHONE_RECORDS "/var/lib/openflip-phone/records.db"
#endif
#define PHONE_EMERGENCY " 112 911 999 " // Always among the emergency numbers.

// Each of these is the reply to a Get method and the same-named Changed signal.
// Status: has ModemManager an owner, modem, SIM, registration, signal.
#define PHONE_STATUS "biiii"
// Detail: radio on, SIM wants the PUK, attempts left, data state, operator, the
// emergency numbers with spaces between them, and the network's country code.
#define PHONE_DETAIL "bbiissi"
// Calls: id, state, end, monotonic answer time in ms and number of each. Then
// the audio route and whether the microphone is off. An ended call comes once.
#define PHONE_CALLS_LIST "a(uiixs)"
#define PHONE_CALLS_ALL PHONE_CALLS_LIST "ib"
// Link: interface, address, prefix, gateway, DNS servers and MTU of the mobile
// data connection, IPv4 only. No interface means no link. An interface without
// an address wants DHCP. Nothing here sets up the interface.
#define PHONE_LINK "ssusasu"
// Time: the network's clock now in ms since 1970, and its offset from UTC in
// minutes with summer time. 0 if it never told or that was half a day ago.
#define PHONE_TIME "xi"

// RecordsChanged carries the tables that changed.
enum {
    RECORDS_PEOPLE = 1, RECORDS_TEXTS = 2, RECORDS_LOG = 4, RECORDS_SETTINGS = 8,
    RECORDS_FILE = 16 // A new file. Open it again.
};

// Errors a command can give. Anything else is an argument that makes no sense.
#define PHONE_ERROR_OFF PHONE ".Error.RadioOff"
#define PHONE_ERROR_BUSY PHONE ".Error.Busy"
#define PHONE_ERROR_STORE PHONE ".Error.NotSaved"

// Data states and the rest use the numbers in phone.h.
