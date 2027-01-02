// What the native screens know about mail, its accounts and their calendars.
//
// Reads answer at once from what the mail service has saved. Commands only ask.
// Their effect arrives later, with mail_update() returning true. link.c talks to
// the service and fake.c simulates it for the PC and the browser.
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum {
    MAIL_ADDRESS = 96,   // Bytes including the terminator, for all of them.
    MAIL_NAME = 64,
    MAIL_SUBJECT = 160,
    MAIL_TO = 512,       // Addresses with a comma between them
    MAIL_WRITE = 4000,   // What can be written here
    MAIL_READ = 65536,   // What is shown. The rest of a longer one is cut.
    MAIL_PATH = 256,
    MAIL_URL = 1024,
    MAIL_ACCOUNTS = 8
};

// --- accounts ---

enum mail_kind { MAIL_GOOGLE, MAIL_OUTLOOK, MAIL_OTHER };
// Why the last check didn't work.
enum mail_trouble {
    MAIL_FINE, MAIL_OFFLINE, MAIL_SIGN_IN, // The password or the permission isn't valid any more.
    MAIL_REFUSED,                          // The server answered with something else than mail.
    MAIL_FULL                              // No room on the phone
};
struct mail_account {
    int64_t id;
    enum mail_kind kind;
    enum mail_trouble trouble, calendar_trouble;
    bool mail, calendar;
    char address[MAIL_ADDRESS], name[MAIL_NAME]; // The name is what others see.
};
int mail_accounts(struct mail_account out[MAIL_ACCOUNTS]);
void mail_account_save(const struct mail_account *account); // Only its name and the two switches
void mail_account_remove(int64_t id); // With everything of it on the phone

// Signing in. One at a time.
enum mail_signing {
    MAIL_SIGN_IDLE, MAIL_SIGN_BUSY,
    MAIL_SIGN_CODE,     // Type the code at the address, on any screen. Then it goes on by itself.
    MAIL_SIGN_SERVERS,  // Nobody knows this provider. Ask for the servers.
    MAIL_SIGN_DONE, MAIL_SIGN_WRONG, MAIL_SIGN_OFFLINE, MAIL_SIGN_REFUSED, MAIL_SIGN_EXPIRED,
    MAIL_SIGN_UNAVAILABLE // This build can't sign in to that provider.
};
struct mail_sign_in { enum mail_signing state; char code[16], url[96]; };
struct mail_sign_in mail_signing(void);
// Empty servers are found by the address. An account with this address gets
// the new password and keeps its mails.
struct mail_servers { char imap[64], smtp[64], user[MAIL_ADDRESS]; };
void mail_sign_in(enum mail_kind kind, const char *address, const char *password, const struct mail_servers *servers);
void mail_sign_stop(void);

// --- mails ---

enum mail_folder { MAIL_INBOX, MAIL_SENT, MAIL_DRAFTS, MAIL_ARCHIVE, MAIL_SPAM, MAIL_TRASH, MAIL_FOLDERS };
// Drafts holds what was written here and isn't sent yet.
enum mail_state { MAIL_RECEIVED, MAIL_DRAFT, MAIL_WAITING, MAIL_SENDING, MAIL_FAILED };
struct mail_head {
    int64_t id, when;       // Wall clock in ms
    enum mail_state state;
    bool unread;
    char name[MAIL_NAME], subject[MAIL_SUBJECT]; // Who it's from, or to if it's mine
};
// Newest first. Account 0 is all of them.
int mail_count(int64_t account, enum mail_folder folder);
int mail_heads(int64_t account, enum mail_folder folder, int first, struct mail_head *out, int max);
int mail_unread(int64_t account);            // In the inbox
bool mail_older(int64_t account, enum mail_folder folder); // The server has more.
void mail_fetch_older(int64_t account, enum mail_folder folder);
void mail_check(int64_t account, enum mail_folder folder);
bool mail_busy(void);                        // A check or a folder is on its way.
enum mail_trouble mail_trouble(int64_t account);

