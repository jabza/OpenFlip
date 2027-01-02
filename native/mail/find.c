#define _GNU_SOURCE
#include "find.h"
#include "text.h"
#include <expat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct finding {
    XML_Parser parser;
    enum { OUTSIDE, INCOMING, OUTGOING } in;
    char host[64], port[8], socket[16], user[MAIL_ADDRESS], *to;
    size_t room;
    struct mail_servers *out;
};

static void XMLCALL opened(void *ctx, const XML_Char *name, const XML_Char **values)
{
    struct finding *f = ctx;
    bool imap = false;
    for (; *values; values += 2) imap |= !strcmp(values[0], "type") && !strcmp(values[1], "imap");
    f->to = NULL;
    if (!strcmp(name, "incomingServer") || !strcmp(name, "outgoingServer")) {
        f->in = !strcmp(name, "outgoingServer") ? OUTGOING : imap ? INCOMING : OUTSIDE;
        *f->host = *f->port = *f->socket = *f->user = 0;
    } else if (f->in == OUTSIDE) return;
#define INTO(tag, field) else if (!strcmp(name, tag)) f->to = f->field, f->room = sizeof f->field
    INTO("hostname", host);
    INTO("port", port);
    INTO("socketType", socket);
    INTO("username", user);
}
static void XMLCALL words(void *ctx, const XML_Char *s, int n)
{
    struct finding *f = ctx;
    if (f->to && strlen(f->to) + (size_t)n < f->room) strncat(f->to, s, (size_t)n);
}
static void XMLCALL closed(void *ctx, const XML_Char *name)
{
    struct finding *f = ctx;
    f->to = NULL;
    if (strcmp(name, "incomingServer") && strcmp(name, "outgoingServer")) return;
    // Only what is encrypted from the first byte on.
    char *server = f->in == INCOMING ? f->out->imap : f->out->smtp;
    if (f->in != OUTSIDE && !*server && !strcmp(f->socket, "SSL") && *f->host && atoi(f->port) > 0) {
        snprintf(server, sizeof f->out->imap, atoi(f->port) == (f->in == INCOMING ? 993 : 465) ? "%.57s" : "%.57s:%d", f->host, atoi(f->port) & 0xffff);
        if (f->in == INCOMING) COPY(f->out->user, f->user);
    }
    f->in = OUTSIDE;
}
static void XMLCALL declares(void *ctx, const XML_Char *name, const XML_Char *system, const XML_Char *public, int inside)
{
    (void)name, (void)system, (void)public, (void)inside;
    XML_StopParser(((struct finding *)ctx)->parser, XML_FALSE);
}
static bool piece(void *ctx, const char *bytes, size_t size) { return XML_Parse(((struct finding *)ctx)->parser, bytes, (int)size, 0) == XML_STATUS_OK; }

static bool look(struct web *w, const char *url, struct mail_servers *out)
{
    struct finding f = { .out = out, .parser = XML_ParserCreate(NULL) };
    if (!f.parser) return false;
    XML_SetUserData(f.parser, &f);
    XML_SetElementHandler(f.parser, opened, closed);
    XML_SetCharacterDataHandler(f.parser, words);
    XML_SetStartDoctypeDeclHandler(f.parser, declares);
    web_do(w, "GET", url, NULL, NULL, NULL, NULL, 0, piece, &f);
    XML_ParserFree(f.parser);
    return *out->imap && *out->smtp;
}

enum mail_trouble find_servers(struct web *w, const char *address, struct mail_servers *out)
{
    const char *at = strrchr(address, '@');
    char url[200];
    *out = (struct mail_servers){0};
    if (!at || !at[1] || strspn(at + 1, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != strlen(at + 1)) return MAIL_REFUSED;
    snprintf(url, sizeof url, "https://autoconfig.%s/mail/config-v1.1.xml", at + 1);
    if (!look(w, url, out)) {
        *out = (struct mail_servers){0};
        snprintf(url, sizeof url, "https://autoconfig.thunderbird.net/v1.1/%s", at + 1);
        if (!look(w, url, out)) return w->status ? MAIL_REFUSED : MAIL_OFFLINE;
    }
    char user[MAIL_ADDRESS];
    COPY(user, out->user);
    if (!strcmp(user, "%EMAILLOCALPART%")) snprintf(out->user, sizeof out->user, "%.*s", (int)(at - address), address);
    else COPY(out->user, address);
    return MAIL_FINE;
}
