#define _GNU_SOURCE
#include "imap.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum { MOST = 8 << 20, NODES = 200000, DEEP = 40 };

// --- reading ---

static int add_node(struct imap *m, enum node_kind kind)
{
    if (m->used >= NODES) return 0;
    if (m->used == m->room) {
        int room = m->room ? m->room * 2 : 64;
        struct node *nodes = realloc(m->nodes, (size_t)room * sizeof *nodes);
        if (!nodes) return 0;
        m->nodes = nodes;
        m->room = room;
        if (!m->used) m->nodes[m->used++] = (struct node){0}; // Place 0 means none.
    }
    m->nodes[m->used] = (struct node){ .kind = kind, .s = (char *)"" };
    return m->used++;
}

// Parses a list up to its bracket, or the line's end at the top. Returns the first node.
static int parse(struct imap *m, size_t *at, int depth)
{
    char *s = m->line.data;
    size_t size = m->line.size;
    int first = 0, last = 0;
    while (*at < size) {
        char c = s[*at];
        if (c == ' ' || c == '\r' || c == '\n' || !c) {
            ++*at;
            continue;
        }
        if (c == ')') {
            if (depth) ++*at;
            else { ++*at; continue; }
            break;
        }
        int n;
        if (c == '(') {
            ++*at;
            n = add_node(m, NODE_LIST);
            int child = depth < DEEP ? parse(m, at, depth + 1) : 0;
            if (n) m->nodes[n].child = child;
        } else if (c == '"') {
            size_t from = ++*at, to = from;
            while (*at < size && s[*at] != '"') {
                if (s[*at] == '\\' && *at + 1 < size) ++*at;
                s[to++] = s[(*at)++];
            }
            ++*at;
            n = add_node(m, NODE_STRING);
            if (n) m->nodes[n].s = s + from, m->nodes[n].size = to - from;
        } else if (c == '{') {
            size_t length = strtoul(s + *at + 1, NULL, 10);
            while (*at < size && s[*at] != '\n') ++*at;
            size_t from = *at < size ? ++*at : size;
            if (length > size - from) length = size - from;
            *at = from + length;
            n = add_node(m, NODE_STRING);
            if (n) m->nodes[n].s = s + from, m->nodes[n].size = length;
        } else {
            size_t from = *at;
            bool inside = false; // BODY[HEADER.FIELDS (DATE)] is one word.
            while (*at < size && s[*at] != '\r' && s[*at] != '\n' && (inside || !strchr(" ()\"", s[*at]))) {
                if (s[*at] == '[') inside = true;
                if (s[*at] == ']') inside = false;
                ++*at;
            }
            n = add_node(m, NODE_ATOM);
            if (n) m->nodes[n].s = s + from, m->nodes[n].size = *at - from;
        }
        if (!n) break;
        if (last) m->nodes[last].next = n;
        else first = n;
        last = n;
    }
    return first;
}

const struct node *imap_parse(struct imap *m)
{
    m->used = m->room ? 1 : 0; // The first place is taken, see add_node().
    if (!m->line.data) return NULL;
    size_t at = m->line.size > 1 && m->line.data[0] == '*' ? 1 : 0;
    // Words for people follow these, with quotes and brackets of any kind.
    char *word = m->line.data + at + strspn(m->line.data + at, " ");
    int first;
    if (!strncasecmp(word, "OK ", 3) || !strncasecmp(word, "NO ", 3) || !strncasecmp(word, "BAD ", 4) || !strncasecmp(word, "BYE ", 4)) {
        first = add_node(m, NODE_ATOM);
        if (!first) return NULL;
        size_t n = strcspn(word, " ");
        m->nodes[first].s = word;
        m->nodes[first].size = n;
        int rest = add_node(m, NODE_STRING);
        if (rest) {
            m->nodes[rest].s = word + n + 1;
            m->nodes[rest].size = strcspn(word + n + 1, "\r\n");
            m->nodes[first].next = rest;
        }
    } else first = parse(m, &at, 0);
    // What came after a word is known by now, so its end can be marked.
    for (int i = 1; i < m->used; ++i) {
        struct node *n = &m->nodes[i];
        if (n->kind == NODE_LIST) continue;
        if (n->size) n->s[n->size] = 0;
        else n->s = (char *)"";
    }
    return first ? &m->nodes[first] : NULL;
}

