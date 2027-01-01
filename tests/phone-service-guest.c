// Test-image client only. Verify the real system-bus sender, never a fixture PID.
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <systemd/sd-bus.h>
#include <unistd.h>

#define DBUS "org.freedesktop.DBus"
#define BUS_PATH "/org/freedesktop/DBus"
#define PHONE "org.openflip.Phone1"
#define PATH "/org/openflip/Phone1"
#define MM "org.freedesktop.ModemManager1"
#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "OPENFLIP_PHONE_GUEST_FAIL line=%d\n", __LINE__); return 1; \
} } while (0)

static bool credentials(unsigned pid)
{
    // Linux 6.18 reports real, effective, saved and filesystem IDs in this order.
    const char *expected[] = {
        "Name:\topenflip-phone\n",
        "Uid:\t989\t989\t989\t989\n", "Gid:\t989\t989\t989\t989\n",
        "CapInh:\t0000000000000000\n", "CapPrm:\t0000000000000000\n",
        "CapEff:\t0000000000000000\n", "CapBnd:\t0000000000000000\n",
        "CapAmb:\t0000000000000000\n", "NoNewPrivs:\t1\n"
    };
    char path[64], line[256];
    snprintf(path, sizeof path, "/proc/%u/status", pid);
    FILE *fp = fopen(path, "r");
    if (!fp) return false;
    size_t count = sizeof expected / sizeof expected[0];
    unsigned found = 0;
    while (fgets(line, sizeof line, fp))
        for (size_t i = 0; i < count; ++i)
            if (!strcmp(line, expected[i])) found |= 1u << i;
    fclose(fp);
    return found == (1u << count) - 1;
}

static bool no_modem(sd_bus *bus)
{
    sd_bus_message *reply = NULL;
    int present = 1;
    int r = sd_bus_call_method(bus, DBUS, BUS_PATH, DBUS, "NameHasOwner", NULL, &reply, "s", MM);
    bool ok = r >= 0 && sd_bus_message_read(reply, "b", &present) > 0 && !present;
    sd_bus_message_unref(reply);
    return ok;
}

static bool lookup(sd_bus *bus, const char *method, const char *owner, unsigned *value)
{
    sd_bus_message *reply = NULL;
    int r = sd_bus_call_method(bus, DBUS, BUS_PATH, DBUS, method, NULL, &reply, "s", owner);
    bool ok = r >= 0 && sd_bus_message_read(reply, "u", value) > 0;
    sd_bus_message_unref(reply);
    return ok;
}

// This runs as the shell does: root, no capabilities, and the service's group.
static bool opens(int flags, int error)
{
    int fd = open("/var/lib/openflip-phone/records.db", flags);
    if (fd < 0) return error && errno == error;
    close(fd);
    return !error;
}

static bool private_records(void)
{
    struct stat s;
    return opens(O_RDONLY, 0) && opens(O_RDWR, EACCES) &&
        !stat("/var/lib/openflip-phone/records.db", &s) && s.st_uid == 989 && (s.st_mode & 0777) == 0640 &&
        !stat("/var/lib/openflip-phone", &s) && s.st_gid == 989 && (s.st_mode & 0777) == 0750;
}

int main(int argc, char **argv)
{
    // Refuse to contact a bus unless running inside the dedicated virt image.
    char board[64] = {0};
    FILE *fp = fopen("/sys/firmware/devicetree/base/compatible", "r");
    CHECK(fp && fread(board, 1, sizeof board - 1, fp) && !strcmp(board, "linux,dummy-virt"));
    fclose(fp);
    CHECK(argc == 2 && !access("/etc/openflip-phone-test", F_OK));
    bool denied = !strcmp(argv[1], "--denied");
    CHECK((denied && getuid() == 990) || (!strcmp(argv[1], "--status") && getuid() == 0));
    sd_bus *bus = NULL;
    sd_bus_message *reply = NULL;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    CHECK(sd_bus_open_system(&bus) >= 0);
    CHECK(sd_bus_set_method_call_timeout(bus, 3000000) >= 0);
    CHECK(no_modem(bus));
    int r = sd_bus_call_method(bus, PHONE, PATH, PHONE, "GetStatus", &error, &reply, "");
    if (denied) {
        CHECK(r < 0 && sd_bus_error_has_name(&error, SD_BUS_ERROR_ACCESS_DENIED));
        CHECK(opens(O_RDONLY, EACCES));
        puts("OPENFLIP_PHONE_DENIED_OK uid=990");
    } else {
        int active, modem, sim, registration, signal;
        unsigned pid, uid;
        CHECK(r >= 0 && sd_bus_message_has_signature(reply, "biiii") > 0);
        CHECK(sd_bus_message_read(reply, "biiii", &active, &modem, &sim, &registration, &signal) > 0);
        CHECK(!active && modem == -1 && sim == -1 && registration == -1 && signal == -1);
        const char *sender = sd_bus_message_get_sender(reply);
        CHECK(sender && *sender == ':');
        CHECK(lookup(bus, "GetConnectionUnixUser", sender, &uid) && uid == 989);
        CHECK(lookup(bus, "GetConnectionUnixProcessID", sender, &pid) && pid > 1);
        CHECK(credentials(pid) && no_modem(bus));
        printf("OPENFLIP_PHONE_CREDENTIALS_OK pid=%u uid=%u gid=989 caps=0 no_new_privs=1\n", pid, uid);
        puts("OPENFLIP_PHONE_OFFLINE_OK mm_owner=0 status=false,-1,-1,-1,-1");
        CHECK(sd_bus_call_method(bus, PHONE, PATH, PHONE, "SaveContact", NULL, NULL, "xss",
                                 (int64_t)0, "Test", "0123456") >= 0);
        CHECK(sd_bus_call_method(bus, PHONE, PATH, PHONE, "Dial", &error, NULL, "s", "0123456") < 0 &&
              sd_bus_error_has_name(&error, PHONE ".Error.RadioOff"));
        CHECK(private_records());
        puts("OPENFLIP_PHONE_RECORDS_OK mode=0640 writer=989");
    }
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    sd_bus_flush_close_unref(bus);
    return 0;
}
