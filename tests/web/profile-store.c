// Exercise the libsoup SQLite backend used by WPE. No session, socket or DNS.
#define _GNU_SOURCE
#include "../../native/web/profile.h"
#include <libsoup/soup.h>
#include <stdio.h>
#include <sys/wait.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "OPENFLIP_WEB_PROFILE_FAIL line %d\n", __LINE__); \
    return 1; } } while (0)

enum phase { WRITE, REOPEN, SIGN_OUT_OTHERS, CHECK_EMPTY };
static const char *const profiles[] = { "maps", "wikipedia", "uber", "youtube", "browser" };

// Every profile uses the same cookie names, origin and path. Only the values
// differ. Check both cookies are present before relying on a cold restart.
static bool matches(SoupCookieJar *jar, GUri *uri, const char *id, bool session)
{
    GSList *cookies = soup_cookie_jar_get_cookie_list(jar, uri, TRUE);
    unsigned login = 0, draft = 0;
    for (GSList *it = cookies; it; it = it->next) {
        SoupCookie *cookie = it->data;
        if (g_strcmp0(soup_cookie_get_value(cookie), id) ||
            !soup_cookie_get_secure(cookie) || !soup_cookie_get_http_only(cookie)) continue;
        const char *name = soup_cookie_get_name(cookie);
        if (!strcmp(name, "login") && soup_cookie_get_expires(cookie)) ++login;
        if (!strcmp(name, "draft") && !soup_cookie_get_expires(cookie)) ++draft;
    }
    bool ok = login == (id != NULL) && draft == session && g_slist_length(cookies) == login + draft;
    soup_cookies_free(cookies);
    return ok;
}

static int check_profiles(const char *root, enum phase step)
{
    g_autoptr(GUri) uri = g_uri_parse("https://profile.test/", G_URI_FLAGS_NONE, NULL);
    CHECK(uri);
    for (size_t i = 0; i < G_N_ELEMENTS(profiles); ++i) {
        const char *id = profiles[i];
        g_autofree char *dir = web_profile_dir(root, id);
        g_autofree char *path = web_cookie_path(dir);
        CHECK(dir && path);
        struct stat st;
        if (step == WRITE) {
            CHECK(lstat(path, &st) < 0 && errno == ENOENT);
        } else {
            CHECK(!lstat(path, &st) && S_ISREG(st.st_mode) && st.st_uid == geteuid() &&
                  !(st.st_mode & 0077) && st.st_size > 0);
        }
        g_autoptr(SoupCookieJar) jar = soup_cookie_jar_db_new(path, FALSE);
        CHECK(jar && soup_cookie_jar_is_persistent(jar));
        if (step == WRITE) {
            CHECK(matches(jar, uri, NULL, false));
            g_autofree char *login = g_strdup_printf("login=%s; Max-Age=3600; Path=/; Secure; HttpOnly", id);
            g_autofree char *draft = g_strdup_printf("draft=%s; Path=/; Secure; HttpOnly", id);
            soup_cookie_jar_set_cookie(jar, uri, login);
            soup_cookie_jar_set_cookie(jar, uri, draft);
            CHECK(matches(jar, uri, id, true));
        } else if (step == CHECK_EMPTY || (step == SIGN_OUT_OTHERS && !i)) {
            CHECK(matches(jar, uri, NULL, false));
        } else {
            CHECK(matches(jar, uri, id, false));
            if (step == SIGN_OUT_OTHERS || !i) {
                soup_cookie_jar_set_cookie(jar, uri, "login=; Max-Age=0; Path=/; Secure; HttpOnly");
                CHECK(matches(jar, uri, NULL, false));
            }
        }
        if (step == CHECK_EMPTY) {
            g_clear_object(&jar);
            CHECK(!unlink(path) && !rmdir(dir));
        }
    }
    return 0;
}

int main(void)
{
    umask(0077);
    const char *runtime = g_getenv("XDG_RUNTIME_DIR");
    CHECK(runtime && *runtime == '/');
    g_autofree char *root = g_build_filename(runtime, "profiles-XXXXXX", NULL);
    CHECK(g_mkdtemp(root));
    // Only the children open jars. Nothing from one login survives in the
    // next process except what libsoup wrote to the private profile tree.
    for (enum phase step = WRITE; step <= CHECK_EMPTY; ++step) {
        pid_t pid = fork();
        CHECK(pid >= 0);
        if (!pid) _exit(check_profiles(root, step));
        int status;
        CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    }
    CHECK(!rmdir(root));
    puts("OPENFLIP_WEB_PROFILE_OK");
    return 0;
}
