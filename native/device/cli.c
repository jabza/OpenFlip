/* openflip-device COMMAND: the service from a terminal, for tests on the
 * phone. One line for each answer. Uses the bus like any other client. */
#define _GNU_SOURCE
#include "internal.h"
#include "client.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static const char usage[] =
    "openflip-device status | watch\n"
    "  set brightness 1..14 | set keypad-light on|off | set torch on|off\n"
    "  set volume media|ring|call 0..100 | set mic-mute on|off\n"
    "  set radio wifi|bluetooth|cellular|flight|hotspot on|off\n"
    "  set clock networks|by-hand              who sets it. By hand, it stays as it is now\n"
    "  vibrate ON_MS [OFF_MS TIMES]            0 stops\n"
    "  route speaker|earpiece|headset|bluetooth|off        media and ring\n"
    "  call-audio speaker|earpiece|headset|bluetooth|off   the voice path\n"
    "  wake-at UNIX_SECONDS | +SECONDS | off   kept after this command ends\n"
    "  inhibit [WHY]                           until Ctrl-C\n"
    "  wifi scan | list | join NAME | forget NAME      password on standard input\n"
    "  hotspot NAME                                    password on standard input\n"
    "  hotspot                                         shows its name and password\n"
    "  vpn list | add NAME | on NAME | off NAME | forget NAME     add: the .conf on standard input\n"
    "  location                                places until Ctrl-C\n"
    "  location lookup on|off                  ask an online service about unknown routers and masts\n"
    "  location forget                         the last place, and what the phone learned about such\n"
    "  bluetooth scan on|off | list | pair|connect|disconnect|forget ADDRESS\n"
    "  power-off | restart | factory-reset --yes\n";

static sd_bus *bus;

static int fail(int rc, const sd_bus_error *error)
{
    fprintf(stderr, "failed: %s\n", error && error->message ? error->message : strerror(-rc));
    return 1;
}

static int ask(sd_bus_message **reply, const char *member, const char *types, ...)
{
    sd_bus_error error = SD_BUS_ERROR_NULL;
    sd_bus_message *m = NULL;
    va_list args;
    va_start(args, types);
    int rc = sd_bus_message_new_method_call(bus, &m, DEVICE, DEVICE_PATH, DEVICE, member);
    if (rc >= 0) rc = sd_bus_message_sensitive(m);
    if (rc >= 0 && *types) rc = sd_bus_message_appendv(m, types, args);
    if (rc >= 0) rc = sd_bus_call(bus, m, 0, &error, reply);
    va_end(args);
    sd_bus_message_unref(m);
    rc = rc < 0 ? fail(rc, &error) : 0;
    sd_bus_error_free(&error);
    return rc;
}

/* A request without an answer of its own. */
#define DO(...) (ask(NULL, __VA_ARGS__) ? 1 : (puts("ok"), 0))

static void print_value(const char *key, int value)
{
    static const char *const routes[] = {"speaker", "earpiece", "headset", "bluetooth"};
    static const char *const links[] = {"off", "starting", "on", "joining", "online",
                                        "wrong-password", "no-address", "failed"};
    static const char *const radios[] = {"wifi", "bluetooth", "cellular", "hotspot", "vpn", "location", NULL};
    bool link = false;
    for (unsigned i = 0; radios[i]; ++i) link |= !strcmp(key, radios[i]);
    if (value == DEVICE_UNKNOWN) printf("%s unknown\n", key);
    else if (link && value >= 0 && value < 8) printf("%s %s\n", key, links[value]);
    else if (!strcmp(key, "route") && value >= 0 && value < 4) printf("%s %s\n", key, routes[value]);
    else printf("%s %d\n", key, value);
}

static int print_state(sd_bus_message *m)
{
    int rc = sd_bus_message_enter_container(m, 'a', "{sv}");
    while (rc >= 0 && (rc = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        const char *key, *type, *text;
        int value;
        if ((rc = sd_bus_message_read(m, "s", &key)) < 0 ||
            (rc = sd_bus_message_peek_type(m, NULL, &type)) < 0) break;
        if (!strcmp(type, "i") && (rc = sd_bus_message_read(m, "v", "i", &value)) >= 0)
            print_value(key, value);
        else if (!strcmp(type, "s") && (rc = sd_bus_message_read(m, "v", "s", &text)) >= 0)
            printf("%s %s\n", key, *text ? text : "-");
        if (rc >= 0) rc = sd_bus_message_exit_container(m);
    }
    fflush(stdout);
    return rc < 0 ? fail(rc, NULL) : 0;
}

static int status(void)
{
    sd_bus_message *reply = NULL;
    int rc = ask(&reply, "GetState", "") || print_state(reply);
    sd_bus_message_unref(reply);
    return rc;
}

static int changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)data; (void)error;
    time_t now = time(NULL);
    struct tm t;
    char text[16];
    strftime(text, sizeof text, "%H:%M:%S", localtime_r(&now, &t));
    printf("-- %s %s\n", text, sd_bus_message_get_member(m));
    if (sd_bus_message_is_signal(m, DEVICE, "Changed") > 0) print_state(m);
    fflush(stdout);
    return 0;
}

