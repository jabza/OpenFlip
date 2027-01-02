// What the native screens know about calls, texts and people.
//
// Reads answer at once from saved records. Commands only ask. Their effect
// arrives later, with phone_update() returning true. link.c talks to the phone
// service and fake.c simulates it for the PC and the browser.
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum {
    PHONE_NUMBER = 32,  // Bytes including the terminator, for all three.
    PHONE_NAME = 64,
    PHONE_TEXT = 1600   // Ten joined texts. Longer ones are cut when shown.
};

// Status. Unknown readings are -1.
enum phone_modem_state {
    PHONE_MODEM_ABSENT, PHONE_MODEM_DISABLED, PHONE_MODEM_TRANSITION,
    PHONE_MODEM_LOCKED, PHONE_MODEM_ENABLED, PHONE_MODEM_FAILED
};
enum phone_sim_state { PHONE_SIM_ABSENT, PHONE_SIM_LOCKED, PHONE_SIM_READY, PHONE_SIM_BLOCKED };
enum phone_data_state { PHONE_DATA_OFF, PHONE_DATA_CONNECTING, PHONE_DATA_ON, PHONE_DATA_FAILED };
struct phone_status {
    bool known;       // The phone service has answered.
    bool radio;       // Turned on by the owner. Nothing transmits while false.
    int modem, sim;
    int registration; // 3GPP code: 1 home, 5 roaming, 2 searching, 3 denied.
    int signal;       // 0..100
    int tries;        // Attempts left for the PIN, or the PUK when blocked.
    int data;         // Off means the owner's choice. Connecting includes waiting
                      // for a network or for the radio.
    int country;      // The network's, by its mobile code. 234 is the United Kingdom.
    char operator_name[32];
};
void phone_status(struct phone_status *out);
void phone_radio(bool on);
void phone_data(bool on);
// The access point for mobile data. Without a name the network picks its own.
struct phone_apn { char name[101], user[65], password[65]; bool roaming; };
bool phone_apn(struct phone_apn *out); // False if it can't be read now.
void phone_apn_save(const struct phone_apn *apn);
// The network's clock. It tells when the phone registers and when the time zone
// changes. False if it never did, or not for half a day.
struct phone_time {
    int64_t wall; // Now, in ms since 1970.
    int64_t age;  // How long ago the service passed it on, in ms.
    int offset;   // From UTC in minutes, with summer time. As of then.
};
bool phone_time(struct phone_time *out);
// Each call spends one attempt. Never repeat one without a new key press.
void phone_unlock(const char *pin);
void phone_unblock(const char *puk, const char *pin);

// Calls. At most one is active and one waits or is held. The one that needs an
// answer comes first. An ended call stays for about two seconds to be read.
enum call_state {
    CALL_DIALLING, CALL_ALERTING, CALL_INCOMING, CALL_WAITING,
    CALL_ACTIVE, CALL_HELD, CALL_ENDED
};
enum call_end { CALL_END_NORMAL, CALL_END_BUSY, CALL_END_REFUSED, CALL_END_NO_SERVICE, CALL_END_ERROR };
struct phone_call {
    unsigned id;
    enum call_state state;
    enum call_end end;
    int64_t since; // Monotonic ms when it was answered, 0 before that.
    char number[PHONE_NUMBER], name[PHONE_NAME]; // Number is empty if withheld.
};
enum { PHONE_CALLS = 2 };
int phone_calls(struct phone_call out[PHONE_CALLS]);
enum phone_route { ROUTE_EARPIECE, ROUTE_SPEAKER, ROUTE_HEADSET, ROUTE_BLUETOOTH };
struct phone_audio { enum phone_route route; bool muted; };
struct phone_audio phone_audio(void);
// False if this can't be dialled at all. An emergency number also works without
// a SIM or a PIN. If the radio is off, it turns it on and leaves it on.
bool phone_dial(const char *number);
bool phone_emergency(const char *number);
void phone_answer(unsigned id);      // Holds an active call first.
void phone_hang_up(unsigned id);     // Also declines. 0 ends every call.
void phone_swap(void);
void phone_tone(char key);           // 0-9, * or # during a call.
void phone_mute(bool on);
void phone_speaker(bool on);

