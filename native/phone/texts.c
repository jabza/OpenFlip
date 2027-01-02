// Texts. ModemManager joins the parts of a long one and keeps it until it's
// told to delete it. That happens only once the text is saved here. So one
// that came while this service was down, or couldn't save, is still there.
#include "service.h"
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

enum { MM_RECEIVED = 3 };                                            // MMSmsState
enum { PDU_DELIVER = 1, PDU_STATUS_REPORT = 3, PDU_CDMA_DELIVER = 32 }; // MMSmsPduType
enum { PLACES = sizeof((struct service *)0)->outbox / sizeof(int64_t) };
#define PATHS ROOT "/SMS/"

bool texts_busy(const struct service *s) { return s->text_asked || *s->outbox; }

// Receiving: all of the modem's texts, one after another, by rising number.

static int deleted(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)m, (void)error;
    struct service *s = data;
    s->text_asked = sd_bus_slot_unref(s->text_asked);
    texts_scan(s);
    return 0;
}

// True if the modem's copy isn't needed any more.
static bool keep(struct service *s, unsigned kind, const char *number, const char *text, const char *time,
                 unsigned reference, unsigned delivery)
{
    if (kind == PDU_STATUS_REPORT) {
        // 32 to 63 mean that the network goes on trying.
        if (delivery >= 32 && delivery < 64) return true;
        enum sms_state state = delivery < 32 ? SMS_DELIVERED : SMS_FAILED;
        if (!records_text_report(&s->records, number, reference, state)) return true;
        records_changed(s, RECORDS_TEXTS);
        if (state == SMS_FAILED) event(s, PHONE_SMS_NOT_SENT, number, "");
        return true;
    }
    int offset;
    int64_t when = read_time(time, &offset);
    enum records_received result = records_text_received(&s->records, number, text, when ? when : wall_ms());
    if (result == RECEIVED_NOW) {
        records_changed(s, RECORDS_TEXTS);
        event(s, PHONE_SMS_ARRIVED, number, text);
    }
    return result != RECEIVED_LOST;
}

static int opened(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    unsigned state = 0, kind = 0, reference = 0, delivery = 0;
    const char *number = "", *text = "", *time = "";
    const struct field fields[] = {
        {"State", "u", &state}, {"PduType", "u", &kind}, {"Number", "s", &number}, {"Text", "s", &text},
        {"Timestamp", "s", &time}, {"MessageReference", "u", &reference}, {"DeliveryState", "u", &delivery}, {0}
    };
    s->text_asked = sd_bus_slot_unref(s->text_asked);
    // One that still lacks a part gets a signal when it's whole. What the owner
    // once saved on the SIM from another phone stays there.
    bool ours = !failed(m) && read_fields(m, fields) >= 0 && state == MM_RECEIVED &&
                (kind == PDU_DELIVER || kind == PDU_CDMA_DELIVER || kind == PDU_STATUS_REPORT);
    if (ours && keep(s, kind, number, text, time, reference, delivery)) {
        char path[64];
        snprintf(path, sizeof path, PATHS "%" PRId64, s->text_next - 1);
        if (ask(s, &s->text_asked, s->modem, MESSAGING, "Delete", deleted, s, 20, "o", path) >= 0) return 0;
    }
    texts_scan(s);
    return 0;
}

static int listed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    const char *path;
    int64_t next = INT64_MAX;
    s->text_asked = sd_bus_slot_unref(s->text_asked);
    if (!failed(m) && sd_bus_message_enter_container(m, 'v', "ao") > 0 &&
        sd_bus_message_enter_container(m, 'a', "o") > 0)
        while (sd_bus_message_read(m, "o", &path) > 0) {
            if (strncmp(path, PATHS, strlen(PATHS))) continue;
            int64_t number = strtoll(path + strlen(PATHS), NULL, 10);
            if (number >= s->text_next && number < next) next = number;
        }
    if (next < INT64_MAX) {
        char one[64];
        snprintf(one, sizeof one, PATHS "%" PRId64, next);
        s->text_next = next + 1;
        if (GET_ALL(s, &s->text_asked, one, SMS, opened, s) >= 0) return 0;
    }
    // The end. What's left over gets another look after the next signal.
    s->text_next = 0;
    if (s->text_again) texts_scan(s);
    return 0;
}

void texts_scan(struct service *s)
{
    if (s->text_asked) return;
    if (!s->text_next) s->text_again = false;
    GET(s, &s->text_asked, s->modem, MESSAGING, "Messages", listed, s);
}

int text_changed(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)m, (void)error;
    struct service *s = data;
    s->text_again = true;
    texts_scan(s);
    return 0;
}