static int watch(void)
{
    int rc = sd_bus_add_match(bus, NULL, "type='signal',sender='" DEVICE "',interface='" DEVICE "'",
                              changed, NULL);
    if (rc >= 0)
        rc = sd_bus_add_match(bus, NULL, "type='signal',sender='org.freedesktop.DBus',"
                              "member='NameOwnerChanged',arg0='" DEVICE "'", changed, NULL);
    if (rc < 0) return fail(rc, NULL);
    status();
    while ((rc = sd_bus_process(bus, NULL)) >= 0)
        if (!rc && (rc = sd_bus_wait(bus, UINT64_MAX)) < 0 && rc != -EINTR) break;
    return fail(rc, NULL);
}

static int print_list(bool wifi)
{
    sd_bus_message *m = NULL;
    if (ask(&m, wifi ? "WifiNetworks" : "BluetoothDevices", "")) return 1;
    const char *first, *name;
    uint32_t strength;
    int a, b, c, n = 0, rc = sd_bus_message_enter_container(m, 'a', wifi ? "(subbb)" : "(ssbbb)");
    while (rc >= 0) {
        if (wifi) {
            if ((rc = sd_bus_message_read(m, "(subbb)", &name, &strength, &a, &b, &c)) <= 0) break;
            printf("%3u %%  %s%s%s%s\n", strength, name, a ? "  [password]" : "", b ? "  [saved]" : "",
                   c ? "  [joined]" : "");
        } else {
            if ((rc = sd_bus_message_read(m, "(ssbbb)", &first, &name, &a, &b, &c)) <= 0) break;
            printf("%s  %s%s%s%s\n", first, name, a ? "  [paired]" : "", b ? "  [connected]" : "",
                   c ? "  [audio]" : "");
        }
        ++n;
    }
    sd_bus_message_unref(m);
    if (rc < 0) return fail(rc, NULL);
    if (!n) puts("none found");
    return 0;
}

/* Never an argument: those are visible to every process and in the history. */
static int with_password(const char *member, const char *name)
{
    char password[128] = "";
    struct termios old, quiet;
    bool terminal = !tcgetattr(0, &old);
    if (terminal) {
        fputs("Password (empty for none or the saved one): ", stderr);
        quiet = old;
        quiet.c_lflag &= ~(tcflag_t)ECHO;
        tcsetattr(0, TCSAFLUSH, &quiet);
    }
    if (!fgets(password, sizeof password, stdin)) *password = 0;
    if (terminal) {
        tcsetattr(0, TCSAFLUSH, &old);
        fputc('\n', stderr);
    }
    password[strcspn(password, "\r\n")] = 0;
    int rc = DO(member, "ss", name, password);
    explicit_bzero(password, sizeof password);
    return rc;
}

static int vpn_add_file(const char *name)
{
    char text[4200];
    size_t n = fread(text, 1, sizeof text - 1, stdin);
    text[n] = 0;
    int rc = DO("VpnAdd", "ss", name, text);
    explicit_bzero(text, sizeof text);
    return rc;
}

static int print_pairs(const char *member)
{
    sd_bus_message *m = NULL;
    const char *name, *password;
    int on, rc = ask(&m, member, "");
    if (rc) return rc;
    if (!strcmp(member, "HotspotSettings")) {
        if (sd_bus_message_read(m, "ss", &name, &password) > 0) printf("name %s\npassword %s\n", name, password);
    } else if (sd_bus_message_enter_container(m, 'a', "(sb)") >= 0)
        while (sd_bus_message_read(m, "(sb)", &name, &on) > 0) printf("%s%s\n", name, on ? "  [on]" : "");
    sd_bus_message_unref(m);
    return 0;
}

static int locate(void)
{
    if (ask(NULL, "Location", "b", 1)) return 1;
    for (;; sleep(2)) {
        sd_bus_message *m = NULL;
        double latitude, longitude, accuracy;
        int64_t when;
        int valid;
        if (ask(&m, "Position", "")) return 1;
        if (sd_bus_message_read(m, "bdddx", &valid, &latitude, &longitude, &accuracy, &when) > 0) {
            if (valid) printf("%.5f %.5f within %.0f m, %lld s old\n", latitude, longitude, accuracy,
                              (long long)time(NULL) - (long long)when);
            else puts("no place yet");
        }
        fflush(stdout);
        sd_bus_message_unref(m);
    }
}

static int hold(const char *why)
{
    sd_bus_message *reply = NULL;
    if (ask(&reply, "Inhibit", "s", why)) return 1;
    puts("staying awake until Ctrl-C");
    fflush(stdout);
    pause();
    return 0;
}

static bool number(const char *text, unsigned long long max, unsigned long long *out)
{
    char *end;
    errno = 0;
    *out = strtoull(text, &end, 10);
    return *text >= '0' && *text <= '9' && !*end && !errno && *out <= max;
}

