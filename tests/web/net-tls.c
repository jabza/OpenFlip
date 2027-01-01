// Both modes run inside the isolated QEMU pair. No URL argument or redirects.
#define _POSIX_C_SOURCE 200809L
#include <libsoup/soup.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "OPENFLIP_TLS_FAIL %d\n", __LINE__); return 1; } } while (0)
static const char html[] = "<!doctype html><title>OpenFlip fixture</title>";
static const char site[] = "https://echo.openflip.test:9443/";
static const char wrong_identity[] = "https://192.0.2.2:9443/";

static void finished(SoupServerMessage *message, gpointer data)
{
    (void)message;
    g_main_loop_quit(data);
}

static void serve(SoupServer *server, SoupServerMessage *message, const char *path,
                  GHashTable *query, gpointer data)
{
    (void)server;
    GUri *uri = soup_server_message_get_uri(message);
    if (strcmp(soup_server_message_get_method(message), "GET") ||
        g_strcmp0(g_uri_get_host(uri), "echo.openflip.test") ||
        strcmp(path, "/") || query) {
        soup_server_message_set_status(message, SOUP_STATUS_FORBIDDEN, NULL);
        return;
    }
    soup_server_message_set_status(message, SOUP_STATUS_OK, NULL);
    soup_server_message_set_response(message, "text/html", SOUP_MEMORY_STATIC, html, sizeof(html) - 1);
    g_signal_connect(message, "finished", G_CALLBACK(finished), data);
}

static int fixture(void)
{
    const char *credentials = g_getenv("CREDENTIALS_DIRECTORY");
    CHECK(credentials && g_path_is_absolute(credentials));
    g_autofree char *key = g_build_filename(credentials, "tls-key", NULL);
    g_autoptr(GTlsCertificate) cert = g_tls_certificate_new_from_files(
        "/etc/openflip-fixture.crt", key, NULL);
    g_autoptr(GSocketAddress) address = g_inet_socket_address_new_from_string("192.0.2.2", 9443);
    g_autoptr(SoupServer) server = soup_server_new(NULL, NULL);
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    CHECK(cert && address && server);
    soup_server_set_tls_certificate(server, cert);
    soup_server_add_handler(server, "/", serve, loop, NULL);
    CHECK(soup_server_listen(server, address, SOUP_SERVER_LISTEN_HTTPS, NULL));
    puts("OPENFLIP_TLS_READY");
    g_main_loop_run(loop);
    soup_server_disconnect(server);
    puts("OPENFLIP_TLS_FIXTURE_OK");
    return 0;
}

// Observe validation errors without granting an exception. A rejected test
// must fail specifically during certificate verification, not DNS or TCP.
static gboolean reject(SoupMessage *message, GTlsCertificate *cert,
                       GTlsCertificateFlags errors, gpointer data)
{
    (void)message; (void)cert;
    *(GTlsCertificateFlags *)data |= errors;
    return FALSE;
}

static int fetch(const char *uri, GTlsDatabase *database, GTlsCertificateFlags expected)
{
    g_autoptr(SoupSession) session = soup_session_new();
    g_autoptr(SoupMessage) message = soup_message_new("GET", uri);
    CHECK(session && message);
    soup_session_set_timeout(session, 12);
    soup_session_set_proxy_resolver(session, NULL);
    if (database) soup_session_set_tls_database(session, database);
    soup_message_set_flags(message, SOUP_MESSAGE_NO_REDIRECT);
    GTlsCertificateFlags observed = 0;
    g_signal_connect(message, "accept-certificate", G_CALLBACK(reject), &observed);
    g_autoptr(GError) error = NULL;
    g_autoptr(GBytes) bytes = soup_session_send_and_read(session, message, NULL, &error);
    if (expected) {
        CHECK(!bytes && g_error_matches(error, G_TLS_ERROR, G_TLS_ERROR_BAD_CERTIFICATE));
        CHECK(observed == expected);
        return 0;
    }
    CHECK(!error && bytes && !observed);
    CHECK(soup_message_get_tls_peer_certificate(message));
    CHECK(!soup_message_get_tls_peer_certificate_errors(message));
    CHECK(soup_message_get_tls_protocol_version(message) >= G_TLS_PROTOCOL_VERSION_TLS_1_2);
    CHECK(soup_message_get_status(message) == SOUP_STATUS_OK);
    SoupMessageHeaders *headers = soup_message_get_response_headers(message);
    CHECK(!g_strcmp0(soup_message_headers_get_content_type(headers, NULL), "text/html"));
    CHECK(g_bytes_get_size(bytes) == sizeof(html) - 1);
    CHECK(!memcmp(g_bytes_get_data(bytes, NULL), html, sizeof(html) - 1));
    return 0;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    CHECK(argc == 2 && getuid() == 988 && geteuid() == 988);
    alarm(85);
    CHECK(g_tls_backend_supports_tls(g_tls_backend_get_default()));
    if (!strcmp(argv[1], "fixture")) return fixture();
    CHECK(!strcmp(argv[1], "client"));
    g_autoptr(GTlsDatabase) trust = g_tls_file_database_new("/etc/openflip-probe-ca.crt", NULL);
    CHECK(trust);
    CHECK(!fetch(site, NULL, G_TLS_CERTIFICATE_UNKNOWN_CA));
    puts("OPENFLIP_TLS_UNKNOWN_CA_REJECTED");
    CHECK(!fetch(wrong_identity, trust, G_TLS_CERTIFICATE_BAD_IDENTITY));
    puts("OPENFLIP_TLS_WRONG_NAME_REJECTED");
    CHECK(!fetch(site, trust, 0));
    puts("OPENFLIP_TLS_HTML_OK");
    return 0;
}
