// What the mail service and the shell say to each other over D-Bus. All of the
// mails, events and accounts are in the database, which the shell only reads.
#pragma once

#define MAIL_BUS "org.openflip.Mail1"
#define MAIL_BUS_PATH "/org/openflip/Mail1"

// Account, folder, and the time zone as in native/zones.h: its rule, its name.
// Account 0 is all of them.
#define MAIL_CHECK "xiss"
#define MAIL_OLDER "xi"
#define MAIL_ITEM "xi"      // A mail, and a file of it, its folder or whether it's read
#define MAIL_ANSWER_OF "xis" // A mail, the reply, and the subject if it goes as a mail
// Id, account, the mail before, how, whether to send it now. Then to, subject, text, file.
#define MAIL_DRAFT_ALL "xxxibssss"
#define MAIL_ATTACH "xh"    // A draft, and its open file. The service can't open the shell's own.
#define MAIL_ACCOUNT_ALL "xsbb"
#define MAIL_SIGN_IN_WITH "isssss" // Kind, address, password, IMAP server, SMTP server, user
// Id, calendar, start, end, first and last day, all day, repeat, remind. Then title, place and the zone.
#define MAIL_EVENT_ALL "xxxxiibiissss"

// Signals. Changed has nothing: look at the database again.
#define MAIL_NEWS "iixss"   // As in struct mail_event_news
#define MAIL_SIGNING_NOW "iss" // As in struct mail_sign_in
#define MAIL_PROGRESS "xii" // A mail, its file, and how much is here in percent
#define MAIL_DONE "xi"      // A mail, and its file or -1 for the text. It came or it didn't.
