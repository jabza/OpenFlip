/* PID 1 of an emulated machine, started by audio-guest.py. native/device/audio.c,
 * the ALSA library, /etc/asound.conf, the phone's device tree and its sound
 * drivers are the real ones. Only the DSP and the codec's registers are made up
 * (audio-dsp.c). So this shows that they fit together, not how it sounds. */
#include "../native/device/audio.c"
#include <fcntl.h>
#include <grp.h>
#include <math.h>
#include <poll.h>
#include <sched.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/klog.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>

#define CHECK(x) do { if (!(x)) fail(#x, __LINE__); } while (0)
static void show(const char *path)
{
    char line[256];
    FILE *f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f)) fputs(line, stdout);
    if (f) fclose(f);
}
static struct { char key[24]; int value; } states[16], settings[8];
static void fail(const char *what, int line)
{
    printf("OPENFLIP_GUEST_FAIL line %d: %s\n", line, what);
    fflush(stdout);
    if (getpid() == 1) { /* the kernel's side of it */
        static char log[1 << 20];
        for (int i = 0; i < 16 && *states[i].key; i++) printf("%s %d\n", states[i].key, states[i].value);
        show("/proc/asound/cards");
        show("/proc/asound/pcm");
        int size = klogctl(3, log, sizeof log);
        if (size > 0) fwrite(size > 12000 ? log + size - 12000 : log, 1, (size_t)(size > 12000 ? 12000 : size), stdout);
        fflush(stdout);
        usleep(200000);
        reboot(RB_POWER_OFF);
    }
    _exit(1);
}

/* ---- sd-event, as much as audio.c needs ---- */
struct sd_event_source { int fd; bool on, notify; sd_event_io_handler_t io; sd_event_inotify_handler_t in; void *data; };
static struct sd_event_source sources[16];
static struct sd_event_source *source(int fd)
{
    for (int i = 0; i < 16; i++) if (!sources[i].on) { sources[i] = (struct sd_event_source){.fd = fd, .on = true}; return &sources[i]; }
    abort();
}
int sd_event_add_io(sd_event *e, sd_event_source **s, int fd, uint32_t events, sd_event_io_handler_t f, void *data)
{ (void)e; (void)events; *s = source(fd); (*s)->io = f; (*s)->data = data; return 0; }
int sd_event_add_inotify(sd_event *e, sd_event_source **s, const char *path, uint32_t mask, sd_event_inotify_handler_t f, void *data)
{
    (void)e;
    int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (inotify_add_watch(fd, path, mask) < 0) { int rc = -errno; close(fd); return rc; }
    *s = source(fd); (*s)->notify = true; (*s)->in = f; (*s)->data = data;
    return 0;
}
sd_event_source *sd_event_source_disable_unref(sd_event_source *s)
{
    if (s) { s->on = false; if (s->notify) close(s->fd); }
    return NULL;
}
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec; }
static sd_event_time_handler_t due; static double due_at; static struct device d;
static void turn(int ms)
{
    for (double end = now() + ms / 1000.0; now() < end;) {
        struct pollfd p[16]; struct sd_event_source *who[16]; int n = 0;
        for (int i = 0; i < 16; i++) if (sources[i].on) { p[n] = (struct pollfd){sources[i].fd, POLLIN, 0}; who[n++] = &sources[i]; }
        poll(p, (nfds_t)n, 20);
        if (due && now() > due_at) { sd_event_time_handler_t f = due; due = NULL; f(NULL, 0, &d); }
        for (int i = 0; i < n; i++) if (p[i].revents && who[i]->on) {
            if (!who[i]->notify) { who[i]->io(who[i], p[i].fd, (uint32_t)p[i].revents, who[i]->data); continue; }
            char buf[4096] __attribute__((aligned(8))); ssize_t got = read(p[i].fd, buf, sizeof buf);
            for (char *at = buf; got > 0 && at < buf + got;) {
                struct inotify_event *e = (void *)at;
                if (who[i]->on) who[i]->in(who[i], e, who[i]->data);
                at += sizeof *e + e->len;
            }
        }
    }
}

