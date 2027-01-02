// What the owner does. It's here at once, and on the server as soon as it can be.
#pragma once
#include "store.h"

void change_read(struct store *s, int64_t mail, bool read);
void change_move(struct store *s, int64_t mail, enum mail_folder folder);
void change_draft(struct store *s, const struct mail_draft *draft, bool send);
bool change_attach(struct store *s, int64_t draft, int fd);
void change_draft_delete(struct store *s, int64_t draft);
void change_account(struct store *s, const struct mail_account *account);
void change_account_remove(struct store *s, int64_t account);
// Files that nothing needs any more, or that nobody looked at for a week.
void change_sweep(struct store *s);
