/* One frame for the temporary TA-1168 voltage comparison. The existing
 * display helper owns framebuffer conversion. No sysfs or USB control. */
#define _GNU_SOURCE
#include "../power.h"
#include <fcntl.h>
#include <linux/magic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/statfs.h>
#include <unistd.h>

enum { WIDTH = 240, HEIGHT = 320, WHITE = 0xffff, MINT = 0x56f6, RED = 0xfa89 };
static uint16_t frame[HEIGHT][WIDTH];
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "RGB565 requires little endian");

/* OpenFlip's browser.h column font, plus lowercase m for millivolts. */
static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.m";
static const uint8_t glyphs[][5] = {
    {126,9,9,9,126}, {127,73,73,73,54}, {62,65,65,65,34}, {127,65,65,34,28},
    {127,73,73,73,65}, {127,9,9,9,1}, {62,65,73,73,122}, {127,8,8,8,127},
    {65,65,127,65,65}, {32,64,65,63,1}, {127,8,20,34,65}, {127,64,64,64,64},
    {127,2,12,2,127}, {127,4,8,16,127}, {62,65,65,65,62}, {127,9,9,9,6},
    {62,65,81,33,94}, {127,9,25,41,70}, {38,73,73,73,50}, {1,1,127,1,1},
    {63,64,64,64,63}, {31,32,64,32,31}, {127,32,24,32,127}, {99,20,8,20,99},
    {3,4,120,4,3}, {97,81,73,69,67},
    {62,81,73,69,62}, {0,66,127,64,0}, {66,97,81,73,70}, {34,65,73,73,54},
    {24,20,18,127,16}, {39,69,69,69,57}, {60,74,73,73,48}, {1,113,9,5,3},
    {54,73,73,73,54}, {6,73,73,41,30}, {0,96,96,0,0}, {124,4,24,4,120}
};
_Static_assert(sizeof glyphs / sizeof glyphs[0] == sizeof alphabet - 1, "Font mismatch");

static void text(unsigned left, unsigned top, unsigned size, uint16_t color, const char *s)
{
    for (; *s; ++s, left += 6 * size) {
        const char *p = strchr(alphabet, *s);
        if (!p || left + 5 * size > WIDTH || top + 7 * size > HEIGHT) continue;
        for (unsigned x = 0; x < 5 * size; ++x)
            for (unsigned y = 0; y < 7 * size; ++y)
                if (glyphs[p - alphabet][x / size] & (1u << (y / size)))
                    frame[top + y][left + x] = color;
    }
}

static bool parse(const char *s, int values[5])
{
    static const char prefix[] = "OPENFLIP_VADC ";
    if (strncmp(s, prefix, sizeof prefix - 1)) return false;
    s += sizeof prefix - 1;
    for (int i = 0; i < 4; ++i) {
        if (i && *s++ != ' ') return false;
        int n = 0;
        for (int j = 0; j < (i ? 5 : 7); ++j) {
            if (*s < '0' || *s > '9') return false;
            n = n * 10 + *s++ - '0';
        }
        if (i && (n <= 0x6000 || n >= 0xa800)) return false;
        values[i] = n;
    }
    if (*s && strcmp(s, "\n")) return false;
    int uv = values[0], vb = values[1], lo = values[2], hi = values[3];
    if (uv < BATTERY_MIN_UV || uv > BATTERY_MAX_UV || uv % 300 || lo >= hi || vb <= lo) return false;
    // Same absolute reference and divider as scripts/compare-battery.py.
    int64_t direct = 3 * (625000 + (int64_t)(vb - lo) * 625000 / (hi - lo));
    if (direct < BATTERY_MIN_UV || direct > BATTERY_MAX_UV) return false;
    values[4] = (int)direct;
    return true;
}

static void voltage(unsigned y, const char *label, int uv)
{
    char value[16];
    int tenths = (uv + 50) / 100;
    snprintf(value, sizeof value, "%d.%d", tenths / 10, tenths % 10);
    text(14, y + 7, 2, MINT, label);
    text(76, y, 3, WHITE, value);
    text(202, y + 7, 2, WHITE, "mV");
}

static void auxiliary(unsigned y, const char *label, int uv)
{
    text(14, y, 2, MINT, label);
    if (!uv) {
        text(119, y, 2, WHITE, "NA");
        return;
    }
    char value[20];
    int tenths = (uv + 50) / 100;
    snprintf(value, sizeof value, "%d.%d mV", tenths / 10, tenths % 10);
    text(119, y, 2, WHITE, value);
}

