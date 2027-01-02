/* Plays the phone's modem behind a real kernel's QRTR sockets, by way of
 * /dev/qrtr-tun: a service for places that is always sure of the same one.
 * While /tmp/deaf exists it reads nothing, as a modem that hangs. */
#include <endian.h>
#include <fcntl.h>
#include <linux/qrtr.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

enum { MODEM = 0, PHONE = 1, LOC = 0x10, PORT = 54 };
enum { START = 0x22, STOP = 0x23, PLACE = 0x24, SKY = 0x25, RESPONSE = 2, INDICATION = 4 };

struct head { uint32_t version, type, from_node, from_port, confirm, size, to_node, to_port; };
static int tun;

static void post(uint32_t type, uint32_t from, uint32_t to, const void *data, size_t size)
{
    uint8_t out[512] = {0};
    struct head h = {1, type, MODEM, from, 0, (uint32_t)size, PHONE, to};
    memcpy(out, &h, sizeof h);
    memcpy(out + sizeof h, data, size);
    if (write(tun, out, sizeof h + ((size + 3) & ~(size_t)3)) < 0) _exit(1);
}

struct message { uint8_t bytes[400]; size_t size; };

static void add(struct message *m, uint8_t type, const void *value, size_t size)
{
    uint8_t *at = m->bytes + 7 + m->size;
    at[0] = type, at[1] = (uint8_t)size, at[2] = 0;
    memcpy(at + 3, value, size);
    m->size += 3 + size;
}

static void tell(struct message *m, uint8_t kind, uint16_t number, uint16_t id, uint32_t to)
{
    uint16_t head[3] = {number, id, (uint16_t)m->size};
    m->bytes[0] = kind;
    memcpy(m->bytes + 1, head, sizeof head);
    post(QRTR_TYPE_DATA, PORT, to, m->bytes, 7 + m->size);
}

static void place(uint32_t to)
{
    struct __attribute__((packed)) {
        uint8_t count;
        uint32_t valid, system; uint16_t id; uint8_t health; uint32_t status; uint8_t orbits; float up, round, loud;
    } one = {1, 0xff, 1, 7, 1, 2, 0, 45, 90, 41};
    struct message sky = {0}, at = {0};
    add(&sky, 0x01, &(uint8_t){0}, 1);
    add(&sky, 0x10, &one, sizeof one);
    tell(&sky, INDICATION, 1, SKY, to);
    add(&at, 0x01, &(uint32_t){0}, 4);
    add(&at, 0x10, &(double){-10.25}, 8);
    add(&at, 0x11, &(double){20.5}, 8);
    add(&at, 0x12, &(float){4}, 4);
    add(&at, 0x16, &(uint8_t){68}, 1);
    add(&at, 0x23, &(uint32_t){1}, 4);
    tell(&at, INDICATION, 2, PLACE, to);
}

int main(void)
{
    struct qrtr_ctrl_pkt hello = {.cmd = QRTR_TYPE_HELLO}, new = {.cmd = QRTR_TYPE_NEW_SERVER, .server = {LOC, 2, MODEM, PORT}};
    uint32_t who = 0;
    if ((tun = open("/dev/qrtr-tun", O_RDWR | O_CLOEXEC)) < 0) return 1;
    post(QRTR_TYPE_HELLO, QRTR_PORT_CTRL, QRTR_PORT_CTRL, &hello, sizeof hello);
    post(QRTR_TYPE_NEW_SERVER, QRTR_PORT_CTRL, QRTR_PORT_CTRL, &new, sizeof new);
    for (;;) {
        uint8_t in[4096];
        struct head h;
        uint16_t qmi[3];
        struct pollfd ready = {tun, POLLIN, 0};
        int n = poll(&ready, 1, 1000);
        if (!access("/tmp/deaf", F_OK)) { usleep(100000); continue; }
        if (n <= 0) {
            if (who) place(who);
            continue;
        }
        if (read(tun, in, sizeof in) < (ssize_t)(sizeof h + 7)) continue;
        memcpy(&h, in, sizeof h);
        if (h.type == QRTR_TYPE_DEL_CLIENT) who = 0;
        if (h.type != QRTR_TYPE_DATA || h.to_port != PORT) continue;
        if (h.confirm) {
            struct qrtr_ctrl_pkt more = {.cmd = QRTR_TYPE_RESUME_TX, .client = {MODEM, PORT}};
            post(QRTR_TYPE_RESUME_TX, PORT, h.from_port, &more, sizeof more);
        }
        memcpy(qmi, in + sizeof h + 1, sizeof qmi);
        struct message good = {0};
        add(&good, 0x02, &(uint32_t){0}, 4);
        tell(&good, RESPONSE, qmi[0], qmi[1], h.from_port);
        if (qmi[1] == START) who = h.from_port;
        if (qmi[1] == STOP) who = 0;
    }
}
