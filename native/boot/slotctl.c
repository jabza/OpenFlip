/* openflip-slot: the only program in OpenFlip that changes boot records.
 *
 * It is also RAUC's custom boot backend, so the first argument follows
 * https://rauc.readthedocs.io/en/latest/integration.html#custom.
 * attach maps the slots once at boot. The running slot is mapped read-only.
 */
#define _GNU_SOURCE
#include "layout.h"
#include "sha256.h"
#include "slot-root.h"
#include "slot.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

enum { CHUNK = 1 << 20 };
static const char *slots = "/run/openflip/slots";
static const char *status_file = "/var/lib/rauc/central.raucs";
static const char *cmdline_file = "/proc/cmdline";
static int state = -1;

static _Noreturn void fail(const char *message)
{
    fprintf(stderr, "openflip-slot: %s\n", message);
    exit(1);
}

static void *aligned(size_t size)
{
    void *p;
    if (posix_memalign(&p, 4096, size)) fail("out of memory");
    return p;
}

/* Skip the page cache so a readback sees the eMMC. Test files may refuse. */
static int open_direct(const char *path, int flags)
{
    int fd = open(path, flags | O_DIRECT | O_CLOEXEC);
    return fd < 0 && errno == EINVAL ? open(path, flags | O_CLOEXEC) : fd;
}

static bool record_read(void *context, unsigned copy, uint8_t raw[SLOT_RECORD_BYTES])
{
    uint8_t *page = context;
    if (pread(state, page, 4096, (off_t)SLOT_STATE_OFFSET(copy)) < SLOT_RECORD_BYTES) return false;
    memcpy(raw, page, SLOT_RECORD_BYTES);
    return true;
}

static bool record_write(void *context, unsigned copy, const uint8_t raw[SLOT_RECORD_BYTES])
{
    memcpy(context, raw, SLOT_RECORD_BYTES);
    return pwrite(state, context, SLOT_RECORD_BYTES, (off_t)SLOT_STATE_OFFSET(copy)) == SLOT_RECORD_BYTES &&
           !fsync(state);
}

static struct slot_io io = { record_read, record_write, NULL };

static void slot_path(char path[256], const char *kind, int slot)
{
    if (slot < 0) snprintf(path, 256, "%s/%s", slots, kind);
    else snprintf(path, 256, "%s/%s-%c", slots, kind, 'a' + slot);
}

static void open_state(struct slot_record *record)
{
    char path[256];
    slot_path(path, "state", -1);
    state = open_direct(path, O_RDWR | O_DSYNC);
    if (state < 0 || flock(state, LOCK_EX)) fail("cannot open the boot records");
    io.context = aligned(4096);
    if (!slot_load(&io, record)) fail("no valid boot record");
}

static bool running(struct slot_boot *boot)
{
    char text[2048];
    int fd = open(cmdline_file, O_RDONLY | O_CLOEXEC);
    ssize_t n = fd < 0 ? -1 : read(fd, text, sizeof text - 1);
    if (fd >= 0) close(fd);
    if (n < 0) return false;
    text[n] = 0;
    return slot_boot_parse(text, boot);
}

static bool digest(const char *path, uint32_t size, uint8_t out[32])
{
    int fd = open_direct(path, O_RDONLY);
    if (fd < 0) return false;
    uint8_t *buffer = aligned(CHUNK);
    struct sha256 hash;
    sha256_init(&hash);
    uint32_t done = 0;
    while (done < size) {
        ssize_t n = pread(fd, buffer, CHUNK, done);
        if (n <= 0) break;
        if ((uint32_t)n > size - done) n = size - done;
        sha256_update(&hash, buffer, (size_t)n);
        done += (uint32_t)n;
    }
    sha256_final(&hash, out);
    free(buffer);
    close(fd);
    return done == size;
}

/* RAUC's status file is a GKeyFile. Only plain values of one group are used. */
static bool lookup(const char *text, const char *group, const char *key, char *out, size_t size)
{
    bool inside = false;
    for (const char *line = text; *line; line += strcspn(line, "\n"), line += *line == '\n') {
        size_t n = strcspn(line, "\n");
        if (*line == '[') {
            inside = n == strlen(group) + 2 && !strncmp(line + 1, group, n - 2) && line[n-1] == ']';
            continue;
        }
        size_t k = strlen(key);
        if (!inside || n <= k || strncmp(line, key, k) || line[k] != '=') continue;
        if (n - k - 1 >= size) return false;
        memcpy(out, line + k + 1, n - k - 1);
        out[n-k-1] = 0;
        return true;
    }
    return false;
}

