// Commands that only change what's saved. Each is on the flash before its reply.
#include "service.h"

static int saved(sd_bus_message *m, struct service *s, sd_bus_error *error, bool ok, unsigned tables)
{
    if (!ok) return refuse(error, PHONE_ERROR_STORE);
    records_changed(s, tables);
    return done(m, 0);
}

// Names and text arrive as valid UTF-8. sd-bus saw to that.
int contact_save(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    struct contact c;
    const char *name, *number;
    int r = sd_bus_message_read(m, "xss", &c.id, &name, &number);
    if (r < 0) return r;
    if (c.id < 0 || !*name || strlen(name) >= sizeof c.name || !*number || strlen(number) >= sizeof c.number)
        return refuse(error, INVALID);
    strcpy(c.name, name);
    strcpy(c.number, number);
    return saved(m, s, error, records_contact_save(&s->records, &c), RECORDS_PEOPLE);
}

int contact_delete(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    int64_t id;
    int r = sd_bus_message_read(m, "x", &id);
    return r < 0 ? r : saved(m, s, error, records_contact_delete(&s->records, id), RECORDS_PEOPLE);
}

int text_delete(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    int64_t id;
    int r = sd_bus_message_read(m, "x", &id);
    return r < 0 ? r : saved(m, s, error, records_text_delete(&s->records, id), RECORDS_TEXTS);
}

int draft_save(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    const char *number, *text;
    int r = sd_bus_message_read(m, "ss", &number, &text);
    if (r < 0) return r;
    if (!*number || strlen(number) >= PHONE_NUMBER || strlen(text) >= PHONE_TEXT) return refuse(error, INVALID);
    return saved(m, s, error, records_draft_save(&s->records, number, text, wall_ms()), RECORDS_TEXTS);
}

int conversation_read(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    const char *number;
    int r = sd_bus_message_read(m, "s", &number);
    return r < 0 ? r : saved(m, s, error, records_conversation_read(&s->records, number), RECORDS_TEXTS);
}

int conversation_delete(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    const char *number;
    int r = sd_bus_message_read(m, "s", &number);
    return r < 0 ? r : saved(m, s, error, records_conversation_delete(&s->records, number), RECORDS_TEXTS);
}

int log_seen(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    int64_t id;
    int r = sd_bus_message_read(m, "x", &id);
    return r < 0 ? r : saved(m, s, error, records_calls_seen(&s->records, id), RECORDS_LOG);
}

int log_delete(sd_bus_message *m, void *data, sd_bus_error *error)
{
    struct service *s = data;
    int64_t id;
    int r = sd_bus_message_read(m, "x", &id);
    return r < 0 ? r : saved(m, s, error, records_call_delete(&s->records, id), RECORDS_LOG);
}
