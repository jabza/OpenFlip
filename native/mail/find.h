// The mail servers of a provider by its name, from itself or from the list that
// Thunderbird keeps. Only the part behind the @ is told to anybody.
#pragma once
#include "mail.h"
#include "web.h"
enum mail_trouble find_servers(struct web *w, const char *address, struct mail_servers *out); // MAIL_REFUSED if nobody knows