// Sending, one after another. Each is tried once. A text that failed waits for
// the owner to send it again.

static void send_next(struct service *s);

static void sent(struct service *s, enum sms_state state, unsigned reference)
{
    int64_t id = *s->outbox;
    char number[PHONE_NUMBER];
    memmove(s->outbox, s->outbox + 1, sizeof s->outbox - sizeof *s->outbox);
    s->outbox[PLACES - 1] = 0;
    if (*s->outgoing) ask(s, NULL, s->modem, MESSAGING, "Delete", NULL, NULL, 0, "o", s->outgoing);
    *s->outgoing = 0;
    records_text_result(&s->records, id, state, reference);
    records_changed(s, RECORDS_TEXTS);
    char *text = state == SMS_FAILED ? records_text_outgoing(&s->records, id, number) : NULL;
    if (text) event(s, PHONE_SMS_NOT_SENT, number, text);
    free(text);
    send_next(s);
}

static int referred(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    unsigned reference;
    s->send_asked = sd_bus_slot_unref(s->send_asked);
    // Without a reference no delivery report can be matched to it.
    if (failed(m) || sd_bus_message_read(m, "v", "u", &reference) <= 0) reference = UINT_MAX;
    sent(s, SMS_SENT, reference);
    return 0;
}

static int accepted(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    s->send_asked = sd_bus_slot_unref(s->send_asked);
    if (failed(m)) sent(s, SMS_FAILED, UINT_MAX);
    else if (GET(s, &s->send_asked, s->outgoing, SMS, "MessageReference", referred, s) < 0)
        sent(s, SMS_SENT, UINT_MAX);
    return 0;
}

static int created(sd_bus_message *m, void *data, sd_bus_error *error)
{
    (void)error;
    struct service *s = data;
    const char *path;
    s->send_asked = sd_bus_slot_unref(s->send_asked);
    if (!failed(m) && sd_bus_message_read(m, "o", &path) > 0 && strlen(path) < sizeof s->outgoing) {
        strcpy(s->outgoing, path);
        // Each part of a long text may take the network many seconds.
        if (ask(s, &s->send_asked, path, SMS, "Send", accepted, s, 300, "") >= 0) return 0;
    }
    sent(s, SMS_FAILED, UINT_MAX);
    return 0;
}

static void send_next(struct service *s)
{
    if (s->send_asked || !*s->outbox) return;
    char number[PHONE_NUMBER];
    char *text = records_text_outgoing(&s->records, *s->outbox, number);
    int r = -1;
    if (text && s->radio && s->current.modem == PHONE_MODEM_ENABLED)
        r = ask(s, &s->send_asked, s->modem, MESSAGING, "Create", created, s, 20, "a{sv}", 3,
                "number", "s", number, "text", "s", text, "delivery-report-request", "b", true);
    free(text);
    if (r < 0) sent(s, SMS_FAILED, UINT_MAX);
}

static void queue(struct service *s, int64_t id)
{
    int n = 0;
    while (s->outbox[n]) ++n;
    s->outbox[n] = id;
    records_changed(s, RECORDS_TEXTS);
    send_next(s);
}

int text_send(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    const char *to, *text;
    char number[PHONE_NUMBER];
    int r = sd_bus_message_read(m, "ss", &to, &text);
    if (r < 0) return r;
    if (!phone_dialable(to, number) || !*text || strlen(text) >= PHONE_TEXT) return refuse(error, INVALID);
    if (!s->radio) return refuse(error, PHONE_ERROR_OFF);
    bool full = s->outbox[PLACES - 1];
    int64_t id = full ? 0 : records_text_send(&s->records, number, text, wall_ms());
    if (!id) {
        event(s, PHONE_SMS_NOT_SENT, number, text);
        return refuse(error, full ? PHONE_ERROR_BUSY : PHONE_ERROR_STORE);
    }
    queue(s, id);
    return done(m, 0);
}

int text_retry(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    int64_t id;
    int r = sd_bus_message_read(m, "x", &id);
    if (r < 0) return r;
    if (!s->radio) return refuse(error, PHONE_ERROR_OFF);
    if (s->outbox[PLACES - 1]) return refuse(error, PHONE_ERROR_BUSY);
    if (!records_text_retry(&s->records, id)) return refuse(error, INVALID);
    queue(s, id);
    return done(m, 0);
}

void texts_lost(struct service *s)
{
    s->text_asked = sd_bus_slot_unref(s->text_asked);
    s->text_next = 0;
    s->text_again = false;
    s->send_asked = sd_bus_slot_unref(s->send_asked);
    *s->outgoing = 0;
    // Each one fails at once without a modem.
    if (*s->outbox) sent(s, SMS_FAILED, UINT_MAX);
}
