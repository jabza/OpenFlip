// Everything about mail that is kept on the phone. Only the service writes it.
// The shell opens the same file to read.
#pragma once
#include "mail.h"
#include <sqlite3.h>
#include <stddef.h>

// Times of whole days are midnight in UTC, whatever the time zone is. Day is a
// number as in native/when.h.
enum { FIRST_DAY_OF_1970 = 719468, DAY_S = 24*60*60 };

#ifndef MAIL_FOLDER
#define MAIL_FOLDER "/var/lib/openflip-mail"
#endif

struct store { sqlite3 *db; bool writer, damaged, busy; char file[256]; }; // busy: something couldn't be read for now
bool store_open(struct store *s, const char *file, bool writer);
void store_close(struct store *s);

// Types has one letter for each value: i for int64_t, s for a string, and z for
// a string that is NULL when it's empty.
sqlite3_stmt *store_ask(struct store *s, const char *sql, const char *types, ...);
bool store_row(sqlite3_stmt *query);
bool store_done(struct store *s, sqlite3_stmt *query);
#define store_run(s, ...) store_finish(s, store_ask(s, __VA_ARGS__))
#define store_number(s, otherwise, ...) store_value(s, otherwise, store_ask(s, __VA_ARGS__))
bool store_finish(struct store *s, sqlite3_stmt *query);      // Runs it to its end
int64_t store_value(struct store *s, int64_t otherwise, sqlite3_stmt *query); // Its first column
void store_text(char *out, size_t size, sqlite3_stmt *query, int column);
#define STORE_TEXT(out, query, column) store_text(out, sizeof (out), query, column)
bool store_begin(struct store *s);
bool store_commit(struct store *s, bool good);                // Takes all of it back if it isn't
// For what trickles in from a server. Batch begins unless something has begun.
// Pause keeps it, which has to happen before anything waits for the network:
// the owner's own changes can't get in until then.
void store_batch(struct store *s);
void store_pause(struct store *s);

// What mail.h asks for
int store_accounts(struct store *s, struct mail_account out[MAIL_ACCOUNTS]);
int store_count(struct store *s, int64_t account, enum mail_folder folder);
int store_heads(struct store *s, int64_t account, enum mail_folder folder, int first, struct mail_head *out, int max);
int store_unread(struct store *s, int64_t account);
bool store_older(struct store *s, int64_t account, enum mail_folder folder);
bool store_mail(struct store *s, int64_t id, struct mail *out);
int store_mail_text(struct store *s, int64_t id, char *out, int size);
bool store_link(struct store *s, int64_t id, int i, struct mail_link *out);
bool store_file(struct store *s, int64_t id, int i, struct mail_file *out);
bool store_draft(struct store *s, int64_t id, struct mail_draft *out);
int store_people(struct store *s, const char *start, struct mail_person *out, int max);
int store_calendars(struct store *s, struct calendar *out, int max);
int store_agenda(struct store *s, int day, int last, struct agenda *out, int max);
bool store_event(struct store *s, int64_t id, struct agenda *out);
uint32_t store_agenda_days(struct store *s, int first);
int store_reminders(struct store *s, int64_t after, int64_t until, struct agenda *out, int max);
int64_t store_next_reminder(struct store *s, int64_t after);