// One whole answer, with the pieces that come as so and so many bytes.
static bool receive(struct imap *m)
{
    m->line.size = 0;
    for (size_t from = 0;;) {
        int c = wire_byte(&m->wire);
        if (c < 0) return false;
        char byte = (char)c;
        text_add(&m->line, &byte, 1);
        if (m->line.bad || m->line.size > MOST) return wire_close(&m->wire), false;
        if (c != '\n') continue;
        const char *end = m->line.data + m->line.size - 1;
        if (end > m->line.data && end[-1] == '\r') --end;
        if (end == m->line.data || end[-1] != '}') return true;
        const char *open = end - 1;
        while (open > m->line.data + from && open[-1] >= '0' && open[-1] <= '9') --open;
        if (open <= m->line.data + from || open[-1] != '{' || open == end - 1) return true;
        size_t length = strtoul(open, NULL, 10);
        if (length > MOST - m->line.size) return wire_close(&m->wire), false;
        char part[4096];
        for (size_t n; length; length -= n) {
            n = length < sizeof part ? length : sizeof part;
            if (!wire_read(&m->wire, part, n)) return false;
            text_add(&m->line, part, n);
        }
        from = m->line.size;
    }
}

// --- commands ---

static enum imap_result finish(struct imap *m, imap_reply *reply, void *ctx)
{
    char tag[16];
    snprintf(tag, sizeof tag, "A%d ", m->tag);
    size_t n = strlen(tag);
    while (receive(m)) {
        if (!strncmp(m->line.data, tag, n)) {
            const char *said = m->line.data + n;
            if (!strncasecmp(said, "OK", 2)) return IMAP_OK;
            snprintf(m->said, sizeof m->said, "%.*s", (int)strcspn(said, "\r\n"), said);
            return IMAP_NO;
        }
        if (*m->line.data != '*') continue;
        const struct node *first = imap_parse(m);
        if (first && reply) reply(m, first, ctx);
    }
    return IMAP_LOST;
}

enum imap_result imap_do(struct imap *m, imap_reply *reply, void *ctx, const char *format, ...)
{
    char *line = NULL;
    va_list args;
    va_start(args, format);
    int n = vasprintf(&line, format, args);
    va_end(args);
    if (n < 0) return IMAP_LOST;
    bool sent = wire_say(&m->wire, "A%d %s", ++m->tag, line);
    explicit_bzero(line, (size_t)n);
    free(line);
    return sent ? finish(m, reply, ctx) : IMAP_LOST;
}

char *imap_quote(char *out, size_t size, const char *name)
{
    size_t n = 0;
    out[n++] = '"';
    for (; *name && n + 3 < size; ++name) {
        if ((unsigned char)*name < ' ') continue;
        if (strchr("\"\\", *name)) out[n++] = '\\';
        out[n++] = *name;
    }
    out[n++] = '"';
    out[n] = 0;
    return out;
}

static bool send_on(void *ctx, const char *bytes, size_t size) { return wire_send(ctx, bytes, size); }
enum imap_result imap_append(struct imap *m, const char *folder, const struct mime_mail *mail)
{
    char name[300];
    size_t size = mime_size(mail);
    if (!size) return IMAP_NO;
    if (!wire_say(&m->wire, "A%d APPEND %s (\\Seen) {%zu}", ++m->tag, imap_quote(name, sizeof name, folder), size)) return IMAP_LOST;
    do if (!receive(m)) return IMAP_LOST; while (*m->line.data == '*');
    if (*m->line.data != '+') return IMAP_NO;
    return mime_write(mail, send_on, &m->wire) && wire_send(&m->wire, "\r\n", 2) ? finish(m, NULL, NULL) : IMAP_LOST;
}