/* ---- the service ---- */
static int *entry(void *list, int count, const char *key, int fallback)
{
    struct { char key[24]; int value; } *e = list;
    for (int i = 0; i < count; i++) {
        if (!*e[i].key) { snprintf(e[i].key, sizeof e[i].key, "%s", key); e[i].value = fallback; }
        if (!strcmp(e[i].key, key)) return &e[i].value;
    }
    abort();
}
void state_int(struct device *d, const char *key, int v) { (void)d; *entry(states, 16, key, -1) = v; }
int state_get(struct device *d, const char *key) { (void)d; return *entry(states, 16, key, -1); }
int setting_get(struct device *d, const char *key, int fallback) { (void)d; return *entry(settings, 8, key, fallback); }
void setting_set(struct device *d, const char *key, int v) { (void)d; *entry(settings, 8, key, v) = v; }
static int notes;
void note(const char *format, ...) { va_list a; va_start(a, format); vprintf(format, a); va_end(a); puts(""); notes++; }
static int losses; /* radio.c would start the modem again */
void radio_sound_lost(void) { losses++; }
int timer_arm(struct device *d, sd_event_source **s, unsigned ms, sd_event_time_handler_t f) { (void)d; (void)s; due = f; due_at = now() + ms / 1000.0; return 0; }
static struct device d = {.dev = "/dev"};
static int state(const char *key) { return state_get(&d, key); }

/* ---- the card, as another program sees it ---- */
static snd_ctl_t *other;
static int get(snd_ctl_elem_iface_t iface, const char *name)
{
    snd_ctl_elem_value_t *v; snd_ctl_elem_value_alloca(&v);
    snd_ctl_elem_value_set_interface(v, iface); snd_ctl_elem_value_set_name(v, name);
    CHECK(snd_ctl_elem_read(other, v) >= 0);
    return (int)snd_ctl_elem_value_get_integer(v, 0);
}
static int put(snd_ctl_t *c, snd_ctl_elem_iface_t iface, const char *name, int value)
{
    snd_ctl_elem_value_t *v; snd_ctl_elem_value_alloca(&v);
    snd_ctl_elem_value_set_interface(v, iface); snd_ctl_elem_value_set_name(v, name);
    for (unsigned i = 0; i < 2; i++) snd_ctl_elem_value_set_integer(v, i, value);
    return snd_ctl_elem_write(c, v);
}
#define MIXER SND_CTL_ELEM_IFACE_MIXER
enum { BROWSER = 1000, RECORDER, STRANGER, PHONE }; /* users */
/* ---- programs that play and record ---- */
static void write_to(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0 || write(fd, text, strlen(text)) < 0) { perror(path); CHECK(false); }
    close(fd);
}
static void become(uid_t uid, bool audio_group)
{
    struct group *g = getgrnam("audio");
    CHECK(g);
    gid_t gid = g->gr_gid;
    CHECK(!setgroups(audio_group ? 1 : 0, &gid) && !setgid(uid) && !setuid(uid));
}
/* WebKit's sandbox: a user namespace that knows nothing but the own user. */
static void sandbox(uid_t uid)
{
    char map[32];
    snprintf(map, sizeof map, "%u %u 1", uid, uid);
    CHECK(!prctl(PR_SET_DUMPABLE, 1) && !unshare(CLONE_NEWUSER));
    write_to("/proc/self/setgroups", "deny");
    write_to("/proc/self/uid_map", map);
    write_to("/proc/self/gid_map", map);
}
static snd_pcm_t *pcm(const char *name, snd_pcm_stream_t dir, unsigned channels, unsigned rate)
{
    snd_pcm_t *p;
    int rc = snd_pcm_open(&p, name, dir, 0);
    if (rc >= 0) rc = snd_pcm_set_params(p, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, channels, rate, 1, 120000);
    if (rc < 0) { printf("%s: %s\n", name, snd_strerror(rc)); return NULL; }
    return p;
}
/* Left only when right is 0: shows how channels travel. Full scale is 32767. */
static bool codec_is(const char *wanted)
{
    char text[16] = "";
    FILE *f = fopen("/sys/bus/platform/devices/4f01c000.audio-codec/power/runtime_status", "r");
    if (f && !fgets(text, sizeof text, f)) text[0] = 0;
    if (f) fclose(f);
    return !strncmp(text, wanted, strlen(wanted));
}

