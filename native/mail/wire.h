// A line to a mail server, always inside TLS. libcurl connects and checks the
// certificate, and everything after that is ours.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <curl/curl.h>

enum wire_end { WIRE_FINE, WIRE_OFFLINE, WIRE_LOST, WIRE_UNSAFE };
struct wire {
    CURL *curl;
    char data[16384];
    size_t start, end;
    enum wire_end why;
};
extern int wire_stop;   // Becomes readable when the service wants to end. -1 for never.
extern void (*wire_waits)(void *ctx); // Called before anything here waits
extern void *wire_waits_ctx;
bool wire_open(struct wire *w, const char *server, int port); // "host" or "host:port"
void wire_close(struct wire *w);
bool wire_send(struct wire *w, const char *bytes, size_t size);
bool wire_say(struct wire *w, const char *format, ...) __attribute__((format(printf, 2, 3))); // Adds the line end
int wire_byte(struct wire *w); // -1 once the line is lost
bool wire_read(struct wire *w, char *out, size_t size);