static bool render(const char *arg, const char *detail)
{
    memset(frame, 0, sizeof frame);
    text(14, 14, 2, MINT, "OPENFLIP");
    if (!strcmp(arg, "unplug")) {
        text(32, 119, 3, WHITE, "DISCONNECT");
        text(69, 158, 6, MINT, "USB");
    } else if (!strcmp(arg, "start")) {
        text(14, 122, 4, WHITE, "USB OFF");
        text(14, 175, 2, MINT, "CHECKING SENSORS");
    } else if (!strcmp(arg, "stop")) {
        text(14, 100, 4, RED, "STOP TEST");
        int uv;
        char tail;
        if (sscanf(detail, "range %7d%c", &uv, &tail) == 1 && uv > 0 &&
            (uv < BATTERY_MIN_UV || uv > BATTERY_MAX_UV)) {
            voltage(192, "BMS", uv);
            detail = "range";
        }
        const char *message = !strcmp(detail, "adc") ? "VADC UNAVAILABLE" :
            !strcmp(detail, "bms") ? "BMS UNAVAILABLE" :
            !strcmp(detail, "range") ? "VOLTAGE LIMIT" :
            !strcmp(detail, "usb") ? "USB UNKNOWN" :
            !strcmp(detail, "cable") ? "USB CONNECTED" : "SAMPLE CHANGED";
        text(14, 161, 2, WHITE, message);
        text(14, 248, 2, MINT, "LEAVE UNPLUGGED");
    } else {
        int v[5], prev[5], ocv = 0, limit = 0, elapsed = 0, end = 0;
        if (!parse(arg, v)) return false;
        char state[8] = "initial";
        if (*detail && (sscanf(detail, "%7s %7d %7d %3d%n", state, &ocv, &limit,
                               &elapsed, &end) != 4 || ocv < 0 || limit < 0 ||
                        elapsed < 0 || elapsed >= 120)) return false;
        bool held = !strcmp(state, "changed");
        if (held) {
            if (detail[end] != ' ' || !parse(detail + end + 1, prev) || prev[0] == v[0])
                return false;
        } else if (strcmp(state, "initial") || detail[end]) return false;
        text(144, 14, 2, MINT, "USB OFF");
        voltage(37, "BMS", v[0]);
        voltage(65, "VADC", v[4]);
        // Same BMS code under the legacy scale, never a third sensor.
        voltage(93, "ALT", (int)((int64_t)(v[0] / 300) * 292969 / 1000));
        auxiliary(122, "OCV", ocv);
        auxiliary(141, "LBC SET", limit);
        if (held) {
            auxiliary(160, "PREV BMS", prev[0]);
            auxiliary(179, "PREV ADC", prev[4]);
        } else {
            text(14, 170, 2, MINT, "WAITING FOR CHANGE");
        }
        for (int x = 14; x < 226; ++x) frame[200][x] = 0x4269;
        const char *labels[] = {"VBAT RAW", "REF 625", "REF 1250"};
        for (int i = 0; i < 3; ++i) {
            char value[16];
            snprintf(value, sizeof value, "%d", v[i + 1]);
            text(14, 212 + i * 26, 2, MINT, labels[i]);
            text(139, 208 + i * 26, 3, WHITE, value);
        }
        char footer[24];
        snprintf(footer, sizeof footer, "%s %dS", held ? "BMS CHANGED" : "BMS INITIAL", elapsed);
        text(14, 293, 2, MINT, footer);
    }
    return true;
}

static int self_test(void)
{
    int v[5];
    const char *sample = "OPENFLIP_VADC 4320000 38976 30976 37376";
    if (!parse(sample, v) || v[4] != 4218750 || !render(sample, "") ||
        !render(sample, "changed 4319700 4375000 75 OPENFLIP_VADC 4319700 38975 30976 37376") ||
        !render(sample, "initial 0 0 119") || render(sample, "initial 0 0 120") ||
        render(sample, "changed 0 0 35") ||
        render(sample, "changed 0 0 35 OPENFLIP_VADC 4320000 38975 30976 37376") ||
        render(sample, "changed 0 0 extra") || !render("stop", "range 4455600") ||
        !render("start", "") || !render("unplug", "") || !render("stop", "") || render("stop!", "") ||
        render("OPENFLIP_VADC 4320000 38976 30976 37376 extra", "") ||
        render("OPENFLIP_VADC 4455600 38976 30976 37376", "") ||
        render("OPENFLIP_VADC 4320000 38976 30976 30976", "") ||
        render("OPENFLIP_VADC 4320000 39976 30976 37376", "") ||
        render("OPENFLIP_VADC 4320000 24576 30976 37376", "")) return 1;
    puts("OPENFLIP_VOLTAGE_SCREEN_OK");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 3) return 2;
    if (!strcmp(argv[1], "--self-test")) return self_test();
    if (!render(argv[1], argc == 3 ? argv[2] : "")) return 2;
#ifdef VOLTAGE_PREVIEW
    return fwrite(frame, 1, sizeof frame, stdout) == sizeof frame ? 0 : 1;
#else
    struct statfs fs;
    if (statfs("/dev", &fs) ||
        ((unsigned)fs.f_type != TMPFS_MAGIC && (unsigned)fs.f_type != RAMFS_MAGIC)) return 1;
    const char path[] = "/dev/voltage.rgb565";
    const char tmp[] = "/dev/.voltage.rgb565.new";
    int fd = open(tmp, O_WRONLY | O_CLOEXEC | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) return 1;
    bool ok = write(fd, frame, sizeof frame) == sizeof frame;
    if (close(fd) || !ok || rename(tmp, path)) {
        unlink(tmp);
        return 1;
    }
    execl("/bin/openflip-display", "openflip-display", path, (char *)NULL);
    return 1;
#endif
}