static pid_t play(const char *name, uid_t uid, unsigned channels, unsigned rate, double hz, double left, double right)
{
    fflush(stdout);
    pid_t child = fork();
    if (child) return child;
    become(uid, true);
    if (uid == BROWSER) sandbox(uid);
    snd_pcm_t *p = pcm(name, SND_PCM_STREAM_PLAYBACK, channels, rate);
    if (!p) _exit(1);
    static short buf[2048 * 2];
    unsigned long n = 0;
    int lost = 0;
    for (;;) {
        for (unsigned i = 0; i < 1024; i++, n++) {
            double s = sin(2 * M_PI * hz * (double)(n % rate) / rate);
            buf[i * channels] = (short)lrint(s * left * 32767);
            if (channels > 1) buf[i * channels + 1] = (short)lrint(s * right * 32767);
        }
        long rc = snd_pcm_writei(p, buf, 1024);
        if (rc < 0) { if (++lost > 20) _exit(1); snd_pcm_recover(p, (int)rc, 1); }
    }
}
/* A ring tone as platform-alert.c feeds it. Ends when it notices that the card went. */
static pid_t ring_tone(void)
{
    fflush(stdout);
    pid_t child = fork();
    if (child) return child;
    become(PHONE, true);
    snd_pcm_t *p;
    static const short silence[960];
    if (snd_pcm_open(&p, "ring", SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK) ||
        snd_pcm_set_params(p, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 1, 48000, 1, 160000)) _exit(1);
    for (double moved = now(), started = moved;; usleep(20000)) {
        long room = snd_pcm_avail(p);
        if (room == -EPIPE && !snd_pcm_prepare(p)) room = snd_pcm_avail(p);
        if (room > 0) moved = now();
        if (room < 0 || now() - moved > 1) _exit(now() - started < 0.2 ? 1 : 0);
        for (long n; room > 0; room -= n)
            if ((n = snd_pcm_writei(p, silence, room < 960 ? (unsigned long)room : 960)) <= 0) break;
        if (snd_pcm_state(p) == SND_PCM_STATE_PREPARED) snd_pcm_start(p);
    }
}
static void stop(pid_t child) { kill(child, SIGKILL); int s; waitpid(child, &s, 0); CHECK(WIFSIGNALED(s)); }

/* The level of three tones in what the DSP got to play in the last second, in dBFS. */
struct level { double db[3][2], all[2]; };
static const double tones[] = {400, 1000, 2600};
static struct level measure(const short *buf, int count, unsigned channels)
{
    struct level out;
    for (unsigned c = 0; c < 2; c++) {
        double sum = 0;
        for (int i = 0; i < count; i++) { double s = buf[(unsigned)i * channels + c % channels] / 32767.0; sum += s * s; }
        out.all[c] = 10 * log10(2 * sum / count + 1e-12);
        for (int t = 0; t < 3; t++) {
            double re = 0, im = 0;
            for (int i = 0; i < count; i++) {
                double s = buf[(unsigned)i * channels + c % channels] / 32767.0, w = 2 * M_PI * tones[t] * i / 48000;
                re += s * cos(w); im += s * sin(w);
            }
            out.db[t][c] = 20 * log10(2 * hypot(re, im) / count + 1e-6);
        }
    }
    printf("  level %.1f/%.1f  400 Hz %.1f/%.1f  1000 Hz %.1f/%.1f  2600 Hz %.1f/%.1f dB\n", out.all[0], out.all[1],
           out.db[0][0], out.db[0][1], out.db[1][0], out.db[1][1], out.db[2][0], out.db[2][1]);
    return out;
}
static struct level hear(void)
{
    static short buf[48000 * 2];
    turn(2000); /* until it holds only what is playing now */
    int fd = open("/dev/played", O_RDONLY);
    size_t got = 0;
    for (ssize_t n; fd >= 0 && got < sizeof buf && (n = read(fd, (char *)buf + got, sizeof buf - got)) > 0;) got += (size_t)n;
    CHECK(got == sizeof buf);
    close(fd);
    return measure(buf, 48000, 2);
}
/* The made-up microphone: a 1 kHz square wave of 8000 in the left half. */
static double mic(unsigned channels, unsigned rate)
{
    int fd[2];
    double level = 0;
    CHECK(!pipe(fd));
    fflush(stdout);
    pid_t child = fork();
    if (!child) {
        become(RECORDER, true);
        snd_pcm_t *p = pcm("default", SND_PCM_STREAM_CAPTURE, channels, rate);
        static short buf[48000 * 2];
        snd_pcm_sframes_t want = rate / 2, got = 0;
        while (p && got < want) {
            snd_pcm_sframes_t rc = snd_pcm_readi(p, buf + got * channels, (snd_pcm_uframes_t)(want - got));
            if (rc < 0) _exit(1);
            got += rc;
        }
        if (!p) _exit(1);
        double re = 0, im = 0;
        for (int i = 0; i < want; i++) { /* the last channel: it must have been copied there */
            double s = buf[(unsigned)i * channels + channels - 1] / 32767.0, w = 2 * M_PI * 1000 * i / rate;
            re += s * cos(w); im += s * sin(w);
        }
        level = 20 * log10(2 * hypot(re, im) / (double)want + 1e-6);
        _exit(write(fd[1], &level, sizeof level) != sizeof level);
    }
    close(fd[1]);
    int status;
    waitpid(child, &status, 0);
    CHECK(!status && read(fd[0], &level, sizeof level) == sizeof level);
    close(fd[0]);
    printf("  microphone %u x %u: %.1f dB\n", channels, rate, level);
    return level;
}
static bool near(double a, double b) { return fabs(a - b) < 1.0; }
static double soft_db(int percent) { int v = (percent * 255 + 50) / 100; return -40 + 34.0 * v / 255; }