static bool installed(const char *text, const char *kind, unsigned slot, uint32_t *size,
                      uint8_t sha[32], char version[32], char bundle[80])
{
    char group[32], status[8], count[24], hex[72], path[256], found[65];
    snprintf(group, sizeof group, "slot.%s.%u", kind, slot);
    if (!lookup(text, group, "status", status, sizeof status) || strcmp(status, "ok") ||
        !lookup(text, group, "bundle.version", version, 32) ||
        !lookup(text, group, "bundle.hash", bundle, 80) ||
        !lookup(text, group, "size", count, sizeof count) ||
        !lookup(text, group, "sha256", hex, sizeof hex))
        return false;
    char *end;
    unsigned long long value = strtoull(count, &end, 10);
    if (!isdigit((unsigned char)*count) || *end || value > SLOT_ROOT_BYTES) return false;
    *size = (uint32_t)value;
    slot_path(path, kind[0] == 'b' ? "boot" : "root", (int)slot);
    /* RAUC checked the bundle. This checks what reached the eMMC. */
    if (!digest(path, *size, sha)) return false;
    for (unsigned i = 0; i < 32; ++i) snprintf(found + 2*i, 3, "%02x", sha[i]);
    return !strcmp(found, hex);
}

static void schedule(struct slot_record *record, unsigned slot)
{
    struct slot_pair pair = {0};
    char versions[2][32], bundles[2][80];
    if (slot == record->confirmed) {
        /* RAUC also asks for this to drop an update that has not started. */
        if (record->pending == SLOT_ABSENT) return;
        if (!slot_cancel(record) || !slot_publish(&io, record)) fail("cannot cancel the update");
        return;
    }
    int fd = open(status_file, O_RDONLY | O_CLOEXEC);
    char *text = aligned(64 << 10);
    ssize_t n = fd < 0 ? -1 : read(fd, text, (64 << 10) - 1);
    if (n <= 0) fail("no RAUC slot status");
    text[n] = 0;
    close(fd);
    if (!installed(text, "boot", slot, &pair.boot_bytes, pair.boot_sha256, versions[0], bundles[0]) ||
        !installed(text, "rootfs", slot, &pair.root_bytes, pair.root_sha256, versions[1], bundles[1]))
        fail("the written slot does not match the bundle");
    if (strcmp(versions[0], versions[1]) || strcmp(bundles[0], bundles[1]))
        fail("boot and root come from different bundles");
    pair.release = slot_release(versions[0]);
    if (!slot_schedule(record, &pair)) fail("not newer than every release tried before");
    if (!slot_publish(&io, record)) fail("cannot save the boot record");
}

static void set_state(struct slot_record *record, unsigned slot, bool good)
{
    struct slot_boot boot;
    if (!good) {
        /* RAUC marks its target bad before writing. Never the running system. */
        if (slot == record->confirmed) fail("the confirmed slot is the fallback");
        if (slot != record->pending) return;
        if (running(&boot) && boot.slot == slot) fail("this slot is running");
        if (!slot_cancel(record) || !slot_publish(&io, record)) fail("cannot cancel the update");
        return;
    }
    if (!running(&boot) || boot.slot != slot) fail("only the running slot can be confirmed");
    if (slot == record->confirmed) return;
    if (boot.release != record->slots[slot].release || !boot.trial ||
        !slot_confirm(record, slot, boot.trial))
        fail("this boot is not the recorded trial");
    if (!slot_publish(&io, record)) fail("cannot save the boot record");
}

/* openflip-confirm.service stops this wait if the phone becomes unhealthy. */
static void confirm(const char *seconds)
{
    struct slot_boot boot;
    struct slot_record record;
    char *end;
    unsigned long wait = strtoul(seconds, &end, 10);
    if (*end || wait > 600) fail("expected a number of seconds");
    if (!running(&boot)) fail("not started from a slot");
    for (; wait; --wait) sleep(1);
    open_state(&record);
    set_state(&record, boot.slot, true);
}

static void print_status(const struct slot_record *record)
{
    struct slot_boot boot;
    bool booted = running(&boot);
    printf("running=%c\ntrial=%d\nconfirmed=%c\nconfirmed_release=%llu\n",
           booted ? 'a' + (int)boot.slot : '-',
           /* The word stays on the command line after the confirmation. */
           booted && boot.trial && boot.slot != record->confirmed, 'a' + record->confirmed,
           (unsigned long long)record->slots[record->confirmed].release);
    printf("pending=%c\npending_release=%llu\nattempts=%u\nhighest=%llu\n",
           record->pending == SLOT_ABSENT ? '-' : 'a' + record->pending,
           record->pending == SLOT_ABSENT ? 0ULL :
               (unsigned long long)record->slots[record->pending].release,
           record->remaining, (unsigned long long)record->highest);
    /* Tried and given up. Its number is used, so only a newer release follows. */
    printf("rolled_back=%d\n", record->pending == SLOT_ABSENT &&
           record->highest > record->slots[record->confirmed].release);
}

