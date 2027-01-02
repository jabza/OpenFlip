// Turning what a mail is made of into text, and text into a mail. Everything
// that comes in was written by a stranger.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Text that grows. After a failed allocation it's bad and stays as it was.
struct text { char *data; size_t size, room; bool bad; };
void text_add(struct text *t, const char *bytes, size_t size);
void text_put(struct text *t, const char *string);
void text_format(struct text *t, const char *format, ...) __attribute__((format(printf, 2, 3)));
void text_free(struct text *t);

// In place. Both return the new length.
size_t mime_base64(char *s, size_t size);
size_t mime_quoted(char *s, size_t size);
void mime_encode(struct text *out, const void *bytes, size_t size, int line); // Base64, 0 for one line

void mime_utf8(struct text *out, const char *in, size_t size, const char *charset);
// A header's value with its encoded words, on one line.
void mime_header(char *out, size_t size, const char *in, size_t length);
bool mime_mailbox(const char *address); // Exactly one, and nothing in it that a server could take for more

// Readable lines and the links in them. Nothing is loaded from anywhere.
typedef void mime_link(void *ctx, const char *text, const char *url);
void mime_html(struct text *out, const char *html, size_t size, mime_link *link, void *ctx);
void mime_plain(struct text *out, const char *in, size_t size, mime_link *link, void *ctx);

// A whole mail to send.
enum { MIME_FILES = 21 };      // All of a mail passed on, and one more
struct mime_mail {
    const char *from_name, *from;
    const char *to;             // "Name <address>, address"
    const char *subject, *text;
    const char *id, *reply_to_id, *references; // Message ids with their brackets
    int64_t when;               // Seconds
    const char *calendar, *method; // An answer to an invitation
    struct mime_file { const char *name, *type; const void *data; size_t size; } files[MIME_FILES];
    int file_count;
};
// Gives it on in pieces, since a large file wouldn't fit into memory twice. False if
// the one who takes them says so. It comes out the same every time.
typedef bool mime_take(void *ctx, const char *bytes, size_t size);
bool mime_write(const struct mime_mail *mail, mime_take *take, void *ctx);
size_t mime_size(const struct mime_mail *mail); // 0 if it can't be written
// The bare addresses, one after the other. False past the last.
bool mime_address(const char *list, int i, char *name, size_t name_size, char *address, size_t size);