static void module(const char *path, const char *args)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0 || syscall(SYS_finit_module, fd, args, 0)) { perror(path); CHECK(false); }
    close(fd);
}

#define DSP "/sys/module/audio_dsp/parameters/"
/* A register of the PMIC (16 bits) or of the digital codec (the rest). */
static unsigned peek(unsigned address)
{
    char text[16] = "";
    snprintf(text, sizeof text, "%u", address);
    write_to(DSP "reg", text);
    int fd = open(DSP "value", O_RDONLY | O_CLOEXEC);
    CHECK(fd >= 0 && read(fd, text, sizeof text - 1) > 0);
    close(fd);
    return (unsigned)strtoul(text, NULL, 16);
}

enum { SPEAKER_PA = 1, EAR_PA = 2, HEADPHONE_PA = 4 };
static int pa(void) /* which amplifiers are on */
{
    return ((peek(0xf1b2) & 0xc0) == 0xc0) * SPEAKER_PA + !!(peek(0xf19e) & 0x40) * EAR_PA + ((peek(0xf197) & 0x30) == 0x30) * HEADPHONE_PA;
}
static unsigned codec(unsigned offset) { return peek(0x4f01c000 + offset) & 0xff; } /* where audio-guest.py puts it */

/* How often the kernel has told the DSP this since told(NULL). */
static int told(const char *what)
{
    static int fd = -1;
    static char seen[1 << 16];
    static size_t used;
    char line[1024];
    int count = 0;
    if (fd < 0) fd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    for (ssize_t n; (n = read(fd, line, sizeof line - 1)) > 0 || (n < 0 && errno == EPIPE);) {
        if (n < 0) continue;
        line[n] = 0;
        char *text = strstr(line, "dsp: ");
        if (text && used + strlen(text) < sizeof seen) { strcpy(seen + used, text); used += strlen(text); }
    }
    if (!what) used = 0;
    seen[used] = 0;
    for (char *at = seen; what && (at = strstr(at, what)); at++) count++;
    return count;
}

/* Whether the kernel complained. */
static bool kernel(const char *what)
{
    static char log[1 << 20];
    int size = klogctl(3, log, sizeof log - 1);
    log[size > 0 ? size : 0] = 0;
    return strstr(log, what);
}

