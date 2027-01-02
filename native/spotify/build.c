// Spotify's player. Its terms don't allow anybody else to hand it on, so the phone
// takes it from Spotify itself. Every build ends 90 days after it was made.
#define _GNU_SOURCE
#include "service.h"
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define ARCHIVE SPOTIFY_FOLDER "/player.tar.gz"
#define FRESH SPOTIFY_FOLDER "/player.new"
#define PLACE SPOTIFY_FOLDER "/player"
#define MADE "/made"        // When it was, in the folder of the player
enum { DAY = 86400, AGED_DAYS = 60, ROOM = 100 << 20, MOST = 64 << 20 };

static struct {
    int percent, file, says;
    bool busy;
    char said[128];
    void (*done)(enum spotify_trouble);
} b = { .percent = -1 };

static int64_t made(const char *folder)
{
    char path[128], text[24] = {0};
    snprintf(path, sizeof path, "%s" MADE, folder);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    (void)!read(fd, text, sizeof text - 1);
    close(fd);
    return atoll(text);
}
bool build_here(void) { return made(PLACE) && !access(BUILD_PROGRAM, X_OK); }
// Not twice a day, if Spotify has nothing newer.
bool build_aged(void)
{
    struct stat is;
    time_t now = time(NULL);
    return (now - made(PLACE)) / DAY >= AGED_DAYS && !stat(PLACE MADE, &is) && (now - is.st_mtime) / DAY;
}
bool build_busy(void) { return b.busy; }
int build_percent(void) { return b.percent; }

static void clear(const char *folder)
{
    static const char *const files[] = { "/soloist", "/THIRD_PARTY_LICENSES.txt", MADE };
    char path[128];
    for (size_t i = 0; i < sizeof files / sizeof *files; ++i) {
        snprintf(path, sizeof path, "%s%s", folder, files[i]);
        unlink(path);
    }
    rmdir(folder);
}

void build_forget(void) { clear(PLACE); }

static void end(enum spotify_trouble trouble)
{
    unlink(ARCHIVE);
    clear(FRESH);
    if (b.says > 0) close(b.says);
    b.says = 0;
    b.busy = false;
    b.percent = -1;
    b.done(trouble);
    changed();
}

// What it prints goes to b.says, if told.
static bool run(const char *const *args, sd_event_child_handler_t then, bool listen)
{
    int out[2] = { -1, -1 };
    if (listen && pipe2(out, O_CLOEXEC)) return false;
    pid_t child = fork();
    if (!child) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        if (listen) dup2(out[1], 1);
        execv(args[0], (char *const *)args);
        _exit(127);
    }
    if (listen) close(out[1]), b.says = out[0];
    return child > 0 && sd_event_add_child(loop, NULL, child, WEXITED, then, NULL) >= 0;
}
static bool well(const siginfo_t *end) { return end->si_code == CLD_EXITED && !end->si_status; }

// It runs on this phone, and says how old it is.
static int checked(sd_event_source *source, const siginfo_t *how, void *ctx)
{
    (void)source, (void)ctx;
    ssize_t n = b.says > 0 ? read(b.says, b.said, sizeof b.said - 1) : 0;
    b.said[n > 0 ? n : 0] = 0;
    const char *at = strstr(b.said, " build ");
    long long stamp = at ? atoll(at + 7) : 0;
    char text[24];
    snprintf(text, sizeof text, "%lld\n", stamp);
    if (!well(how) || stamp < 1700000000) return end(SPOTIFY_SILENT), 0;
    if (!keep_file("player.new" MADE, text, strlen(text))) return end(SPOTIFY_FULL), 0;
    clear(PLACE);
    return end(rename(FRESH, PLACE) ? SPOTIFY_FULL : SPOTIFY_FINE), 0;
}
static int unpacked(sd_event_source *source, const siginfo_t *how, void *ctx)
{
    (void)source, (void)ctx;
    static const char *const ask[] = { FRESH "/soloist", "--version", NULL };
    unlink(ARCHIVE);
    if (!well(how)) end(SPOTIFY_FULL);
    else if (!run(ask, checked, true)) end(SPOTIFY_SILENT);
    return 0;
}
static void progress(int percent) { b.percent = percent; changed(); }
static void fetched(int status, const char *body, int wait, void *ctx)
{
    (void)body, (void)wait, (void)ctx;
    // The phone's tar is BusyBox's, which doesn't know about gzip.
    static const char *const unpack[] = { "/bin/sh", "-c", "gzip -dc \"$1\" | tar -xf - -C \"$2\" soloist THIRD_PARTY_LICENSES.txt", "sh", ARCHIVE, FRESH, NULL };
    bool good = !close(b.file);
    if (status != 200) end(status ? SPOTIFY_REFUSED : SPOTIFY_OFFLINE);
    else if (!good || mkdir(FRESH, 0700) || !run(unpack, unpacked, false)) end(SPOTIFY_FULL);
}

static int no_room(sd_event_source *source, uint64_t at, void *ctx)
{
    (void)source, (void)at, (void)ctx;
    end(SPOTIFY_FULL);
    return 0;
}
void build_fetch(void (*done)(enum spotify_trouble))
{
    static sd_event_source *soon;
    if (b.busy) return;
    b.busy = true;
    b.percent = 0;
    b.done = done;
    changed();
    clear(FRESH);
    struct statvfs disk;
    bool room = !statvfs(SPOTIFY_FOLDER, &disk) && (uint64_t)disk.f_bavail * disk.f_frsize > ROOM;
    if (!room || (b.file = open(ARCHIVE, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600)) < 0) {
        timer(&soon, 0, no_room);
        return;
    }
    net_send(&(struct net_ask){ .url = SPOTIFY_PLAYER, .file = b.file, .most = MOST, .progress = progress }, fetched, NULL);
}
