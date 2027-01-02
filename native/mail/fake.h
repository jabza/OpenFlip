// Only for the simulator and the tests.
#pragma once
#include "mail.h"

void fake_mail_start(void);   // Two accounts with some mails and events
void fake_mail_empty(void);   // As on the first day
void fake_mail_arrive(const char *name, const char *subject, const char *text);
void fake_mail_trouble(enum mail_trouble trouble); // Of the next checks
const struct mail_draft *fake_mail_sent(void);     // The last one that left, or NULL
int fake_mail_checks(void);
