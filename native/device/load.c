/* What the location service gets from the internet: the forecast of the
 * satellites, and the places of routers and masts. */
#define _GNU_SOURCE
#include "internal.h"
#include "location.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

struct load {
    struct device *d;
    struct load **self;
    pid_t pid;
    int fd;
    sd_event_source *source;
    char *data;
    size_t size, max;
    load_done *done;
};

static void end(struct load *l, bool good)
{
    int status = 1;
    sd_event_source_disable_unref(l->source);
    close(l->fd);
    if (!good) kill(l->pid, SIGKILL);
    waitpid(l->pid, &status, 0);
    *l->self = NULL;
    l->data[good && !status ? l->size : 0] = 0;
    if (l->done) l->done(l->d, l->data, good && !status ? l->size : 0);
    free(l->data);
    free(l);
}

void load_cancel(struct load **self)
{
    if (!*self) return;
    (*self)->done = NULL;
    end(*self, false);
}

static int more(sd_event_source *s, int fd, uint32_t events, void *data)
{
    (void)s; (void)events;
    struct load *l = data;
    ssize_t n = read(fd, l->data + l->size, l->max - l->size + 1);
    if (n < 0) return 0;
    l->size += (size_t)n;
    if (!n || l->size > l->max) end(l, !n);
    return 0;
}

static void child(const char *url, int in, int out)
{
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    dup2(out, 1);
    /* What is sent goes through a file without a name: others see a program's words. */
    if (in >= 0) {
        dup2(in, 0);
        execlp("curl", "curl", "-qsfg", "--proto", "=https", "--max-time", "10", "--max-filesize", "204800",
               "-A", "OpenFlip/1.0", "-H", "Content-Type: application/json", "--data-binary", "@-", "--url", url, (char *)NULL);
    } else
        execlp("curl", "curl", "-qsfg", "--proto", "=https,http", "--max-time", "30", "--max-filesize", "204800",
               "-A", "OpenFlip/1.0", "--url", url, (char *)NULL);
    _exit(127);
}

bool load_start(struct device *d, struct load **self, const char *url, const char *body, size_t max, load_done *done)
{
    if (*self) return false;
    struct load *l = calloc(1, sizeof *l);
    int in = -1, out[2] = {-1, -1};
    size_t size = body ? strlen(body) : 0;
    bool good = l && (l->data = malloc(max + 2)) && !pipe2(out, O_CLOEXEC);
    if (good && body) good = (in = memfd_create("request", MFD_CLOEXEC)) >= 0 &&
                             write(in, body, size) == (ssize_t)size && !lseek(in, 0, SEEK_SET);
    if (good) {
        *l = (struct load){.d = d, .self = self, .fd = out[0], .data = l->data, .max = max, .done = done};
        good = (l->pid = fork()) >= 0;
        if (!l->pid) child(url, in, out[1]);
    }
    if (in >= 0) close(in);
    if (out[1] >= 0) close(out[1]);
    if (!good) {
        if (out[0] >= 0) close(out[0]);
        if (l) free(l->data);
        free(l);
        return false;
    }
    *self = l;
    fcntl(l->fd, F_SETFL, O_NONBLOCK);
    if (sd_event_add_io(d->event, &l->source, l->fd, EPOLLIN, more, l) >= 0) return true;
    load_cancel(self);
    return false;
}
