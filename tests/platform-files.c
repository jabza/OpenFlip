// The shell's small files on the phone: writers killed at any moment, a flash that
// fails at each step, and folders that can't be written to. And its clock.
// Usage: platform-files EMPTY_DIRECTORY
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/timex.h>
#include <time.h>
#include <unistd.h>

// Each step is noted and can be made to fail. The clock only pretends.
static char steps[32];
static int count, broken;
static int step(char name)
{
    if (count < (int)sizeof steps - 1) steps[count] = name;
    if (++count != broken) return 0;
    errno = EIO;
    return -1;
}
static ssize_t try_write(int fd, const void *data, size_t size)
{
    return step('w') ? -1 : write(fd, data, size > 700 ? 700 : size); // Never all of it at once
}
static int try_sync(int fd)
{
    struct stat info;
    return fstat(fd, &info) || step(S_ISDIR(info.st_mode) ? 'd' : 's') ? -1 : fsync(fd);
}
static int try_close(int fd) { int r = step('c'); close(fd); return r; }
static int try_rename(int from, const char *old, int to, const char *new)
{
    return step('r') ? -1 : renameat(from, old, to, new);
}
static int64_t wall, set_to;
static int sync_status = STA_UNSYNC;
static int try_gettime(clockid_t id, struct timespec *t)
{
    if (id != CLOCK_REALTIME) return clock_gettime(id, t);
    *t = (struct timespec){.tv_sec = wall / 1000, .tv_nsec = wall % 1000 * 1000000};
    return 0;
}
static int try_settime(clockid_t id, const struct timespec *t)
{
    if (id != CLOCK_REALTIME || step('t')) return -1;
    wall = set_to = (int64_t)t->tv_sec * 1000 + t->tv_nsec / 1000000;
    return 0;
}
static int try_adjtimex(struct timex *t)
{
    if (t->modes) return -1;
    t->status = sync_status;
    return sync_status & STA_UNSYNC ? TIME_ERROR : TIME_OK;
}
static ssize_t try_random(void *out, size_t size, unsigned flags)
{
    if (step('g')) { errno = EINTR; return -1; }
    return getrandom(out, size > 5 ? 5 : size, flags);
}
#define write try_write
#define fsync try_sync
#define close try_close
#define renameat try_rename
#define clock_gettime try_gettime
#define clock_settime try_settime
#define adjtimex try_adjtimex
#define getrandom try_random
#define CARD "card"
#include "../native/platform.c"
#undef write
#undef close
#undef clock_gettime

#include <assert.h>
#include <dirent.h>
#include <signal.h>
#include <string.h>
#include <sys/wait.h>

enum { SIZE = 3000 };
static void fail_at(int n) { count = 0; broken = n; memset(steps, 0, sizeof steps); }

// A file made of one number all the way through, so that a mixture shows.
static bool save(int number)
{
    int data[SIZE / 4];
    for (int i = 0; i < SIZE / 4; ++i) data[i] = number;
    return store_save("numbers", data, number % 2 ? SIZE : SIZE / 2);
}
static int load(void)
{
    int data[SIZE / 4], size = store_load("numbers", data, sizeof data);
    if (size < 0) return -1;
    assert(size == (data[0] % 2 ? SIZE : SIZE / 2));
    for (int i = 1; i < size / 4; ++i) assert(data[i] == data[0]);
    return data[0];
}

static int files_there(void)
{
    DIR *dir = opendir(".");
    int n = 0;
    for (struct dirent *e; (e = readdir(dir)); ) n += strcmp(e->d_name, ".") && strcmp(e->d_name, "..");
    closedir(dir);
    return n;
}

static void saving(void)
{
    char text[8];
    struct stat info;
    assert(load() == -1 && save(1) && load() == 1 && save(2) && load() == 2);
    assert(!stat("numbers", &info) && (info.st_mode & 0777) == 0600 && files_there() == 1);
    // On the flash before it takes the old one's place, and the new name as well.
    fail_at(0);
    assert(save(3) && !strcmp(steps, "wwwwwscrd"));
    for (int i = 1; i <= 8; ++i) {
        fail_at(i);
        assert(!save(5) && load() == 3 && files_there() == 1);
    }
    fail_at(9); // It's there, but nobody knows if it stays.
    assert(!save(5) && load() == 5);
    fail_at(0);
    // Odd names, odd sizes, and a file that isn't one
    const char *const names[] = {"", ".", "..", ".numbers", "a/b", "/etc/passwd", "a name that is far too long"};
    for (int i = 0; i < 7; ++i) assert(!store_save(names[i], "x", 1) && store_load(names[i], text, 8) == -1);
    assert(store_load("numbers", text, 8) == -1 && store_save("empty", "", 0) && store_load("empty", text, 8) == 0);
    assert(!mkdir("folder", 0700) && store_load("folder", text, 8) == -1 && !store_save("folder", "x", 1));
    assert(!rmdir("folder") && files_there() == 2);
}

