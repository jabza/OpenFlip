// What the files of Mail share. Other Tools open a mail with app_show("mail",
// "<id>"), write one with "to:<address>" and send a file with "attach:<path>".
#pragma once
#include "app.h"
#include "mail/mail.h"

// Call these from key(), then app_go() to the app that they prepared.
void mail_compose(enum mail_how how, const struct mail *about, bool all); // mail_write_app
void mail_compose_to(const char *address);
void mail_compose_file(const char *path);
void mail_compose_draft(int64_t id);
void mail_accounts_start(bool add);  // mail_accounts_app, at the list or at a new one
extern const struct app mail_write_app, mail_accounts_app;

void mail_say(const char *what);     // A note on the list that comes next

// mail-page.c: one mail, as lines from its subject to the end of its text.
// Files and an invitation are rows that can be chosen.
void mail_page_open(int64_t id);
bool mail_page_key(enum handset_key key); // True if it moved
void mail_page_draw(int64_t now);
const struct mail *mail_page(void);       // NULL if it's gone
enum { MAIL_ROW_NONE = -1, MAIL_ROW_INVITE = 1000 };
int mail_page_chosen(void);               // A file's number or one of these
// Date and time of an event, such as "Mon 04 Jan" and "14:00 - 15:00"
void mail_when(char date[40], char time[40], int64_t start, int64_t end, bool all_day);

// The people in a list of addresses. False past the last one.
bool mail_recipient(const char *list, int i, struct mail_person *out);
const char *mail_recipients(const char *list); // Their names, for a row
