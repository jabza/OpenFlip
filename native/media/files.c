// The phone's own files, and those on the memory card. A card can
// be slow or full, so one thread does all of this, one job after the other, and
// ends when there is none left.
#define _GNU_SOURCE
#include "media.h"
#include "../text.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include "files.h"

enum { JOBS = 4, FILES_MOST = 4000, ENTRIES_MOST = 20000, DEEP_MOST = 5, NAME_MOST = 120, SPARE_MB = 32 };
enum { FOLDERS = 4 };
static const char *const folders[FOLDERS] = { "Documents", "Pictures", "Videos", "Music" }, opened[] = ".opened";
static const char *folder_of(const char *name)
{
    enum media_kind kind = media_kind(name, NULL);
    return folders[kind == MEDIA_PICTURE ? 1 : kind == MEDIA_FILM ? 2 : kind == MEDIA_SOUND ? 3 : 0];
}

struct listing {
    enum media_kind kind;
    int count, room;
    struct media_file *files;
};
static struct job { enum { LIST, KEEP, DELETE, CLEAN, ADOPT } what; enum media_kind kind; int until, in, out; char path[MEDIA_PATH]; } jobs[JOBS];
static int waiting;                       // The first one is being done
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct listing *ready;             // From the thread, until the shell takes it
static enum media_kept kept;
static enum media_state adopted = MEDIA_UNREADABLE;
static char adopting[MEDIA_PATH];
static int event = -1;
static struct listing *shown;             // Only the shell's
static enum media_kind listed;
static int places, cleaned;               // How many files came out of archives, and went again

const char *media_home(void)
{
    static char home[256];
    const char *state = getenv("STATE_DIRECTORY");
    if (!*home) snprintf(home, sizeof home, "%s", state ? state : "/nowhere");
    return home;
}

const char *media_card(void)
{
#ifdef OPENFLIP_PC
    const char *card = getenv("OPENFLIP_CARD");
    if (card) return card;
#endif
    return "/media/card";
}

static bool inside(const char *path, const char *folder)
{
    size_t n = strlen(folder);
    return !strncmp(path, folder, n) && path[n] == '/' && !strstr(path, "/../");
}

bool media_ours(const char *path)
{
    char own[300];
    for (int i = 0; i < FOLDERS; ++i) {
        snprintf(own, sizeof own, "%s/%s", media_home(), folders[i]);
        if (inside(path, own)) return true;
    }
    return inside(path, media_card());
}

// --- the thread ---

static void drop(struct listing *l)
{
    for (int i = 0; l && i < l->count; ++i) free((char *)l->files[i].path);
    if (l) free(l->files);
    free(l);
}

static void add(struct listing *l, const char *path, const struct stat *info)
{
    if (l->count == l->room) {
        int room = l->room ? l->room * 2 : 64;
        struct media_file *more = realloc(l->files, (size_t)room * sizeof *more);
        if (!more) return;
        l->files = more;
        l->room = room;
    }
    char *copy = strdup(path);
    if (!copy) return;
    l->files[l->count++] = (struct media_file){ .path = copy, .name = strrchr(copy, '/') + 1, .kind = media_kind(copy, NULL), .size = info->st_size,
        .when = (int64_t)info->st_mtim.tv_sec * 1000 + info->st_mtim.tv_nsec / 1000000 };
}

// What a phone or a PC puts on a card for itself
static bool skipped(const char *name)
{
    return *name == '.' || !strcasecmp(name, "Android") || !strcasecmp(name, "LOST.DIR") || !strcasecmp(name, "System Volume Information");
}