// People, sorted by name. The filter holds keypad digits. "253" finds
// Alex and every number that contains 253. NULL or "" finds everyone.
struct contact {
    int64_t id; // 0 for one not saved yet.
    char name[PHONE_NAME], number[PHONE_NUMBER];
};
int phone_contact_count(const char *filter);
int phone_contacts(const char *filter, int first, struct contact *out, int max);
bool phone_contact(int64_t id, struct contact *out);
void phone_contact_save(const struct contact *contact);
void phone_contact_delete(int64_t id);
// Compares numbers written with or without a country code. False leaves out as is.
bool phone_name(const char *number, char out[PHONE_NAME]);

// Conversations, newest first. One with only a draft is included.
struct conversation {
    char number[PHONE_NUMBER], name[PHONE_NAME]; // Name is empty if unknown.
    char text[80];  // Start of the newest message or of the draft.
    int64_t when;   // Wall clock in ms.
    int unread;
    bool draft, mine, failed;
};
int phone_conversation_count(void);
int phone_conversations(int first, struct conversation *out, int max);
void phone_conversation_read(const char *number);
void phone_conversation_delete(const char *number);

enum sms_state { SMS_RECEIVED, SMS_SENDING, SMS_SENT, SMS_DELIVERED, SMS_FAILED };
struct sms {
    int64_t id, when;
    enum sms_state state;
    char text[PHONE_TEXT]; // UTF-8. Empty for a picture or settings message.
};
int phone_sms_count(const char *number);
bool phone_sms(const char *number, int back, struct sms *out); // 0 is the newest.
bool phone_sms_send(const char *number, const char *text);
void phone_sms_retry(int64_t id);
void phone_sms_delete(int64_t id);
void phone_draft(const char *number, char out[PHONE_TEXT]);
void phone_draft_save(const char *number, const char *text); // "" removes it.
int phone_unread(void);

// Call history, newest first.
enum record_kind { RECORD_OUT, RECORD_IN, RECORD_MISSED, RECORD_DECLINED };
struct call_record {
    int64_t id, when;
    enum record_kind kind;
    int seconds;
    bool seen;
    char number[PHONE_NUMBER], name[PHONE_NAME];
};
int phone_record_count(void);
int phone_records(int first, struct call_record *out, int max);
void phone_records_seen(int64_t id); // And earlier ones from that number. 0 is all.
void phone_record_delete(int64_t id); // 0 clears the history.
int phone_missed(void); // Not seen yet.

// Something that deserves a sound and a notice. Returns false when there is
// nothing new since the last call. Ringing comes from phone_calls() instead.
struct phone_event {
    enum { PHONE_SMS_ARRIVED, PHONE_CALL_MISSED, PHONE_SMS_NOT_SENT } kind;
    char number[PHONE_NUMBER], name[PHONE_NAME], text[80];
};
bool phone_event(struct phone_event *out);

// The shell's side. Call update on each loop, and again after any wake.
struct pollfd;
void phone_open(void);
void phone_close(void);
bool phone_update(int64_t now);
// Adds one descriptor to wait on, or fd -1, and returns the wait in ms, at
// most timeout. Negative means no limit.
int phone_wait(struct pollfd *peer, int timeout, int64_t now);

// Shared by both backends.
// A name fits with one press for each of its letters, and also with as many as a text takes: 9675 and 99966677755 are York.
bool phone_matches(const char *digits, const char *name, const char *number);
// The letters of the name that the keys stand for, or the digits if it isn't the name.
void phone_matched(const char *digits, const char *name, char out[PHONE_NAME]);
void phone_unmatch(char *digits, const char *name); // Without the last one of those letters
enum { PHONE_TYPED = 48 };               // For the digits
bool phone_same_number(const char *a, const char *b);
// With the spaces that people write, if it came without any. Knows Britain and North America.
void phone_spaced(const char *number, bool british, char out[PHONE_NUMBER]);
int phone_name_order(const char *a, const char *b); // For sorting. Ignores accents.
int phone_letter(const char *text);      // The first one, small and without its accent
int phone_letter_key(int letter);        // '2' for a to c
// Without its punctuation. False for codes such as *100# and anything with letters.
bool phone_dialable(const char *number, char clean[PHONE_NUMBER]);
