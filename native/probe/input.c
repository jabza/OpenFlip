/* OpenFlip evdev bring-up probe. This tool never grabs or writes an input device.
 * Stdout is line buffered. Route it to /dev/console in the initramfs if needed.
 * Key codes can reveal what was pressed. Only exercise a test sequence.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

enum { MAX_INPUTS = 32, PATH_SIZE = 64, LINE_SIZE = 192 };
static struct pollfd devices[MAX_INPUTS];
static char paths[MAX_INPUTS][PATH_SIZE];
static unsigned count;

static bool format_event(char line[LINE_SIZE], const char *path, const struct input_event *e)
{
    if (e->type != EV_KEY && e->type != EV_SW)
        return false;

    /* Beatles maps GPIO 92 (closed) and 36 (open) to separate EV_SW codes.
     * Report input values as received. The driver handles GPIO polarity.
     */
    const char *hint = "";
    if (e->type == EV_SW && e->code == SW_LID)
        hint = " switch=SW_LID";
    if (e->type == EV_SW && e->code == SW_KEYPAD_SLIDE)
        hint = " switch=SW_KEYPAD_SLIDE";

    int n = snprintf(line, LINE_SIZE, "%s %lld.%06ld %s code=%u value=%d%s",
                     path, (long long)e->input_event_sec, (long)e->input_event_usec,
                     e->type == EV_KEY ? "EV_KEY" : "EV_SW",
                     (unsigned)e->code, (int)e->value, hint);
    return n > 0 && n < LINE_SIZE;
}

static int self_test(void)
{
    const struct {
        unsigned short type, code;
        int value;
        const char *expected;
    } tests[] = {
        {EV_KEY, KEY_ENTER, 1, "test 17.000042 EV_KEY code=28 value=1"},
        {EV_KEY, KEY_ENTER, 2, "test 17.000042 EV_KEY code=28 value=2"},
        {EV_KEY, KEY_ENTER, 0, "test 17.000042 EV_KEY code=28 value=0"},
        {EV_SW, SW_LID, 1, "test 17.000042 EV_SW code=0 value=1 switch=SW_LID"},
        {EV_SW, SW_KEYPAD_SLIDE, 1,
            "test 17.000042 EV_SW code=10 value=1 switch=SW_KEYPAD_SLIDE"},
        {EV_SW, SW_LID, 0, "test 17.000042 EV_SW code=0 value=0 switch=SW_LID"},
        {EV_SYN, SYN_REPORT, 0, NULL},
        {EV_MSC, MSC_SCAN, 42, NULL},
        {EV_ABS, ABS_X, 17, NULL}
    };
    for (unsigned i = 0; i < sizeof tests / sizeof tests[0]; i++) {
        struct input_event e = { .type = tests[i].type, .code = tests[i].code,
                                 .value = tests[i].value };
        e.input_event_sec = 17;
        e.input_event_usec = 42;
        char line[LINE_SIZE];
        bool show = format_event(line, "test", &e);
        if (show != (tests[i].expected != NULL) || (show && strcmp(line, tests[i].expected))) {
            fprintf(stderr, "event test %u failed\n", i);
            return 1;
        }
        if (show)
            puts(line);
    }
    puts("OPENFLIP_INPUT_OK");
    return 0;
}

static void discover(void)
{
    DIR *dir = opendir("/dev/input");
    if (!dir) {
        if (errno != ENOENT)
            perror("/dev/input");
        return;
    }
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        const char *name = entry->d_name;
        if (strncmp(name, "event", 5) || !name[5] || strspn(name+5, "0123456789") != strlen(name+5))
            continue;
        char path[PATH_SIZE];
        if (snprintf(path, sizeof path, "/dev/input/%s", name) >= (int)sizeof path)
            continue;
        unsigned i = 0;
        while (i < count && strcmp(paths[i], path))
            ++i;
        if (i != count)
            continue;
        if (count == MAX_INPUTS) {
            fputs("Input device limit reached\n", stderr);
            break;
        }
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) {
            perror(path);
            continue;
        }
        unsigned long types = 0;
        if (ioctl(fd, EVIOCGBIT(0, sizeof types), &types) < 0) {
            perror(path);
            close(fd);
            continue;
        }
        bool keys = (types & (1UL << EV_KEY)) != 0;
        bool switches = (types & (1UL << EV_SW)) != 0;
        printf("%s EV_KEY=%d EV_SW=%d\n", path, keys, switches);
        strcpy(paths[count], path);
        devices[count++] = (struct pollfd){ .fd = fd, .events = POLLIN };
    }
    closedir(dir);
}

static bool report(unsigned index)
{
    if (devices[index].revents & (POLLERR | POLLHUP | POLLNVAL))
        return false;
    if (!(devices[index].revents & POLLIN))
        return true;
    struct input_event batch[16];
    ssize_t n = read(devices[index].fd, batch, sizeof batch);
    if (n < 0 && (errno == EINTR || errno == EAGAIN))
        return true;
    if (n <= 0 || n % sizeof batch[0])
        return false;
    for (size_t i = 0; i < (size_t)n / sizeof batch[0]; ++i) {
        char line[LINE_SIZE];
        if (batch[i].type == EV_SYN && batch[i].code == SYN_DROPPED)
            fprintf(stderr, "%s event queue overflow\n", paths[index]);
        if (format_event(line, paths[index], &batch[i]))
            puts(line);
    }
    return true;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc == 2 && !strcmp(argv[1], "--self-test"))
        return self_test();
    bool list = argc == 2 && !strcmp(argv[1], "--list");
    if (argc != 1 && !list) {
        fprintf(stderr, "Usage: %s [--list | --self-test]\n", argv[0]);
        return 2;
    }
    discover();
    if (!count)
        puts("No evdev inputs found");
    if (list)
        return count ? 0 : 1;
    puts("Monitoring raw input events. Use test keys only.");
    struct timespec now;
    time_t next_scan = 0;
    for (;;) {
        if (poll(devices, count, 2000) < 0) {
            if (errno == EINTR)
                continue;
            perror("poll");
            return 1;
        }
        for (unsigned i = count; i-- > 0;) {
            if (!report(i)) {
                printf("%s disconnected\n", paths[i]);
                close(devices[i].fd);
                devices[i] = devices[--count];
                if (i != count)
                    strcpy(paths[i], paths[count]);
            }
        }
        if (clock_gettime(CLOCK_MONOTONIC, &now) == 0 && now.tv_sec >= next_scan) {
            discover();
            next_scan = now.tv_sec + 2;
        }
    }
}
