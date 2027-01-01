// The private setup process passes one record directly to its child.
// No USB, command-line arguments, environment or diagnostic output.
#define _GNU_SOURCE
#include "wifi-setup.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stddef.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static char *append_hex(char *out, const char *text)
{
    static const char digits[] = "0123456789abcdef";
    while (*text) {
        unsigned char ch = *text++;
        *out++ = digits[ch >> 4];
        *out++ = digits[ch & 15];
    }
    return out;
}

int wifi_join(const char *name, const char *password)
{
    if (!name || !*name || strnlen(name, 33) > 32 || !password ||
        strnlen(password, 64) < 8 || strnlen(password, 64) > 63) return 1;
    int pipefd[2];
    if (pipe2(pipefd, O_CLOEXEC)) return 1;
    pid_t child = fork();
    if (!child) {
        if (dup2(pipefd[0], STDIN_FILENO) < 0) _exit(1);
        close(pipefd[0]);
        close(pipefd[1]);
        execl("/usr/bin/openflip-wifi-connect", "openflip-wifi-connect", (char *)NULL);
        _exit(1);
    }
    close(pipefd[0]);
    if (child < 0) { close(pipefd[1]); return 1; }
    char record[224] = "OPENFLIP_JOIN ";
    char *end = append_hex(record + strlen(record), name);
    *end++ = ' ';
    end = append_hex(end, password);
    *end++ = '\n';
    struct sigaction old, ignore = {.sa_handler = SIG_IGN};
    sigaction(SIGPIPE, &ignore, &old);
    ssize_t sent = write(pipefd[1], record, end - record);
    close(pipefd[1]);
    explicit_bzero(record, sizeof record);
    sigaction(SIGPIPE, &old, NULL);
    int status;
    pid_t done;
    do done = waitpid(child, &status, 0); while (done < 0 && errno == EINTR);
    return sent == end - record && done == child && WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}
