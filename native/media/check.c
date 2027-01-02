// openflip-media --self-test [FILE...]: asks a second, confined one of itself for a page and its
// words. It shows that the kernel lets it do all it needs, which a PC can't tell.
#define _GNU_SOURCE
#include "link.h"
#include "check.h"
#include "read.h"
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static const char page[] =
    "%PDF-1.4\n1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj\n2 0 obj<</Type/Pages/Count 1/Kids[3 0 R]>>endobj\n"
    "3 0 obj<</Type/Page/Parent 2 0 R/MediaBox[0 0 240 320]/Resources<</Font<</F 4 0 R>>>>/Contents 5 0 R>>endobj\n"
    "4 0 obj<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>endobj\n5 0 obj<</Length 81>>stream\n"
    "BT /F 20 Tf 20 280 Td (It works) Tj ET 1 0 0 rg 20 20 200 100 re f 0 0 1 RG 0 0 m 9 9 l S\nendstream endobj\n"
    "trailer<</Size 6/Root 1 0 R>>\n%%EOF\n";

static const char letter[] = "<!doctype html><p style=\"font-family:serif\">Gr\xc3\xb6\xc3\x9f" "e <b>1</b>";

static const struct { double value; const char *format, *seen; bool comma; } numbers[] = {
    { 2.5, "", "2.5", false }, { 2.5, "General", "2,5", true }, { 1250, "#,##0.00", "1.250,00", true }, { -1250, "#,##0.00;[Red](#,##0.00)", "(1,250.00)", false },
    { .256, "0%", "26%", false }, { 46024, "yyyy\\-mm\\-dd", "2026-01-02", false }, { 46024.5, "dd/mm/yy hh:mm", "02/01/26 12:00", false },
    { 1234567, "0.00E+00", "1.23E+06", false }, { 7, "000", "007", false }, { 12.5, "#,##0.00\\ \"kr\"", "12.50 kr", false }, { 0, "0;-0;\"none\"", "none", false }
};

static long now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000L + t.tv_nsec / 1000;
}

static bool ask_this(int line, struct media_ask *q, int beside, struct media_answer *a)
{
    static uint32_t number;
    q->number = ++number;
    q->zoom = 1;
    union { struct cmsghdr head; char room[CMSG_SPACE(sizeof(int))]; } extra = {0};
    struct iovec from = { q, sizeof *q };
    struct msghdr packet = { .msg_iov = &from, .msg_iovlen = 1 };
    if (beside >= 0) {
        packet.msg_control = &extra;
        packet.msg_controllen = sizeof extra;
        extra.head = (struct cmsghdr){ .cmsg_level = SOL_SOCKET, .cmsg_type = SCM_RIGHTS, .cmsg_len = CMSG_LEN(sizeof(int)) };
        memcpy(CMSG_DATA(&extra.head), &beside, sizeof(int));
    }
    if (sendmsg(line, &packet, MSG_NOSIGNAL) != (ssize_t)sizeof *q) return false;
    if (q->what == MEDIA_HELLO) return true;
    struct pollfd answer = { .fd = line, .events = POLLIN };
    return poll(&answer, 1, 20000) == 1 && recv(line, a, sizeof *a, 0) == (ssize_t)sizeof *a && a->number == q->number &&
        a->result == MEDIA_OK;
}

static bool ask(int line, enum media_what what, int beside, enum media_hint hint, struct media_answer *a)
{
    struct media_ask q = { .what = what, .hint = (uint8_t)hint, .w = 240, .h = 320 };
    return ask_this(line, &q, beside, a);
}

// Whether its own kernel holds it to what confine() left. 2 is a filter.
static bool confined(pid_t child)
{
    char path[32], line[128];
    bool filtered = false;
    snprintf(path, sizeof path, "/proc/%d/status", (int)child);
    FILE *status = fopen(path, "re");
    while (status && fgets(line, sizeof line, status)) filtered |= !strncmp(line, "Seccomp:\t2", 10);
    if (status) fclose(status);
    return filtered;
}

static const char *memory_most(pid_t child)
{
    static char most[32];
    char path[32], text[128];
    strcpy(most, "?");
    snprintf(path, sizeof path, "/proc/%d/status", (int)child);
    FILE *status = fopen(path, "re");
    while (status && fgets(text, sizeof text, status)) sscanf(text, "VmHWM: %31[^\n]", most);
    if (status) fclose(status);
    return most;
}