static bool onoff(const char *text, int *on)
{
    *on = !strcmp(text, "on");
    return *on || !strcmp(text, "off");
}

static int run(int n, char **a)
{
    const char *what = a[0];
    unsigned long long x, y, z;
    int on;
#define IS(words, text) (n == (words) && !strcmp(what, text))
#define SUB(text) (!strcmp(a[1], text))
    if (IS(1, "status")) return status();
    if (IS(1, "watch")) return watch();
    if (IS(1, "power-off")) return DO("PowerOff", "");
    if (IS(1, "restart")) return DO("Restart", "");
    if (IS(2, "factory-reset") && SUB("--yes")) return DO("FactoryReset", "");
    if (IS(1, "inhibit") || IS(2, "inhibit")) return hold(n == 2 ? a[1] : "terminal");
    if (IS(2, "route")) return DO("AudioRoute", "s", a[1]);
    if (IS(2, "call-audio")) return DO("CallAudio", "s", a[1]);
    if (IS(2, "hotspot")) return with_password("SetHotspot", a[1]);
    if (IS(1, "hotspot")) return print_pairs("HotspotSettings");
    if (IS(2, "vpn") && SUB("list")) return print_pairs("VpnList");
    if (IS(3, "vpn")) {
        if (SUB("add")) return vpn_add_file(a[2]);
        if (SUB("forget")) return DO("VpnForget", "s", a[2]);
        if (onoff(a[1], &on)) return DO("VpnSwitch", "sb", a[2], on);
    }
    if (IS(1, "location")) return locate();
    if (IS(2, "location") && SUB("forget")) return DO("LocationForget", "");
    if (IS(3, "location") && SUB("lookup") && onoff(a[2], &on)) return DO("LocationLookup", "b", on);
    if (IS(2, "vibrate") && number(a[1], 60000, &x)) return DO("Vibrate", "uuu", (unsigned)x, 0u, 1u);
    if (IS(4, "vibrate") && number(a[1], 60000, &x) && number(a[2], 60000, &y) && number(a[3], 10000, &z))
        return DO("Vibrate", "uuu", (unsigned)x, (unsigned)y, (unsigned)z);
    if (IS(2, "wake-at")) {
        if (SUB("off")) return DO("WakeAt", "t", (uint64_t)0);
        if (*a[1] == '+' && number(a[1] + 1, 100000000, &x)) return DO("WakeAt", "t", (uint64_t)time(NULL) + x);
        if (number(a[1], INT64_MAX, &x)) return DO("WakeAt", "t", (uint64_t)x);
    }
    if (n >= 3 && !strcmp(what, "set")) {
        if (n == 3 && SUB("brightness") && number(a[2], 1000, &x)) return DO("SetBrightness", "u", (unsigned)x);
        if (n == 3 && SUB("keypad-light") && onoff(a[2], &on)) return DO("SetKeypadLight", "b", on);
        if (n == 3 && SUB("torch") && onoff(a[2], &on)) return DO("SetTorch", "b", on);
        if (n == 3 && SUB("mic-mute") && onoff(a[2], &on)) return DO("MicMute", "b", on);
        if (n == 4 && SUB("volume") && number(a[3], 1000, &x)) return DO("SetVolume", "su", a[2], (unsigned)x);
        if (n == 4 && SUB("radio") && onoff(a[3], &on)) return DO("SetRadio", "sb", a[2], on);
        if (n == 3 && SUB("clock") && !strcmp(a[2], "networks")) return DO("SetTime", "x", (int64_t)0);
        if (n == 3 && SUB("clock") && !strcmp(a[2], "by-hand")) return DO("SetTime", "x", (int64_t)time(NULL));
    }
    if (IS(2, "wifi") && SUB("scan")) return DO("WifiScan", "");
    if (IS(2, "wifi") && SUB("list")) return print_list(true);
    if (IS(3, "wifi") && SUB("join")) return with_password("WifiJoin", a[2]);
    if (IS(3, "wifi") && SUB("forget")) return DO("WifiForget", "s", a[2]);
    if (IS(2, "bluetooth") && SUB("list")) return print_list(false);
    if (IS(3, "bluetooth")) {
        if (SUB("scan") && onoff(a[2], &on)) return DO("BluetoothScan", "b", on);
        if (SUB("pair")) return DO("BluetoothPair", "s", a[2]);
        if (SUB("connect")) return DO("BluetoothConnect", "sb", a[2], 1);
        if (SUB("disconnect")) return DO("BluetoothConnect", "sb", a[2], 0);
        if (SUB("forget")) return DO("BluetoothForget", "s", a[2]);
    }
    fputs(usage, stderr);
    return 2;
}

int cli(int argc, char **argv)
{
    if (argc < 2) {
        fputs(usage, stderr);
        return 2;
    }
    int rc = sd_bus_open_system(&bus);
    if (rc < 0) return fail(rc, NULL);
    rc = run(argc - 1, argv + 1);
    sd_bus_flush_close_unref(bus);
    return rc;
}