static void can(struct imap *m, const struct node *n, void *ctx)
{
    (void)ctx;
    if (!node_is(n, "CAPABILITY")) return;
    for (; n; n = node_next(m, n)) {
        m->move |= node_is(n, "MOVE");
        m->uidplus |= node_is(n, "UIDPLUS");
        m->gmail |= node_is(n, "X-GM-EXT-1");
    }
}

enum imap_result imap_open(struct imap *m, const char *server, const char *user, const char *password)
{
    memset(m, 0, sizeof *m);
    if (!wire_open(&m->wire, server, 993)) return IMAP_LOST;
    if (!receive(m)) return IMAP_LOST;
    if (strncasecmp(m->line.data, "* OK", 4)) {
        snprintf(m->said, sizeof m->said, "%.*s", (int)strcspn(m->line.data, "\r\n"), m->line.data);
        wire_close(&m->wire);
        return IMAP_LOST;
    }
    char name[200], secret[200];
    enum imap_result did = imap_do(m, can, NULL, "LOGIN %s %s", imap_quote(name, sizeof name, user), imap_quote(secret, sizeof secret, password));
    explicit_bzero(secret, sizeof secret);
    if (did == IMAP_OK) did = imap_do(m, can, NULL, "CAPABILITY");
    if (did == IMAP_OK && m->gmail) imap_do(m, NULL, NULL, "ID (\"name\" \"OpenFlip\")");
    return m->wire.curl ? did : IMAP_LOST;
}

void imap_close(struct imap *m)
{
    if (m->wire.curl) imap_do(m, NULL, NULL, "LOGOUT");
    wire_close(&m->wire);
    text_free(&m->line);
    free(m->nodes);
    m->nodes = NULL;
    m->used = m->room = 0;
}

// --- the tree ---

const struct node *node_next(const struct imap *m, const struct node *n) { return n && n->next ? &m->nodes[n->next] : NULL; }
const struct node *node_child(const struct imap *m, const struct node *n)
{
    return n && n->kind == NODE_LIST && n->child ? &m->nodes[n->child] : NULL;
}
const struct node *node_at(const struct imap *m, const struct node *list, int i)
{
    const struct node *n = node_child(m, list);
    while (n && i--) n = node_next(m, n);
    return n;
}
bool node_is(const struct node *n, const char *word) { return n && n->kind != NODE_LIST && !strcasecmp(n->s, word); }
const char *node_text(const struct node *n)
{
    return n && n->kind != NODE_LIST && !(n->kind == NODE_ATOM && !strcasecmp(n->s, "NIL")) ? n->s : "";
}
const struct node *node_value(const struct imap *m, const struct node *list, const char *name)
{
    size_t size = strlen(name);
    for (const struct node *n = node_child(m, list); n; n = node_next(m, node_next(m, n)))
        if (n->kind != NODE_LIST && !strncasecmp(n->s, name, size) && (!n->s[size] || n->s[size] == '[')) return node_next(m, n);
    return NULL;
}

// --- what a mail consists of ---