enum mail_part { MAIL_AWAY, MAIL_COMING, MAIL_HERE, MAIL_GONE };
struct mail_invite {
    bool any, cancelled;
    enum mail_reply { MAIL_NO_REPLY, MAIL_YES, MAIL_MAYBE, MAIL_NO } reply;
    int64_t start, end;     // Wall clock in ms. Midnight of the local day for a whole day.
    bool all_day, repeats;
    char title[MAIL_SUBJECT], place[MAIL_SUBJECT];
};
struct mail {
    int64_t id, account, when;
    enum mail_folder folder;
    bool many;              // It went to others as well.
    enum mail_part text_is; // Coming means that it's on its way, gone that it failed.
    int files, links;
    char name[MAIL_NAME], address[MAIL_ADDRESS], subject[MAIL_SUBJECT], to[MAIL_TO];
    struct mail_invite invite;
};
bool mail_get(int64_t id, struct mail *out); // False if it's gone. Asks for a text that isn't here.
int mail_text(int64_t id, char *out, int size); // Its length
struct mail_link { char text[64], url[MAIL_URL]; };
bool mail_link(int64_t id, int i, struct mail_link *out);

struct mail_file {
    char name[96], type[64];
    int64_t size;           // As the sender says, in bytes
    enum mail_part is;
    int percent;
    char path[MAIL_PATH];   // Once it's here. The service removes it again after some days.
};
bool mail_file(int64_t id, int i, struct mail_file *out);
void mail_file_fetch(int64_t id, int i);

void mail_read(int64_t id, bool read);
void mail_move(int64_t id, enum mail_folder folder); // From Trash to Trash deletes it for good.
// To an invitation. The subject is for a mail, if the calendar can't tell them.
void mail_answer(int64_t id, enum mail_reply reply, const char *subject);

// --- writing ---

enum mail_how { MAIL_NEW, MAIL_REPLY, MAIL_FORWARD };
struct mail_draft {
    int64_t id;             // mail_draft_new() gives one.
    int64_t account, about; // The mail it answers or passes on
    enum mail_how how;
    enum mail_state state;
    char to[MAIL_TO], subject[MAIL_SUBJECT], text[MAIL_WRITE], file[MAIL_PATH];
    bool picked;            // The owner chose the file just now. The service keeps a copy, so a draft that is opened again needs only its name.
};
int64_t mail_draft_new(void);
bool mail_draft(int64_t id, struct mail_draft *out);
void mail_draft_save(const struct mail_draft *draft);
void mail_draft_delete(int64_t id);
void mail_send(const struct mail_draft *draft); // Also once more after a failure
struct mail_person { char name[MAIL_NAME], address[MAIL_ADDRESS]; };
// Whoever a mail came from or went to, if a name or the address starts with this.
int mail_people(const char *start, struct mail_person *out, int max);

// --- calendars ---

struct calendar {
    int64_t id, account;
    bool writable, shown;
    char name[MAIL_NAME];
};
int mail_calendars(struct calendar *out, int max);
void mail_calendar_show(int64_t id, bool shown);
enum { MAIL_NO_REMINDER = -1 };
struct agenda {
    int64_t id, calendar;    // Id 0 for a new one
    int64_t start, end;      // Wall clock in ms, unless it's for whole days
    int32_t day, last;       // As in when_number(). The local days it touches
    bool all_day, repeats, writable;
    int repeat;              // When it's saved, as in events.h
    int remind;              // Minutes before the start, or after it if it's below MAIL_NO_REMINDER
    char title[MAIL_SUBJECT], place[MAIL_SUBJECT];
};
// What falls on these days, by start. Each time of a repeating one is its own.
int mail_agenda(int day, int last, struct agenda *out, int max);
bool mail_event(int64_t id, struct agenda *out);
uint32_t mail_agenda_days(int first); // A bit for each of 31 days that has something
// Those whose reminder came after one moment and not after the other, and when
// the next one comes, or 0. Wall clock in ms.
int mail_reminders(int64_t after, int64_t until, struct agenda *out, int max);
int64_t mail_next_reminder(int64_t after);
void mail_event_save(const struct agenda *event);
void mail_event_delete(int64_t id); // Of a repeating one only this time

// --- news ---

struct mail_event_news {
    enum { MAIL_ARRIVED, MAIL_NOT_SENT } kind;
    int count;              // How many arrived
    int64_t id;             // The newest
    char name[MAIL_NAME], subject[MAIL_SUBJECT];
};
bool mail_news(struct mail_event_news *out);

// The shell's side, like phone_update() and phone_wait().
struct pollfd;
void mail_open(void);
bool mail_update(int64_t now);
unsigned mail_version(void); // Another number once anything that's kept may have changed
int mail_wait(struct pollfd *peer, int timeout, int64_t now);