// Whether it can keep up with what plays: pictures a second, and seconds of sound a second
static void try_playing(int line, const struct media_answer *look)
{
    enum { PICTURES = 150, TRY_US = 6000000 };
    struct media_answer a;
    struct media_ask q = { .what = MEDIA_GO };
    long began = now_us();
    int pictures = 0, samples = 0;
    if (look->sight) {
        for (q = (struct media_ask){ .what = MEDIA_SEE, .w = 240, .h = 320 }; pictures < PICTURES && now_us() - began < TRY_US; ++pictures, q.x = a.x + 1)
            if (!ask_this(line, &q, -1, &a) || !a.w) break;
        printf(", %d x %d, %ld pictures a second by the %s", (int)look->width, (int)look->height, pictures * 1000000L / (now_us() - began + 1),
            a.chip ? "phone's decoder" : "processor");
        q = (struct media_ask){ .what = MEDIA_GO };
        ask_this(line, &q, -1, &a);
    }
    if (!look->sound) return;
    began = now_us();
    for (q = (struct media_ask){ .what = MEDIA_HEAR, .slot = 2, .room = 24000 }; now_us() - began < TRY_US / 3 && samples < 48000 * 60; samples += a.text / 4)
        if (!ask_this(line, &q, -1, &a) || a.text <= 0) break;
    printf(", sound %ld times as fast", samples * 1000L / 48 / (now_us() - began + 1));
}

// How long the first page of each file takes here, and how much memory so far at most
static bool try_files(int line, pid_t child, char **files)
{
    static const char *const forms[] = { "picture", "pages", "book", "table", "text", "archive", "sound", "film" };
    bool good = true;
    for (; *files; ++files) {
        struct media_answer a = {0};
        int fd = open(*files, O_RDONLY | O_CLOEXEC);
        const char *name = strrchr(*files, '/');
        long began = now_us();
        bool seen = fd >= 0 && ask(line, MEDIA_LOOK, fd, media_hint(*files), &a);
        long first = now_us() - began;
        if (fd >= 0) close(fd);
        good &= seen;
        printf("%-24s %s, %d pages, %ld ms", name ? name + 1 : *files, !seen ? "FAILED" : a.form < sizeof forms / sizeof *forms ? forms[a.form] : "?", a.pages, first / 1000);
        if (seen && a.form >= MEDIA_AS_SOUND) try_playing(line, &a);
        printf(", at most %s\n", memory_most(child));
    }
    return good;
}

int media_check(char **files)
{
    static const char words[] = "It works", german[] = "Gr\xc3\xb6\xc3\x9f" "e 1";
    for (size_t i = 0; i < sizeof numbers / sizeof *numbers; ++i) {
        char out[64];
        number_text(out, sizeof out, numbers[i].value, numbers[i].format, false, numbers[i].comma);
        if (strcmp(out, numbers[i].seen)) return printf("OPENFLIP_MEDIA_FAILED %s instead of %s\n", out, numbers[i].seen), 1;
    }
    int ends[2], shared = memfd_create("shared", MFD_CLOEXEC), file = memfd_create("page", MFD_CLOEXEC);
    struct media_answer a;
    if (shared < 0 || file < 0 || ftruncate(shared, MEDIA_MEMORY) || write(file, page, sizeof page - 1) != sizeof page - 1 ||
        socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, ends)) return 1;
    const uint8_t *seen = mmap(NULL, MEDIA_MEMORY, PROT_READ, MAP_SHARED, shared, 0);
    long began = now_us();
    pid_t child = seen == MAP_FAILED ? -1 : fork();
    if (!child) {
        dup2(ends[1], STDIN_FILENO);
        execl("/proc/self/exe", "openflip-media", "--film", NULL);
        _exit(127);
    }
    close(ends[1]);
    if (child < 0 || !ask(ends[0], MEDIA_HELLO, shared, MEDIA_NO_HINT, NULL) || !ask(ends[0], MEDIA_LOOK, file, MEDIA_NO_HINT, &a)) return puts("OPENFLIP_MEDIA_FAILED no page"), 1;
    long first = now_us() - began, again = now_us();
    const uint16_t *pixels = (const uint16_t *)(const void *)seen;
    bool red = pixels[(a.h - 40) * a.w + a.w / 2] >> 11 > 24 && !(pixels[(a.h - 40) * a.w + a.w / 2] & 31);
    if (!ask(ends[0], MEDIA_LOOK, -1, MEDIA_NO_HINT, &a)) return puts("OPENFLIP_MEDIA_FAILED no second page"), 1;
    again = now_us() - again;
    if (!ask(ends[0], MEDIA_TEXT, -1, MEDIA_NO_HINT, &a) || a.text != (int)sizeof words - 1 || memcmp(seen, words, sizeof words - 1) || !red)
        return puts("OPENFLIP_MEDIA_FAILED wrong page"), 1;
    // One that it has to lay out, with letters that it has to put together
    if (ftruncate(file, 0) || pwrite(file, letter, sizeof letter - 1, 0) != sizeof letter - 1 || !ask(ends[0], MEDIA_TEXT, file, MEDIA_WEB, &a) ||
        a.form != MEDIA_AS_BOOK || a.text != (int)sizeof german - 1 || memcmp(seen, german, sizeof german - 1)) return puts("OPENFLIP_MEDIA_FAILED no letter"), 1;
    if (!confined(child)) return puts("OPENFLIP_MEDIA_FAILED not confined"), 1;
    if (!try_files(ends[0], child, files)) return puts("OPENFLIP_MEDIA_FAILED files"), 1;
    printf("OPENFLIP_MEDIA_OK started and drew in %ld ms, drew again in %ld ms\n", first / 1000, again / 1000);
    return 0;
}