static void rights(void) /* udev's work */
{
    char path[32];
    gid_t gid = getgrnam("audio")->gr_gid;
    snprintf(path, sizeof path, "/dev/snd/timer");
    if (chown(path, 0, gid) || chmod(path, 0660)) perror(path);
    snprintf(path, sizeof path, "/dev/snd/controlC0");
    if (chown(path, 0, gid) || chmod(path, 0660)) perror(path);
    for (int i = 0; i < 16; i++) {
        snprintf(path, sizeof path, "/dev/snd/pcmC0D%d%c", i / 2, i % 2 ? 'c' : 'p');
        if (!access(path, F_OK) && (chown(path, 0, gid) || chmod(path, 0660))) perror(path);
    }
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
    mount("proc", "/proc", "proc", 0, NULL);
    mount("sysfs", "/sys", "sysfs", 0, NULL);
    if (!freopen("/dev/console", "w", stdout) || !freopen("/dev/console", "w", stderr)) return 1;
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("alsa-lib %s\n", snd_asoundlib_version());

    CHECK(!audio_start(&d));
    turn(100);
    CHECK(state("route") == -1 && audio_call(&d, "earpiece") == -ENODEV);

    FILE *list = fopen("/modules", "r");
    for (char path[80]; list && fscanf(list, "%79s", path) == 1;) module(path, "");
    turn(500);
    CHECK(state("route") == -1);

    write_to(DSP "running", "1");
    for (int i = 0; i < 100 && state("route") == -1; i++) turn(100);
    CHECK(state("route") == DEVICE_SPEAKER && state("headset") == 0);
    CHECK(!notes); /* every control and item that audio.c names exists */
    CHECK(snd_ctl_open(&other, "hw:0", 0) >= 0);
    rights();
    CHECK(get(MIXER, "SPK DAC Switch") == 1 && get(MIXER, "RX3 Digital Volume") == 80);
    CHECK(get(MIXER, "TX1 Digital Volume") == 88);
    CHECK(get(MIXER, MEDIA_CONTROL) == 153 && get(MIXER, RING_CONTROL) == 204);
    CHECK(put(other, MIXER, "RX3 Digital Volume", 85) < 0); /* the kernel's own limit */
    puts("OPENFLIP_GUEST card and controls ok");

    /* The browser in its sandbox starts, another user joins in. */
    pid_t media = play("default", BROWSER, 2, 48000, 400, 0.5, 0.5);
    struct level l = hear();
    CHECK(near(l.db[0][0], -6.02 + soft_db(60)) && near(l.db[0][1], l.db[0][0]) && near(l.all[0], l.db[0][0]));
    CHECK(pa() == SPEAKER_PA && codec(0x9c) == (80 - 84) % 256u);
    pid_t ring = play("ring", PHONE, 1, 48000, 1000, 0.5, 0);
    l = hear();
    CHECK(near(l.db[0][0], -6.02 + soft_db(60)) && near(l.db[1][0], -6.02 + soft_db(80)) && l.db[2][0] < -60);
    CHECK(!audio_volume(&d, "media", 100) && !audio_volume(&d, "ring", 0));
    l = hear();
    CHECK(near(l.db[0][0], -6.02 - 6) && l.db[1][0] < -90);
    stop(media); stop(ring);

    /* Full scale on both, both at 100: loud, and not clipped. */
    CHECK(!audio_volume(&d, "ring", 100));
    media = play("default", BROWSER, 2, 44100, 400, 0.99, 0.99); /* a CD's rate */
    ring = play("ring", PHONE, 2, 48000, 1000, 0.99, 0.99);
    l = hear();
    CHECK(near(l.db[0][0], -6.1) && near(l.db[1][0], -6.1) && l.db[2][0] < -60);
    CHECK(!audio_volume(&d, "media", 60) && !audio_volume(&d, "ring", 80));
    puts("OPENFLIP_GUEST mixing and volumes ok");

    /* The microphone, on both sides and for a program that wants one channel. */
    CHECK(near(mic(2, 48000), -12.25 + 2.1) && near(mic(1, 48000), -12.25 + 2.1) && near(mic(1, 16000), -12.25 + 2.1));
    CHECK(codec(0x284) == (88 - 84) % 256u);
    puts("OPENFLIP_GUEST microphone ok");

    /* A call, with both still playing. */
    told(NULL);
    CHECK(!audio_call(&d, "earpiece") && state("call_audio") == 1);
    CHECK(snd_pcm_state(voice[0]) == SND_PCM_STATE_PREPARED && snd_pcm_state(voice[1]) == SND_PCM_STATE_PREPARED);
    CHECK(told("mvm 11190") == 1 && told("mvm 11192") == 0);
    CHECK(told("cvp 112bf 10050002 10f71 f771000") == 1); /* microphone port 0x1005, output port 0x1000 */
    CHECK(pa() == EAR_PA && codec(0x5c) == (75 - 84) % 256u && codec(0x9c) == (0 - 84) % 256u);
    l = hear();
    CHECK(l.db[0][0] < -90 && near(l.db[1][0], -30.1));
    CHECK(!audio_call(&d, "speaker") && pa() == SPEAKER_PA);
    l = hear();
    CHECK(l.db[0][0] < -90 && near(l.db[1][0], -20.1));
    CHECK(told("mvm 11192") == 0);
    CHECK(!audio_mic_mute(&d, true) && codec(0x284) == (0 - 84) % 256u && !audio_mic_mute(&d, false));
    puts("OPENFLIP_GUEST call ok");

    /* A headset goes in and out. The codec's interrupt moves the call. */
    write_to(DSP "irq", "7");
    turn(300);
    CHECK(state("headset") == 1 && state("route") == DEVICE_HEADSET && pa() == HEADPHONE_PA);
    write_to(DSP "irq", "7");
    turn(300);
    CHECK(state("headset") == 0 && state("route") == DEVICE_EARPIECE && pa() == EAR_PA);
    write_to(DSP "irq", "5"); /* its button seems pressed, then released, while the plug goes in: */
    write_to(DSP "irq", "4"); /* so it has a microphone */
    write_to(DSP "irq", "7");
    turn(300);
    CHECK(state("route") == DEVICE_HEADSET && get(MIXER, "DEC1 MUX") == 2 && get(MIXER, "ADC2 MUX") == 1);
    CHECK(peek(0xf161) & 0x80); /* the second microphone amplifier. The first always runs along. */
    write_to(DSP "irq", "7");
    turn(300);
    CHECK(state("route") == DEVICE_EARPIECE && get(MIXER, "DEC1 MUX") == 1 && !(peek(0xf161) & 0x80));
    CHECK(!audio_call(&d, "off") && !voice[0] && state("route") == DEVICE_SPEAKER && told("mvm 11192") == 1);
    l = hear();
    CHECK(near(l.db[0][0], soft_db(60)) && near(l.db[1][0], soft_db(80)));
    puts("OPENFLIP_GUEST headset ok");

    /* The voice path to the chip's own Bluetooth, which audio_call() takes only
     * with a headset's voice link. An emulator has none. */
    told(NULL);
    CHECK(!voice_start(true) && told("mvm 11190") == 1 && told("cvp 112bf 30010002 10f71 f773000") == 1);
    voice_close();
    audio.voice = NONE;
    puts("OPENFLIP_GUEST Bluetooth voice path ok");

    /* The browser's user can't turn the volume up behind the service's back,
     * and somebody outside group audio plays nothing. */
    int status;
    fflush(stdout);
    pid_t child = fork();
    if (!child) {
        become(BROWSER, true);
        snd_ctl_t *c;
        CHECK(snd_ctl_open(&c, "hw:0", 0) >= 0);
        CHECK(put(c, MIXER, MEDIA_CONTROL, 255) < 0 && put(c, MIXER, RING_CONTROL, 255) < 0);
        _exit(0);
    }
    waitpid(child, &status, 0);
    CHECK(!status);
    fflush(stdout);
    if (!(child = fork())) { become(STRANGER, false); _exit(pcm("default", SND_PCM_STREAM_PLAYBACK, 2, 48000) ? 1 : 0); }
    waitpid(child, &status, 0);
    CHECK(!status);
    stop(media); stop(ring);

    /* Silence: the amplifier and the codec's clock stop. A volume set meanwhile counts later. */
    told(NULL);
    turn(3000);
    CHECK(pa() == 0 && told("10239 c 1 0 5") == 1);
    CHECK(!audio_volume(&d, "ring", 70) && !audio_route(&d, "earpiece"));
    media = play("default", BROWSER, 2, 48000, 400, 0.5, 0.5);
    turn(300);
    CHECK(pa() == EAR_PA && codec(0x5c) == (70 - 84) % 256u && !audio_route(&d, "off") && pa() == SPEAKER_PA);
    stop(media);
    puts("OPENFLIP_GUEST rest ok");

    /* A call in silence: the voice path alone wakes the earpiece and the microphone. */
    turn(1000);
    CHECK(pa() == 0 && !(peek(0xf160) & 0x80));
    CHECK(!audio_call(&d, "earpiece") && pa() == EAR_PA && peek(0xf160) & 0x80);
    CHECK(!audio_call(&d, "off"));
    turn(1000);
    CHECK(pa() == 0 && !(peek(0xf160) & 0x80));

    /* A DSP that no longer answers: an error within seconds, and no call. */
    write_to(DSP "mute", "1");
    double began = now();
    CHECK(audio_call(&d, "earpiece") < 0 && state("call_audio") == 0);
    printf("  gave up after %.1f s\n", now() - began);
    CHECK(now() - began < 15);
    write_to(DSP "mute", "0");
    notes = 0;
    CHECK(!audio_call(&d, "earpiece") && !audio_call(&d, "off"));
    puts("OPENFLIP_GUEST call alone ok");

    /* The DSP stops in a call and while music plays, as when the modem crashes,
     * and comes back. */
    CHECK(!kernel("WARNING:") && !kernel("BUG:"));
    media = play("default", BROWSER, 2, 48000, 400, 0.5, 0.5);
    CHECK(!audio_call(&d, "earpiece"));
    snd_ctl_close(other);
    fflush(stdout);
    pid_t paused = fork(); /* a film that somebody paused */
    if (!paused) {
        become(BROWSER, true);
        sandbox(BROWSER);
        if (!pcm("default", SND_PCM_STREAM_PLAYBACK, 2, 48000)) _exit(1);
        for (;;) pause();
    }
    pid_t ring_on = ring_tone();
    turn(300);
    CHECK(!losses);
    if (!(child = fork())) {
        for (int i = 3; i < 64; i++) close(i);
        /* The modem shuts itself down first. So nobody answers any more when its services are taken away. */
        write_to(DSP "mute", "1");
        write_to(DSP "running", "0");
        write_to(DSP "mute", "0");
        _exit(0);
    }
    turn(3000);
    CHECK(losses == 1);
    /* What plays has let go of the card by itself, the shell with a ring tone too. */
    CHECK(waitpid(media, &status, WNOHANG) == media);
    CHECK(waitpid(ring_on, &status, WNOHANG) == ring_on && WIFEXITED(status) && !WEXITSTATUS(status));
    /* The kernel waits for that film, so radio.sh ends it. */
    CHECK(!waitpid(child, &status, WNOHANG) && !waitpid(paused, &status, WNOHANG));
    stop(paused);
    began = now();
    for (int i = 0; i < 200 && !(waitpid(child, &status, WNOHANG) > 0); i++) turn(50);
    CHECK(WIFEXITED(status) && !WEXITSTATUS(status) && now() - began < 2);
    CHECK(state("route") == -1 && state("volume_media") == -1 && state("call_audio") == -1 && !ctl);
    puts("  the DSP is gone");
    write_to(DSP "irq", "7"); /* the codec's interrupt for a plug may come late, when the jack has gone with the card */
    turn(300);
    write_to(DSP "irq", "7");
    turn(300);
    write_to(DSP "running", "1");
    for (int i = 0; i < 100 && state("route") == -1; i++) turn(100);
    CHECK(state("route") == DEVICE_SPEAKER && state("volume_ring") == 70 && state("call_audio") == 0 && !notes);
    rights();
    /* The codec sleeps again, though it was awake when the DSP went. */
    for (int i = 0; i < 80 && !codec_is("suspended"); i++) turn(100);
    CHECK(codec_is("suspended"));
    media = play("default", BROWSER, 2, 48000, 400, 0.5, 0.5);
    l = hear();
    CHECK(near(l.db[0][0], -6.02 + soft_db(60)) && pa() == SPEAKER_PA);
    CHECK(codec_is("active") && !audio_call(&d, "earpiece") && !audio_call(&d, "off"));
    write_to(DSP "irq", "7"); /* the new card has a jack of its own */
    turn(1000);
    CHECK(state("headset") == 1 && state("route") == DEVICE_HEADSET);
    write_to(DSP "irq", "7");
    turn(1000);
    CHECK(state("headset") == 0 && state("route") == DEVICE_SPEAKER);
    CHECK(!kernel("WARNING:") && !kernel("BUG:") && !kernel("Oops") && !kernel("refcount_t"));
    puts("OPENFLIP_GUEST_AUDIO_OK");
    sync();
    usleep(200000);
    reboot(RB_POWER_OFF);
}
