#define _GNU_SOURCE
#include "sync.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The number of an answer. It may have several lines.
static int answer(struct wire *w)
{
    for (;;) {
        char line[8];
        size_t n = 0;
        int c;
        while ((c = wire_byte(w)) >= 0 && c != '\n') if (n < sizeof line - 1) line[n++] = (char)c;
        line[n] = 0;
        if (c < 0 || n < 3) return 0;
        if (line[3] != '-') return atoi(line);
    }
}

static enum smtp_result refused(int code) { return code >= 500 ? SMTP_NEVER : SMTP_LATER; }

static enum smtp_result talk(struct wire *w, const char *user, const char *password, const char *from,
                             const char *to, const char *mail, size_t size)
{
    int code = answer(w);
    if (code != 220) return SMTP_LATER;
    // The name of a phone means nothing to anybody, and its address is nobody's business.
    if (!wire_say(w, "EHLO [127.0.0.1]") || (code = answer(w)) != 250) return refused(code);
    struct text plain = {0};
    text_add(&plain, "", 1);
    text_put(&plain, user);
    text_add(&plain, "", 1);
    text_put(&plain, password);
    struct text coded = {0};
    mime_encode(&coded, plain.data, plain.size, 0);
    bool sent = !coded.bad && wire_say(w, "AUTH PLAIN %s", coded.data);
    if (plain.data) explicit_bzero(plain.data, plain.size);
    if (coded.data) explicit_bzero(coded.data, coded.size);
    text_free(&plain);
    text_free(&coded);
    if (!sent) return SMTP_LATER;
    code = answer(w);
    if (code != 235) return code == 535 || code == 534 || code == 530 ? SMTP_SIGN_IN : refused(code);
    if (!mail) return SMTP_SENT;

    if (!wire_say(w, "MAIL FROM:<%s>", from) || (code = answer(w)) != 250) return refused(code);
    char address[256];
    for (int i = 0; mime_address(to, i, NULL, 0, address, sizeof address); ++i)
        if (!wire_say(w, "RCPT TO:<%s>", address) || ((code = answer(w)) != 250 && code != 251)) return refused(code);
    if (!wire_say(w, "DATA") || (code = answer(w)) != 354) return refused(code);
    for (size_t i = 0; i < size;) {
        const char *end = memchr(mail + i, '\n', size - i);
        size_t n = end ? (size_t)(end - mail) + 1 - i : size - i;
        if (mail[i] == '.' && !wire_send(w, ".", 1)) return SMTP_LATER;
        if (!wire_send(w, mail + i, n)) return SMTP_LATER;
        i += n;
    }
    // From here on it may have gone out even if nobody says so.
    if (!wire_say(w, ".")) return SMTP_UNSURE;
    code = answer(w);
    return !code ? SMTP_UNSURE : code == 250 ? SMTP_SENT : refused(code);
}

enum smtp_result smtp_send(const char *server, const char *user, const char *password, const char *from,
                           const char *to, const char *mail, size_t size)
{
    // One of them may have come with an invitation, and they are put into the commands as they are.
    char address[256];
    int people = 0;
    for (; mail && mime_address(to, people, NULL, 0, address, sizeof address); ++people) if (!mime_mailbox(address)) return SMTP_NEVER;
    if (mail && !people) return SMTP_NEVER;
    struct wire *w = malloc(sizeof *w);
    if (!w) return SMTP_LATER;
    enum smtp_result did = wire_open(w, server, 465) ? talk(w, user, password, from, to, mail, size) : SMTP_LATER;
    if (w->curl && did != SMTP_UNSURE) wire_say(w, "QUIT");
    wire_close(w);
    free(w);
    return did;
}