// RFC 2231: name*=UTF-8''a%20b, or in pieces as name*0*=.
static bool parameter(const struct imap *m, const struct node *pairs, const char *name, char *out, size_t size)
{
    struct text all = {0};
    char charset[40] = "";
    size_t length = strlen(name);
    bool coded = false, plain = false;
    for (const struct node *n = node_child(m, pairs); n; n = node_next(m, node_next(m, n))) {
        const struct node *value = node_next(m, n);
        if (n->kind == NODE_LIST || !value || strncasecmp(n->s, name, length)) continue;
        const char *rest = n->s + length, *v = node_text(value);
        if (!*rest) {
            if (coded) continue;
            mime_header(out, size, v, strlen(v));
            plain = true;
            continue;
        }
        if (*rest != '*') continue;
        bool first = !rest[1] || !strncmp(rest, "*0", 2), escaped = rest[strlen(rest)-1] == '*';
        coded = true;
        if (first && escaped) {
            snprintf(charset, sizeof charset, "%s", v);
            charset[strcspn(charset, "'")] = 0;
            const char *q = strchr(v, '\'');
            q = q ? strchr(q + 1, '\'') : NULL;
            if (q) v = q + 1;
        }
        for (; *v; ++v) {
            unsigned c;
            if (escaped && *v == '%' && sscanf(v + 1, "%2x", &c) == 1 && v[1] && v[2]) {
                char byte = (char)c;
                text_add(&all, &byte, 1);
                v += 2;
            } else text_add(&all, v, 1);
        }
    }
    if (coded && all.size) {
        struct text clean = {0};
        mime_utf8(&clean, all.data, all.size, charset);
        for (size_t i = 0; i < clean.size; ++i) if ((unsigned char)clean.data[i] < ' ') clean.data[i] = ' ';
        size_t n = clean.size < size ? clean.size : size - 1;
        while (n && n < clean.size && ((unsigned char)clean.data[n] & 0xc0) == 0x80) --n;
        memcpy(out, clean.data, n);
        out[n] = 0;
        text_free(&clean);
    }
    text_free(&all);
    return coded || plain;
}

static void lower(char *out, size_t size, const char *in)
{
    snprintf(out, size, "%s", in);
    for (char *c = out; *c; ++c) if (*c >= 'A' && *c <= 'Z') *c |= 32;
}

static int leaves(const struct imap *m, const struct node *body, const char *number, bool related, struct part *out, int max, int depth)
{
    const struct node *first = node_child(m, body);
    if (!first || max < 1 || depth > DEEP) return 0;
    if (first->kind == NODE_LIST) { // Several, and then what kind of several
        const struct node *n = first;
        int found = 0, i = 1;
        while (n && n->kind == NODE_LIST) n = node_next(m, n);
        bool pieces = node_is(n, "related");
        for (n = first; n && n->kind == NODE_LIST; n = node_next(m, n), ++i) {
            char inner[24];
            if (snprintf(inner, sizeof inner, "%s%s%d", number, *number ? "." : "", i) >= (int)sizeof inner) break;
            found += leaves(m, n, inner, related || pieces, out + found, max - found, depth + 1);
        }
        return found;
    }
    struct part *p = out;
    memset(p, 0, sizeof *p);
    snprintf(p->number, sizeof p->number, "%s", *number ? number : "1");
    char kind[32], sub[32];
    lower(kind, sizeof kind, node_text(first));
    lower(sub, sizeof sub, node_text(node_at(m, body, 1)));
    snprintf(p->type, sizeof p->type, "%s/%s", kind, sub);
    const struct node *pairs = node_at(m, body, 2);
    parameter(m, pairs, "charset", p->charset, sizeof p->charset);
    parameter(m, pairs, "name", p->name, sizeof p->name);
    lower(p->encoding, sizeof p->encoding, node_text(node_at(m, body, 5)));
    p->size = atoll(node_text(node_at(m, body, 6)));
    p->related = related;
    // The disposition comes after a number of fields that depends on the kind. It is
    // the only list that starts with a word and then has a list or nothing.
    for (const struct node *n = node_at(m, body, 7); n; n = node_next(m, n)) {
        const struct node *word = node_child(m, n);
        if (!node_is(word, "attachment") && !node_is(word, "inline")) continue;
        p->attached = node_is(word, "attachment");
        parameter(m, node_next(m, word), "filename", p->name, sizeof p->name);
        break;
    }
    if (!strcmp(kind, "message") && !*p->name) {
        // A mail within the mail. Its subject is the best name.
        const char *subject = node_text(node_at(m, node_at(m, body, 7), 1));
        mime_header(p->name, sizeof p->name - 4, subject, strlen(subject));
        strcat(p->name, ".eml");
    }
    return 1;
}

int imap_parts(const struct imap *m, const struct node *structure, struct part *out, int max)
{
    return leaves(m, structure, "", false, out, max, 0);
}
