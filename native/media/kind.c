#include "media.h"
#include <stddef.h>
#include <string.h>
#include <strings.h>

static const struct { const char *ending, *mime; enum media_kind kind; } types[] = {
    { "jpg", "image/jpeg", MEDIA_PICTURE }, { "jpeg", "image/jpg", MEDIA_PICTURE }, { "png", "image/png", MEDIA_PICTURE },
    { "gif", "image/gif", MEDIA_PICTURE }, { "webp", "image/webp", MEDIA_PICTURE }, { "bmp", "image/bmp", MEDIA_PICTURE },
    { "tif", "image/tiff", MEDIA_PICTURE }, { "tiff", "image/tiff", MEDIA_PICTURE },
    { "pdf", "application/pdf", MEDIA_PDF }, { "pdf", "application/x-pdf", MEDIA_PDF },
};

enum media_kind media_kind(const char *name, const char *mime)
{
    enum { COUNT = sizeof types / sizeof *types };
    size_t n = mime ? strcspn(mime, "; ") : 0; // A type may go on with a name or letters
    for (int i = 0; i < COUNT && n; ++i)
        if (!strncasecmp(mime, types[i].mime, n) && !types[i].mime[n]) return types[i].kind;
    // Many mails call everything a stream of bytes, and then only the name tells.
    const char *dot = name ? strrchr(name, '.') : NULL;
    for (int i = 0; i < COUNT && dot; ++i)
        if (!strcasecmp(dot + 1, types[i].ending)) return types[i].kind;
    return MEDIA_NONE;
}
