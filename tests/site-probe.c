// Host policy tests. This build excludes WPE and cannot issue a request.
// cc -std=c11 -Wall -Wextra -Werror tests/site-probe.c -o /tmp/site-test
#define SITE_PROBE_TEST
#include "../native/web/site-probe.c"
#include <assert.h>

static void status(enum outcome value, int expected, const char *line)
{
    int pipes[2];
    assert(!pipe(pipes));
    assert(report(pipes[1], value) == expected);
    close(pipes[1]);
    char received[64] = {0};
    assert(read(pipes[0], received, sizeof received) == (ssize_t)strlen(line));
    assert(!strcmp(line, received));
    close(pipes[0]);
}

int main(void)
{
    char *args[] = {"probe", "--whatsapp", "extra", NULL};
    assert(request(1, args) == OFFLINE);
    assert(!allowed("https://www.wikipedia.org/", "GET"));
    args[1] = "--wikipedia";
    assert(request(2, args) == PENDING);
    assert(allowed("https://www.wikipedia.org/", "GET"));
    assert(!allowed("https://en.wikipedia.org/", "GET"));
    assert(!allowed("https://www.wikipedia.org.invalid/", "GET"));
    assert(!allowed("https://web.whatsapp.com/", "GET"));
    assert(!allowed("https://www.wikipedia.org/", "POST"));
    assert(!allowed("http://www.wikipedia.org/", "GET"));
    assert(request(3, args) == USAGE);
    assert(!allowed("https://www.wikipedia.org/", "GET"));
    args[1] = "--whatsapp";
    assert(request(2, args) == PENDING);
    assert(request(3, args) == USAGE);
    args[1] = "--whatsapp=https://example.invalid";
    assert(request(2, args) == USAGE);
    args[1] = "https://web.whatsapp.com/";
    assert(request(2, args) == USAGE);

    args[1] = "--whatsapp";
    assert(request(2, args) == PENDING);
    assert(!allowed("https://www.wikipedia.org/", "GET"));
    assert(!strcmp(target, "https://web.whatsapp.com/"));
    assert(allowed(target, "GET"));
    assert(allowed("https://web.whatsapp.com/?lang=en", "GET"));
    assert(!allowed(target, "POST"));
    assert(!allowed(NULL, "GET") && !allowed(target, NULL));
    assert(!allowed("https://web.whatsapp.com.invalid/", "GET"));
    assert(!allowed("https://web.whatsapp.com@elsewhere.invalid/", "GET"));
    assert(!allowed("https://web.whatsapp.com:8080/", "GET"));
    assert(!allowed("http://web.whatsapp.com/", "GET"));
    assert(!allowed("file:///etc/hosts", "GET"));

    assert(response(200, "text/html", 1) == PENDING);
    assert(response(200, "text/html", 0) == LOAD);
    assert(response(200, NULL, 1) == LOAD);
    assert(response(200, "application/pdf", 1) == LOAD);
    assert(response(426, "text/html", 1) == UNSUPPORTED);
    assert(response(403, "text/html", 1) == HTTP);
    assert(response(500, "text/html", 1) == HTTP);
    assert(notice(0, 0) == PENDING);
    unsigned last = sizeof notices / sizeof notices[0];
    assert(notice(1, 1) == UNSUPPORTED && notice(last, 1) == UNSUPPORTED);
    assert(notice(last - 1, 0) == PENDING && notice(last, 0) == LOADED);

    status(OFFLINE, 0, "OPENFLIP_SITE offline\n");
    status(USAGE, 2, "OPENFLIP_SITE error-arguments\n");
    status(UNSUPPORTED, 3, "OPENFLIP_SITE unsupported\n");
    status(LOADED, 0, "OPENFLIP_SITE loaded\n");
    status(TLS, 1, "OPENFLIP_SITE error-tls\n");
    status(AUTH, 1, "OPENFLIP_SITE error-auth\n");
    status(PAINT, 1, "OPENFLIP_SITE error-paint\n");
    puts("OPENFLIP_SITE_POLICY_OK");
    return 0;
}
