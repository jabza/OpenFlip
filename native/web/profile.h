#pragma once

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <limits.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static inline bool web_private_dir(int fd)
{
    struct stat st;
    return fd >= 0 && !fstat(fd, &st) && S_ISDIR(st.st_mode) &&
           st.st_uid == geteuid() && (st.st_mode & 0777) == 0700;
}

// systemd creates these service directories. Never create a fallback in
// HOME or use a list of paths, a symlink, or a shared profile directory.
static inline char *web_profile_dir(const char *base, const char *id)
{
    if (!base || *base != '/' || !base[1] || strchr(base, ':') ||
        !id || !g_ascii_islower(id[0]) || strlen(id) > 32) return NULL;
    for (const char *p = id; *p; ++p)
        if (!g_ascii_islower(*p) && !g_ascii_isdigit(*p) && *p != '-') return NULL;
    char canonical[PATH_MAX];
    if (!realpath(base, canonical) || strcmp(base, canonical)) return NULL;
    int flags = O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_RDONLY;
    int root = open(base, flags);
    bool valid = web_private_dir(root);
    if (valid) {
        valid = !mkdirat(root, id, 0700) || errno == EEXIST;
        if (valid) {
            int child = openat(root, id, flags);
            valid = web_private_dir(child);
            if (child >= 0) close(child);
        }
    }
    if (root >= 0) close(root);
    return valid ? g_build_filename(base, id, NULL) : NULL;
}

static inline char *web_cookie_path(const char *dir)
{
    if (!dir) return NULL;
    return g_build_filename(dir, "cookies.sqlite", NULL);
}
