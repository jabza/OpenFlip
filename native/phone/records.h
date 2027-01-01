// People, texts, drafts, calls and a few settings in one SQLite file. The phone
// service is the only writer. The shell reads the same file.
#pragma once

#include "phone.h"
#include <sqlite3.h>

enum { RECORDS_CALLS = 500 }; // The oldest calls go. Texts are never dropped.

struct records {
    sqlite3 *db;      // NULL while the file can't be used. Every call then fails.
    const char *file; // Kept by the caller.
    bool writer;
    bool damaged;     // Every call fails until records_mend.
};

bool records_open(struct records *r, const char *file, bool writer);
// Sets a damaged file aside and starts an empty one. True if it had to, and
// readers must open it again. Call it after writing. Opening does the same.
bool records_mend(struct records *r);
void records_close(struct records *r);

// A write has reached the flash when it returns true.
bool records_set(struct records *r, const char *key, const char *value);
bool records_contact_save(struct records *r, const struct contact *contact);
bool records_contact_delete(struct records *r, int64_t id);

// Both add to the conversation with that number, however it was written before.
// The modem may hand over the same text twice. Number, time and words tell.
enum records_received { RECEIVED_LOST, RECEIVED_NOW, RECEIVED_BEFORE };
enum records_received records_text_received(struct records *r, const char *number, const char *text,
                                            int64_t when);
int64_t records_text_send(struct records *r, const char *number, const char *text, int64_t when); // Id or 0
// Path is the modem's own copy of a text on its way out, or "".
bool records_text_sending(struct records *r, int64_t id, const char *path);
bool records_text_result(struct records *r, int64_t id, enum sms_state state, unsigned reference);
// A delivery report names the number and the modem's reference. 0 if unknown.
int64_t records_text_report(struct records *r, const char *number, unsigned reference,
                            enum sms_state state);
// A text that was on its way out when the service stopped. 0 if there's none.
int64_t records_text_unsent(struct records *r, char path[64]);
// Number and the whole text of one sent from here. Free the text.
char *records_text_outgoing(struct records *r, int64_t id, char number[PHONE_NUMBER]);
bool records_text_delete(struct records *r, int64_t id);
bool records_draft_save(struct records *r, const char *number, const char *text, int64_t when);
bool records_conversation_read(struct records *r, const char *number);
bool records_conversation_delete(struct records *r, const char *number);

// A call is written down when it begins and hidden until it ends, so that one
// cut short by a crash still shows up. Path is the modem's name for it.
int64_t records_call_begin(struct records *r, const char *number, enum record_kind kind, int64_t when);
bool records_call_path(struct records *r, int64_t id, const char *path);
bool records_call_answered(struct records *r, int64_t id, enum record_kind kind, int64_t since);
bool records_call_end(struct records *r, int64_t id, enum record_kind kind, int seconds);
struct records_call { int64_t id, since; enum record_kind kind; char number[PHONE_NUMBER]; };
bool records_call_find(struct records *r, const char *path, struct records_call *out);
bool records_calls_seen(struct records *r);
bool records_call_delete(struct records *r, int64_t id); // 0 clears the history.

// Reads. Names stay empty. Lists are the caller's to free. Counts are -1 when
// the file can't be read just now, and the caller keeps what it had.
void records_get(struct records *r, const char *key, char *out, int size);
int records_contacts(struct records *r, struct contact **out);
int records_conversations(struct records *r, struct conversation **out);
int records_text_count(struct records *r, const char *number);
bool records_text(struct records *r, const char *number, int back, struct sms *out);
void records_draft(struct records *r, const char *number, char out[PHONE_TEXT]);
int records_call_count(struct records *r);
int records_calls(struct records *r, int first, struct call_record *out, int max);
int records_missed(struct records *r);