static void attach_one(const char *kind, int slot, const char *partition, uint64_t start,
                       uint64_t bytes, bool readonly)
{
    char name[40], params[64], node[32], link[256];
    if (slot < 0) snprintf(name, sizeof name, "openflip-%s", kind);
    else snprintf(name, sizeof name, "openflip-%s-%c", kind, 'a' + slot);
    snprintf(params, sizeof params, "%s %llu", partition, (unsigned long long)start / 512);
    int rc = slot_map(name, "linear", params, bytes / 512, readonly, node);
    /* Early init maps the running root. Nothing else may exist before this. */
    if (rc && !(rc == -EBUSY && readonly)) fail("cannot map a slot");
    slot_path(link, kind, slot);
    if (symlink(node, link)) fail("cannot link a slot");
}

static void attach(void)
{
    struct slot_boot boot;
    char cache[16], system[16];
    if (!running(&boot)) fail("not started from a slot");
    if (slot_partition("cache", CACHE_START, SLOT_CACHE_BYTES / 512, cache) ||
        slot_partition("system", SYSTEM_START, SLOT_SYSTEM_BYTES / 512, system))
        fail("unexpected partitions");
    if ((mkdir("/run/openflip", 0755) && errno != EEXIST) || mkdir(slots, 0755))
        fail("already attached");
    attach_one("state", -1, cache, 0, SLOT_STATE_BYTES, false);
    for (unsigned i = 0; i < 2; ++i) {
        attach_one("boot", (int)i, cache, SLOT_BOOT_OFFSET(i), SLOT_BOOT_BYTES, i == boot.slot);
        attach_one("root", (int)i, system, SLOT_ROOT_OFFSET(i), SLOT_ROOT_BYTES, i == boot.slot);
    }
    /* Restore a damaged or stale copy now that Linux is up. A trial keeps its
     * generation, because confirming it compares that number. */
    struct slot_record record;
    uint8_t copies[2][SLOT_RECORD_BYTES];
    open_state(&record);
    if (!boot.trial && record.pending == SLOT_ABSENT &&
        (!record_read(io.context, 0, copies[0]) || !record_read(io.context, 1, copies[1]) ||
         memcmp(copies[0], copies[1], SLOT_RECORD_BYTES))) {
        ++record.generation;
        /* One good copy is enough to start, so this must not stop the phone. */
        if (!slot_publish(&io, &record)) fputs("openflip-slot: cannot repair the boot record\n", stderr);
    }
}

int main(int argc, char **argv)
{
    /* Test hooks. Units and RAUC always use the defaults. */
    for (; argc > 2 && !strncmp(argv[1], "--", 2); argc -= 2, argv += 2) {
        if (!strcmp(argv[1], "--slots")) slots = argv[2];
        else if (!strcmp(argv[1], "--rauc-status")) status_file = argv[2];
        else if (!strcmp(argv[1], "--cmdline")) cmdline_file = argv[2];
        else fail("unknown option");
    }
    const char *command = argc > 1 ? argv[1] : "";
    struct slot_record record;
    if (argc == 3 && !strcmp(command, "release")) {
        uint64_t release = slot_release(argv[2]);
        if (!release) fail("expected MAJOR.MINOR.PATCH or MAJOR.MINOR.PATCH-rc.N");
        printf("%llu\n", (unsigned long long)release);
        return 0;
    }
    if (argc == 2 && !strcmp(command, "attach")) {
        attach();
        return 0;
    }
    if (argc == 3 && !strcmp(command, "confirm")) {
        confirm(argv[2]);
        return 0;
    }
    if (argc == 2 && !strcmp(command, "get-current")) {
        struct slot_boot boot;
        if (!running(&boot)) fail("not started from a slot");
        puts(boot.slot ? "B" : "A");
        return 0;
    }
    unsigned slot = argc > 2 && !strcmp(argv[2], "A") ? 0 : argc > 2 && !strcmp(argv[2], "B") ? 1 : 2;
    open_state(&record);
    if (argc == 2 && !strcmp(command, "status")) print_status(&record);
    else if (argc == 2 && !strcmp(command, "get-primary"))
        puts((record.pending == SLOT_ABSENT ? record.confirmed : record.pending) ? "B" : "A");
    else if (argc == 3 && slot < 2 && !strcmp(command, "set-primary")) schedule(&record, slot);
    else if (argc == 3 && slot < 2 && !strcmp(command, "get-state"))
        puts(slot == record.confirmed || slot == record.pending ? "good" : "bad");
    else if (argc == 4 && slot < 2 && !strcmp(command, "set-state") &&
             (!strcmp(argv[3], "good") || !strcmp(argv[3], "bad")))
        set_state(&record, slot, argv[3][0] == 'g');
    else fail("usage: openflip-slot status | attach | confirm SECONDS | release VERSION | RAUC backend command");
    return 0;
}
