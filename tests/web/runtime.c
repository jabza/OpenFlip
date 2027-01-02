// Resolve fonts, a physical keyboard map and a TLS backend in the ARM guest.
// No sockets, DNS queries or network requests are made by this test.
#include <fontconfig/fontconfig.h>
#include <gio/gio.h>
#include <libsoup/soup.h>
#include <xkbcommon/xkbcommon.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "OPENFLIP_WEB_DATA_FAIL %d (%s)\n", __LINE__, #x); \
    return 1; } } while (0)

int main(void)
{
    GTlsBackend *tls = g_tls_backend_get_default();
    CHECK(tls && g_tls_backend_supports_tls(tls));
    CHECK(g_tls_backend_get_default_database(tls));
    g_autoptr(GTlsDatabase) db = g_tls_file_database_new(
        "/etc/ssl/certs/ca-certificates.crt", NULL);
    CHECK(db);
    g_autoptr(SoupSession) session = soup_session_new();
    CHECK(session && soup_session_get_tls_database(session));
    struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    CHECK(ctx);
    struct xkb_rule_names keys = { .layout = "us" };
    struct xkb_keymap *map = xkb_keymap_new_from_names(ctx, &keys, XKB_KEYMAP_COMPILE_NO_FLAGS);
    CHECK(map);
    struct xkb_state *state = xkb_state_new(map);
    CHECK(state);
    CHECK(xkb_state_key_get_one_sym(state, xkb_keymap_key_by_name(map, "RTRN")) == XKB_KEY_Return);
    xkb_state_unref(state);
    xkb_keymap_unref(map);
    xkb_context_unref(ctx);

    CHECK(FcInit());
    FcPattern *pattern = FcNameParse((const FcChar8 *)"sans-serif");
    CHECK(pattern && FcConfigSubstitute(NULL, pattern, FcMatchPattern));
    FcDefaultSubstitute(pattern);
    FcResult result;
    FcPattern *match = FcFontMatch(NULL, pattern, &result);
    FcChar8 *family = NULL;
    CHECK(match && FcPatternGetString(match, TALK_FAMILY, 0, &family) == FcResultMatch);
    CHECK(!strcmp((const char *)family, "DejaVu Sans"));
    FcPatternDestroy(match);
    FcPatternDestroy(pattern);
    FcFini();
    puts("OPENFLIP_WEB_DATA_OK");
    return 0;
}
