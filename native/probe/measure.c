/* Measure one offline test and put a bound on its lifetime on the stock kernel. */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static long long elapsed_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) _exit(2);
    return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

int main(int argc, char **argv)
{
    int bench = argc == 3 && !strcmp(argv[1], "bench");
    if (!bench && (argc != 2 || (strcmp(argv[1], "lvgl") && strcmp(argv[1], "jsc") &&
                                 strcmp(argv[1], "list") && strcmp(argv[1], "wasm")))) return 2;
    const long long start = elapsed_ms();
    pid_t child = fork();
    if (child < 0) return 2;
    if (!child) {
        struct rlimit limit = {0, 0};
        if (setrlimit(RLIMIT_CORE, &limit)) _exit(2);
        alarm(!strcmp(argv[1], "wasm") ? 180 : 60);
        if (!strcmp(argv[1], "lvgl"))
            execl("./lvgl", "lvgl", "--self-test", (char *)NULL);
        else if (!strcmp(argv[1], "jsc"))
            execl("./ld-linux-armhf.so.3", "ld-linux-armhf.so.3", "--library-path", ".",
                  "./jsc", "--reportCompileTimes=1", "--dumpBBQDisassembly=1",
                  "--useRegExpJIT=false", "--useConcurrentJIT=false", "engine.js", (char *)NULL);
        else if (bench)
            execl("./ld-linux-armhf.so.3", "ld-linux-armhf.so.3", "--library-path", ".",
                  "./jsc", "--useRegExpJIT=false", "bench.js", "--", argv[2], (char *)NULL);
        else
            execl("./ld-linux-armhf.so.3", "ld-linux-armhf.so.3", "--library-path", ".",
                  "./jsc", "--useRegExpJIT=false",
                  !strcmp(argv[1], "list") ? "handset.js" : "wasmops.js", (char *)NULL);
        perror("exec");
        _exit(2);
    }

    int status;
    struct rusage usage;
    pid_t result;
    do {
        result = wait4(child, &status, 0, &usage);
    } while (result == -1 && errno == EINTR);
    if (result != child) return 2;
    if (WIFSIGNALED(status)) {
        fprintf(stderr, "OPENFLIP_TEST_SIGNAL %d\n", WTERMSIG(status));
        return 1;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status)) return 1;
    printf("OPENFLIP_MEASURE %s elapsed_ms=%lld peak_rss_kib=%ld\n",
           argv[1], elapsed_ms() - start, usage.ru_maxrss);
    return 0;
}