static void look(struct listing *l, char *path, int deep, int *entries)
{
    DIR *dir = opendir(path);
    size_t at = strlen(path);
    for (struct dirent *e; dir && l->count < FILES_MOST && *entries < ENTRIES_MOST && (e = readdir(dir)); ++*entries) {
        struct stat info;
        if (skipped(e->d_name) || at + strlen(e->d_name) + 2 > MEDIA_PATH) continue;
        // FAT and ext4 both tell what a name is without looking at the file.
        bool fits = l->kind == MEDIA_ALL || media_kind(e->d_name, NULL) == l->kind;
        if (e->d_type == DT_REG && !fits) continue;
        if (fstatat(dirfd(dir), e->d_name, &info, AT_SYMLINK_NOFOLLOW)) continue;
        sprintf(path + at, "/%s", e->d_name);
        if (S_ISDIR(info.st_mode) && deep < DEEP_MOST) look(l, path, deep + 1, entries);
        else if (S_ISREG(info.st_mode) && fits && info.st_size) add(l, path, &info);
        path[at] = 0;
    }
    if (dir) closedir(dir);
}

static int newest(const void *a, const void *b)
{
    const struct media_file *x = a, *y = b;
    return x->when != y->when ? (x->when < y->when ? 1 : -1) : strcmp(x->path, y->path);
}

static struct listing *list(enum media_kind kind)
{
    struct listing *l = calloc(1, sizeof *l);
    char path[MEDIA_PATH];
    int entries = 0;
    if (!l) return NULL;
    l->kind = kind;
    for (int i = 0; i < FOLDERS; ++i) {
        snprintf(path, sizeof path, "%s/%s", media_home(), folders[i]);
        look(l, path, 0, &entries);
    }
    snprintf(path, sizeof path, "%s", media_card());
    look(l, path, 0, &entries);
    if (l->count) qsort(l->files, (size_t)l->count, sizeof *l->files, newest);
    return l;
}

// "photo.jpg", then "photo 2.jpg". The ending stays when a long name is cut.
static void free_name(char *out, size_t size, const char *name, int number)
{
    char stem[NAME_MOST], ending[16] = "", count[16] = "";
    const char *dot = strrchr(name, '.');
    while (*name == '.') ++name;
    if (dot > name && strlen(dot) < sizeof ending) strcpy(ending, dot);
    size_t n = strlen(name) - strlen(ending);
    text_copy(stem, n + 1 < sizeof stem ? n + 1 : sizeof stem, name);
    if (number > 1) snprintf(count, sizeof count, " %d", number);
    snprintf(out, size, "%s%s%s", *stem ? stem : "file", count, ending);
}

