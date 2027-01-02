#define _GNU_SOURCE
#include "change.h"
#include "sync.h"
#include <dirent.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { OP_READ, OP_UNREAD, OP_MOVED, OP_DELETED };
enum { NOWHERE = MAIL_FOLDERS, KEEP_S = 7 * DAY_S, SEND_MOST = 24 << 20 };

// Only the last one of a kind counts.
static void note(struct store *s, int64_t mail, int kind, int64_t target)
{
    store_run(s, kind <= OP_UNREAD ? "DELETE FROM ops WHERE item=? AND kind IN (0, 1)" : "DELETE FROM ops WHERE item=? AND kind IN (2, 3)", "i", mail);
    store_run(s, "INSERT INTO ops(account, kind, item, target) SELECT account, ?2, id, ?3 FROM mails WHERE id=?1", "iii", mail, (int64_t)kind, target);
}

void change_read(struct store *s, int64_t mail, bool read)
{
    if (!store_number(s, 0, "SELECT 1 FROM mails WHERE id=? AND unread=?", "ii", mail, (int64_t)read)) return;
    store_begin(s);
    store_run(s, "UPDATE mails SET unread=? WHERE id=?", "ii", (int64_t)!read, mail);
    note(s, mail, read ? OP_READ : OP_UNREAD, 0);
    store_commit(s, true);
}

void change_move(struct store *s, int64_t mail, enum mail_folder folder)
{
    int64_t from = store_number(s, -1, "SELECT role FROM mails WHERE id=?", "i", mail);
    if (from < 0 || folder < 0 || folder >= MAIL_FOLDERS || folder == MAIL_DRAFTS || folder == MAIL_SENT) return;
    bool gone = from == MAIL_TRASH && folder == MAIL_TRASH;
    store_begin(s);
    store_run(s, "UPDATE mails SET role=? WHERE id=?", "ii", (int64_t)(gone ? NOWHERE : folder), mail);
    note(s, mail, gone ? OP_DELETED : OP_MOVED, folder);
    store_commit(s, true);
}

// --- drafts ---

void change_draft(struct store *s, const struct mail_draft *d, bool send)
{
    store_begin(s);
    // One that is on its way can't be changed any more.
    if (store_number(s, MAIL_DRAFT, "SELECT state FROM drafts WHERE id=?", "i", d->id) != MAIL_SENDING)
        store_run(s, "INSERT INTO drafts(id, account, about, how, state, recipients, subject, text, file, time) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10)"
                     " ON CONFLICT(id) DO UPDATE SET account=?2, about=?3, how=?4, state=?5, recipients=?6, subject=?7, text=?8, file=?9, time=?10", "iiiiissssi",
                  d->id, d->account, d->about, (int64_t)d->how, (int64_t)(send ? MAIL_WAITING : MAIL_DRAFT), d->to, d->subject, d->text, d->file, (int64_t)time(NULL) * 1000);
    store_commit(s, true);
}

static void draft_path(char *out, size_t size, int64_t draft)
{
    mkdir(MAIL_FOLDER "/drafts", 0700);
    snprintf(out, size, MAIL_FOLDER "/drafts/%" PRId64, draft);
}
bool change_attach(struct store *s, int64_t draft, int fd)
{
    char path[200], fresh[210];
    struct stat is;
    if (!store_number(s, 0, "SELECT 1 FROM drafts WHERE id=?", "i", draft) || fstat(fd, &is) || !S_ISREG(is.st_mode) || is.st_size > SEND_MOST) return false;
    draft_path(path, sizeof path, draft);
    snprintf(fresh, sizeof fresh, "%s.new", path);
    int out = open(fresh, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    bool good = out >= 0;
    char piece[32768];
    for (ssize_t n; good && (n = read(fd, piece, sizeof piece)) != 0;) good = n > 0 && write(out, piece, (size_t)n) == n;
    if (out >= 0) close(out);
    if (good && !rename(fresh, path)) return true;
    unlink(fresh);
    unlink(path);               // Or the file picked before would go under this one's name
    return false;
}

void change_draft_delete(struct store *s, int64_t draft)
{
    char path[200];
    store_run(s, "DELETE FROM drafts WHERE id=? AND state!=?", "ii", draft, (int64_t)MAIL_SENDING);
    draft_path(path, sizeof path, draft);
    if (!store_number(s, 0, "SELECT 1 FROM drafts WHERE id=?", "i", draft)) unlink(path);
}

// --- accounts ---

void change_account(struct store *s, const struct mail_account *a)
{
    store_run(s, "UPDATE accounts SET name=?, mail=?, calendar=? WHERE id=?", "siii", a->name, (int64_t)a->mail, (int64_t)a->calendar, a->id);
}
void change_account_remove(struct store *s, int64_t account)
{
    store_begin(s);
    store_run(s, "DELETE FROM accounts WHERE id=?", "i", account);
    store_run(s, "DELETE FROM drafts WHERE account=?", "i", account);
    store_run(s, "DELETE FROM people WHERE NOT EXISTS (SELECT 1 FROM accounts)", "");
    store_commit(s, true);
    sync_secret_save(account, NULL);
}

void change_sweep(struct store *s)
{
    int64_t old = (int64_t)time(NULL) - KEEP_S;
    store_run(s, "UPDATE files SET state=0, path='' WHERE path!='' AND (used<?1 OR used>?1+20*86400)", "i", old);
    DIR *d = opendir(MAIL_FOLDER "/files");
    for (struct dirent *e; d && (e = readdir(d));) {
        int64_t mail;
        int file;
        if (sscanf(e->d_name, "%" SCNd64 "-%d", &mail, &file) == 2 &&
            !store_number(s, 0, "SELECT 1 FROM files WHERE mail=? AND path!=''", "i", mail)) sync_remove_files(mail);
    }
    if (d) closedir(d);
    d = opendir(MAIL_FOLDER "/drafts");
    for (struct dirent *e; d && (e = readdir(d));) {
        char path[400];
        if (*e->d_name == '.' || store_number(s, 0, "SELECT 1 FROM drafts WHERE id=?", "i", (int64_t)atoll(e->d_name))) continue;
        snprintf(path, sizeof path, MAIL_FOLDER "/drafts/%s", e->d_name);
        unlink(path);
    }
    if (d) closedir(d);
}
