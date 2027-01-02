// The network half of mail. One of these works through one thing at a time, on
// a thread of its own. Every function says what was in the way, or MAIL_FINE.
#pragma once
#include "ics.h"
#include "imap.h"
#include "store.h"
#include "web.h"

struct sync {
    struct store *store;
    struct imap imap;
    struct web web;
    bool open;               // The line to this account is still there.
    int folder;              // Selected on it, or -1
    int64_t account;         // 0 for none
    enum mail_kind kind;
    char address[MAIL_ADDRESS], name[MAIL_NAME], user[MAIL_ADDRESS], server[80], smtp[80], secret[256];
    char dav[256], home[512]; // Where to ask for calendars, and where they turned out to be
    // What the last folder brought that the owner hasn't seen
    int arrived;
    int64_t newest;
    void (*changed)(void *ctx);                                     // Something on the screen may be different.
    void (*progress)(void *ctx, int64_t mail, int file, int percent);
    void *ctx;
};

bool sync_account(struct sync *s, int64_t id);      // Turns to it. False if it's gone.
void sync_close(struct sync *s);
enum mail_trouble sync_join(struct sync *s);        // Connects if it isn't already
enum mail_trouble sync_folder(struct sync *s, enum mail_folder role);
enum mail_trouble sync_older(struct sync *s, enum mail_folder role);
enum mail_trouble sync_ops(struct sync *s);         // What was done here while the phone was offline
enum mail_trouble sync_text(struct sync *s, int64_t mail);
enum mail_trouble sync_file(struct sync *s, int64_t mail, int file);
enum mail_trouble sync_send(struct sync *s, int64_t draft); // Also says it in the draft's state
// Whether these servers take that password. Fills in what it found.
enum mail_trouble sync_try(struct sync *s);

bool sync_secret(int64_t account, char *out, size_t size);
bool sync_secret_save(int64_t account, const char *secret); // NULL removes it
void sync_remove_files(int64_t mail);

// dav.c
enum mail_trouble sync_calendars(struct sync *s); // All of it: what was done here, then what's new there
// A new event, or a change to one. Both are here at once and there with the next sync.
bool sync_event_save(struct store *s, const struct agenda *event, const struct ics_zone *zone);
bool sync_event_delete(struct store *s, int64_t id);
bool sync_answer(struct store *s, int64_t mail, enum mail_reply reply, const char *subject);

// smtp.c
enum smtp_result { SMTP_SENT, SMTP_LATER, SMTP_NEVER, SMTP_SIGN_IN, SMTP_UNSURE };
enum smtp_result smtp_send(const char *server, const char *user, const char *password, const char *from,
                           const char *to, const char *mail, size_t size); // No mail only tries the password