// All that `in` has now. False with errno if that didn't work.
static bool pour(int in, int out, int64_t size)
{
    char buffer[65536];
    for (ssize_t n; size > 0;) {
        if ((n = read(in, buffer, size < (int64_t)sizeof buffer ? (size_t)size : sizeof buffer)) < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (!n) errno = EIO;                  // It got shorter
        if (!n) return false;
        size -= n;
        for (ssize_t done = 0, w; done < n; done += w)
            if ((w = write(out, buffer + done, (size_t)(n - done))) < 0) {
                if (errno != EINTR) return false;
                w = 0;
            }
    }
    return true;
}

static enum media_kept copy(const char *path)
{
    static const char part[] = ".part";
    char name[NAME_MOST + 32];
    const char *folder = folder_of(path);
    struct stat info;
    struct statvfs disk;
    int home = open(media_home(), O_RDONLY | O_DIRECTORY | O_CLOEXEC), to = -1, out = -1;
    int in = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    enum media_kept how = MEDIA_NOT_KEPT;
    if (home >= 0 && in >= 0 && !fstat(in, &info) && S_ISREG(info.st_mode) && (!mkdirat(home, folder, 0700) || errno == EEXIST))
        to = openat(home, folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    // Messages and settings need some room too.
    if (to >= 0 && !fstatvfs(to, &disk) && (int64_t)disk.f_bavail * (int64_t)disk.f_frsize < info.st_size + ((int64_t)SPARE_MB << 20))
        how = MEDIA_NO_ROOM;
    else if (to >= 0) out = openat(to, part, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    bool whole = out >= 0 && pour(in, out, info.st_size);
    if (out >= 0 && !whole && errno == ENOSPC) how = MEDIA_NO_ROOM;
    if (out >= 0) whole &= !fsync(out);
    if (out >= 0) whole &= !close(out);
    // A link never takes the place of another file.
    for (int i = 1; whole && how == MEDIA_NOT_KEPT && i < 1000; ++i) {
        free_name(name, sizeof name, strrchr(path, '/') + 1, i);
        if (!linkat(to, part, to, name, 0)) how = MEDIA_KEPT;
        else if (errno != EEXIST) break;
    }
    if (out >= 0) unlinkat(to, part, 0);
    if (to >= 0) fsync(to), close(to);
    if (home >= 0) close(home);
    if (in >= 0) close(in);
    return how;
}

// It may be another program's, so nobody else can change this one while it's read.
static enum media_state adopt(int in, int out)
{
    struct stat info;
    bool whole = !fstat(in, &info) && S_ISREG(info.st_mode) && !lseek(in, 0, SEEK_SET) && pour(in, out, info.st_size);
    enum media_state how = whole ? MEDIA_SHOWN : errno == ENOSPC ? MEDIA_LARGE : MEDIA_UNREADABLE;
    close(in);
    return close(out) ? MEDIA_UNREADABLE : how;
}

// Each file from an archive or from the browser is alone in a folder with a number.
static void clean(int until)
{
    int at = open(media_home(), O_RDONLY | O_DIRECTORY | O_CLOEXEC), in = at < 0 ? -1 : openat(at, opened, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    DIR *all = in < 0 ? NULL : fdopendir(in);
    for (struct dirent *e; all && (e = readdir(all));) {
        if (*e->d_name == '.' || (until && atoi(e->d_name) > until)) continue;
        int one = openat(in, e->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        DIR *files = one < 0 ? NULL : fdopendir(one);
        for (struct dirent *f; files && (f = readdir(files));) if (strcmp(f->d_name, ".") && strcmp(f->d_name, "..")) unlinkat(one, f->d_name, 0);
        if (files) closedir(files);
        else if (one >= 0) close(one);
        unlinkat(in, e->d_name, AT_REMOVEDIR);
    }
    if (all) closedir(all);
    if (at >= 0) close(at);
}

static void *work(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&lock);
    while (waiting) {
        struct job job = jobs[0];
        pthread_mutex_unlock(&lock);
        struct listing *fresh = job.what == LIST ? list(job.kind) : NULL;
        enum media_kept how = job.what == KEEP ? copy(job.path) : MEDIA_IDLE;
        if (job.what == DELETE) unlink(job.path);
        if (job.what == CLEAN) clean(job.until);
        enum media_state taken = job.what == ADOPT ? adopt(job.in, job.out) : MEDIA_WAITING;
        pthread_mutex_lock(&lock);
        if (fresh) {
            drop(ready);
            ready = fresh;
        }
        if (job.what == KEEP) kept = how;
        if (job.what == ADOPT) adopted = taken;
        memmove(jobs, jobs + 1, sizeof jobs - sizeof *jobs);
        --waiting;
        eventfd_write(event, 1);
    }
    pthread_mutex_unlock(&lock);
    return NULL;
}

// --- the shell's side ---

static bool give(const struct job *job)
{
    pthread_t thread;
    pthread_attr_t how;
    if (event < 0) event = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (event < 0) return false;
    pthread_mutex_lock(&lock);
    bool first = !waiting, fits = waiting < JOBS;
    if (fits) jobs[waiting++] = *job;
    pthread_mutex_unlock(&lock);
    if (!fits || !first) return fits;
    pthread_attr_init(&how);
    pthread_attr_setdetachstate(&how, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&how, 256 * 1024);
    bool runs = !pthread_create(&thread, &how, work, NULL);
    pthread_attr_destroy(&how);
    if (!runs) waiting = 0;
    return runs;
}

static bool pending(int what)
{
    bool found = false;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < waiting; ++i) found |= (int)jobs[i].what == what;
    pthread_mutex_unlock(&lock);
    return found;
}

void media_list(enum media_kind kind)
{
    if (shown && shown->kind != kind) {
        drop(shown);
        shown = NULL;
    }
    listed = kind;
    if (kind != MEDIA_NONE) give(&(struct job){ .what = LIST, .kind = kind });
}
enum media_kind media_listed(void) { return listed; }
bool media_listing(void) { return pending(LIST); }
int media_count(void) { return shown ? shown->count : 0; }
const struct media_file *media_file(int i) { return i >= 0 && i < media_count() ? &shown->files[i] : NULL; }

void media_delete(const char *path)
{
    struct job job = { .what = DELETE };
    if (!media_ours(path) || strlen(path) >= sizeof job.path) return;
    strcpy(job.path, path);
    if (!give(&job)) return;
    for (int i = 0; i < media_count(); ++i) {
        if (strcmp(shown->files[i].path, job.path)) continue;
        free((char *)shown->files[i].path);
        memmove(shown->files + i, shown->files + i + 1, (size_t)(--shown->count - i) * sizeof *shown->files);
        break;
    }
}

bool media_keep(const char *path)
{
    struct job job = { .what = KEEP };
    if (*path != '/' || strlen(path) >= sizeof job.path || pending(KEEP)) return false;
    strcpy(job.path, path);
    kept = MEDIA_KEEPING;
    if (give(&job)) return true;
    kept = MEDIA_NOT_KEPT;
    return false;
}

enum media_kept media_kept(void)
{
    pthread_mutex_lock(&lock);
    enum media_kept how = kept;
    pthread_mutex_unlock(&lock);
    return how;
}

int media_place(const char *name, char *path, size_t size, int64_t *room)
{
    char folder[300], own[NAME_MOST + 32];
    struct statvfs disk;
    if (!places) clean(0);                // What an earlier start left
    snprintf(folder, sizeof folder, "%s/%s", media_home(), opened);
    mkdir(folder, 0700);
    *room = statvfs(folder, &disk) ? 0 : (int64_t)disk.f_bavail * (int64_t)disk.f_frsize - ((int64_t)SPARE_MB << 20);
    const char *slash = strrchr(name, '/');
    free_name(own, sizeof own, slash ? slash + 1 : name, 1);
    int n = snprintf(path, size, "%s/%d", folder, ++places);
    if (*room <= 0 || n + (int)strlen(own) + 2 > (int)size || mkdir(path, 0700)) return -1;
    snprintf(path + n, size - (size_t)n, "/%s", own);
    return open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
}

void media_adopt(int file, const char *name)
{
    struct job job = { .what = ADOPT };
    struct stat info;
    int64_t room;
    if (pending(ADOPT)) return;
    job.out = media_place(name, job.path, sizeof job.path, &room);
    job.in = job.out < 0 ? -1 : fcntl(file, F_DUPFD_CLOEXEC, 0);
    bool fits = job.in >= 0 && !fstat(job.in, &info) && info.st_size <= room;
    adopted = MEDIA_WAITING;
    snprintf(adopting, sizeof adopting, "%s", job.path);
    if (fits && give(&job)) return;
    adopted = job.in >= 0 || (job.out < 0 && room <= 0) ? MEDIA_LARGE : MEDIA_UNREADABLE;
    if (job.out >= 0) close(job.out);
    if (job.in >= 0) close(job.in);
}

enum media_state media_adopted(const char **path)
{
    pthread_mutex_lock(&lock);
    enum media_state state = adopted;
    pthread_mutex_unlock(&lock);
    *path = adopting;
    return state;
}

void media_untake(void)
{
    // Keeping one comes first, if that is still going on.
    if (cleaned != places && give(&(struct job){ .what = CLEAN, .until = places })) cleaned = places;
}

bool media_files_update(void)
{
    eventfd_t count;
    if (event < 0 || eventfd_read(event, &count)) return false;
    pthread_mutex_lock(&lock);
    if (ready && ready->kind != listed) drop(ready); // Another one comes
    else if (ready) {
        drop(shown);
        shown = ready;
    }
    ready = NULL;
    pthread_mutex_unlock(&lock);
    return true;
}

int media_files_fd(void) { return event; }
