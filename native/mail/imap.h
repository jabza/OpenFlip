// A small IMAP client: one connection, one command at a time.
#pragma once
#include "mime.h"
#include "wire.h"

// What a server says, as a tree. Strings end with a zero and may hold others.
struct node {
    enum node_kind { NODE_ATOM, NODE_STRING, NODE_LIST } kind;
    char *s;
    size_t size;
    int child, next;         // Places in nodes, 0 for none
};
enum imap_result { IMAP_OK, IMAP_NO, IMAP_LOST };
struct imap {
    struct wire wire;
    struct text line;
    struct node *nodes;
    int used, room, tag;
    bool move, uidplus, gmail;
    char said[160];          // Why it said no
};
// An untagged answer. Its first node is the word after the star.
typedef void imap_reply(struct imap *m, const struct node *first, void *ctx);

enum imap_result imap_open(struct imap *m, const char *server, const char *user, const char *password);
void imap_close(struct imap *m);
enum imap_result imap_do(struct imap *m, imap_reply *reply, void *ctx, const char *format, ...) __attribute__((format(printf, 4, 5)));
// The command's own text follows once the server asks for it.
enum imap_result imap_append(struct imap *m, const char *folder, const char *mail, size_t size);
char *imap_quote(char *out, size_t size, const char *name);

const struct node *node_next(const struct imap *m, const struct node *n);  // NULL is fine for both
const struct node *node_child(const struct imap *m, const struct node *n);
const struct node *node_at(const struct imap *m, const struct node *list, int i);
bool node_is(const struct node *n, const char *word);     // In any case
const char *node_text(const struct node *n);              // "" for NIL or a list
// The value behind a name in a list of pairs, such as FETCH has.
const struct node *node_value(const struct imap *m, const struct node *list, const char *name);

// The leaves of a BODYSTRUCTURE, in order.
struct part {
    char number[24], type[64], charset[40], encoding[20], name[96];
    int64_t size;            // Encoded
    bool attached, related;  // Meant to be kept, or a piece of the page around it
};
int imap_parts(const struct imap *m, const struct node *structure, struct part *out, int max);

// For the tests: parses one answer without a connection.
const struct node *imap_parse(struct imap *m);