// Each number was reported as saved before the writer died, so it or a later one is there.
static void killed(void)
{
    int kept = 0;
    srand(1);
    for (int round = 0; round < 60; ++round) {
        int out[2], saved = load();
        assert(!pipe(out));
        pid_t child = fork();
        if (!child)
            for (int n = saved + 1;; ++n)
                if (!save(n) || write(out[1], &n, sizeof n) != sizeof n) _exit(1);
        close(out[1]);
        nanosleep(&(struct timespec){.tv_nsec = 1000000 + rand() % 15000000}, NULL);
        assert(!kill(child, SIGKILL) && waitpid(child, NULL, 0) == child);
        for (int n; read(out[0], &n, sizeof n) == sizeof n; ++kept) saved = n;
        close(out[0]);
        int found = load();
        assert(found == saved || found == saved + 1);
    }
    assert(kept > 60 && save(7) && files_there() == 2);
    printf("%d saves survived 60 kills\n", kept);
}

// In a process of its own, since the folder is opened once. Root may write anywhere,
// so it's another user there.
static void elsewhere(const char *folder, mode_t mode, int before, int number)
{
    pid_t child = fork();
    if (!child) {
        if (folder) setenv("STATE_DIRECTORY", folder, 1);
        else unsetenv("STATE_DIRECTORY");
        assert(!chmod(".", mode));
        assert(getuid() || (!setresgid(65534, 65534, 65534) && !setresuid(65534, 65534, 65534)));
        assert(load() == before && save(number) && load() == number && save(number) && load() == number);
        _exit(0);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && !status);
}

static void unwritable(void)
{
    assert(getuid() || !chown(".", 65534, 65534));
    elsewhere(NULL, 0700, -1, 11); // Not started by systemd
    elsewhere("/nowhere", 0700, -1, 12);
    assert(!files_there());
    elsewhere(".", 0700, -1, 13);
    elsewhere(".", 0500, 13, 14); // What is there can be read. The rest stays in memory.
    elsewhere(".", 0700, 13, 15);
    assert(!unlink("numbers") && !chown(".", getuid(), getgid()));
}

static void put(const char *name, const char *text)
{
    FILE *file = fopen(name, "w");
    assert(file && fputs(text, file) >= 0 && !fclose(file));
}

static void memory_card(void)
{
    char names[3][CARD_NAME], text[16];
    assert(!card_find(".conf", names, 3) && card_load("b.conf", text, 16) == -1); // No card
    assert(!mkdir("card", 0700) && !mkdir("card/folder.conf", 0700) && !symlink("../numbers", "card/link.conf"));
    put("card/b.conf", "0123456789abcde");
    put("card/A.CONF", "");
    put("card/.conf", "");
    put("card/.b.conf", "");
    put("card/b.conf.txt", "");
    char most[8][CARD_NAME];
    assert(card_find(".conf", most, 8) == 4 && !strcmp(most[0], "A.CONF") && !strcmp(most[1], "b.conf"));
    assert(card_find(".conf", names, 3) == 3);
    assert(card_load("b.conf", text, 16) == 15 && !strcmp(text, "0123456789abcde") && card_load("b.conf", text, 15) == -1);
    assert(card_load("A.CONF", text, 16) == 0 && !*text);
    assert(card_load("folder.conf", text, 16) == -1 && card_load("link.conf", text, 16) == -1);
    assert(card_load("../numbers", text, 16) == -1 && card_load("none.conf", text, 16) == -1);
}

static void clocks(void)
{
    const int64_t noon = 1798804800000;
    wall = 86400000;
    assert(!wall_clock(read_clock(CLOCK_MONOTONIC)) && clock_state() == CLOCK_UNSET);
    clock_show(1000, noon); // For the screens alone
    assert(wall_clock(61000) == noon + 60000 && clock_state() == CLOCK_UNSET && !set_to);
    clock_show(0, 0);
    assert(!wall_clock(0));
    clock_show(1000, noon);
    fail_at(1);
    assert(!clock_set(noon + 3600123) && wall_clock(1000) == noon); // Not allowed
    assert(clock_set(noon + 3600123) && set_to == noon + 3600123 && clock_state() == CLOCK_SET);
    int64_t off = wall_clock(read_clock(CLOCK_MONOTONIC)) - set_to;
    assert(off >= -5 && off <= 5);
    sync_status = 0;
    assert(clock_state() == CLOCK_EXACT);
}

static void chance(void)
{
    unsigned char a[64] = {0}, b[64] = {0};
    fail_at(3); // Interrupted
    random_bytes(a, 63);
    random_bytes(b, 63);
    assert(memcmp(a, b, 63) && !a[63] && !b[63]);
    for (int i = 0; i < 56; i += 8) assert(memcmp(a + i, "\0\0\0\0\0\0\0", 8));
}

int main(int argc, char **argv)
{
    assert(argc == 2 && !chdir(argv[1]));
    unwritable(); // First, before this process opens the folder
    setenv("STATE_DIRECTORY", ".", 1);
    saving();
    killed();
    memory_card();
    clocks();
    chance();
    puts("OPENFLIP_PLATFORM_FILES_OK");
    return 0;
}
