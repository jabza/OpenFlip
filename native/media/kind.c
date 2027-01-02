#include "kind.h"
#include <stddef.h>
#include <string.h>
#include <strings.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
static const struct { const char *endings; enum media_kind kind; enum media_hint hint; } known[] = {
    { "jpg jpeg jpe jfif png gif webp bmp tif tiff jp2 psd ppm pgm pbm heic heif", MEDIA_PICTURE, MEDIA_NO_HINT },
    { "mp4 m4v mov 3gp 3g2 webm mkv avi wmv mpg mpeg ts mts", MEDIA_FILM, MEDIA_NO_HINT },
    { "mp3 m4a m4b aac ogg oga opus flac wav wma amr awb aif aiff caf ac3 mka", MEDIA_SOUND, MEDIA_NO_HINT },
    { "pdf ai doc docx docm dot dotx rtf odt ott xls xlsx xlsm xlt xltx ods ots ppt pptx pptm pps ppsx pot potx odp otp"
      " epub mobi prc fb2 xps oxps svg", MEDIA_DOCUMENT, MEDIA_NO_HINT },
    { "csv tsv tab", MEDIA_DOCUMENT, MEDIA_LINES },
    { "md markdown", MEDIA_DOCUMENT, MEDIA_MARKDOWN },
    { "html htm xhtml xht", MEDIA_DOCUMENT, MEDIA_WEB },
    { "vcf ics", MEDIA_DOCUMENT, MEDIA_CARD },
    { "cbz", MEDIA_DOCUMENT, MEDIA_COMIC },
    { "txt text log nfo asc eml srt json xml yaml yml ini conf cfg tex sh py js css c h", MEDIA_DOCUMENT, MEDIA_PLAIN },
    { "zip tar tgz gz", MEDIA_ARCHIVE, MEDIA_NO_HINT },
};
static const struct { const char *begins; enum media_kind kind; } types[] = {
    { "image/jp", MEDIA_PICTURE }, { "image/png", MEDIA_PICTURE }, { "image/gif", MEDIA_PICTURE }, { "image/webp", MEDIA_PICTURE },
    { "image/bmp", MEDIA_PICTURE }, { "image/hei", MEDIA_PICTURE }, { "video/", MEDIA_FILM }, { "audio/", MEDIA_SOUND }, { "image/tiff", MEDIA_PICTURE }, { "application/pdf", MEDIA_DOCUMENT }, { "application/x-pdf", MEDIA_DOCUMENT },
};

static int find(const char *name)
{
    const char *dot = name ? strrchr(name, '.') : NULL;
    size_t n = dot ? strlen(dot + 1) : 0;
    for (int i = 0; n && i < COUNT(known); ++i)
        for (const char *e = known[i].endings; *e; e += strcspn(e, " "), e += *e == ' ')
            if (!strncasecmp(e, dot + 1, n) && (!e[n] || e[n] == ' ')) return i;
    return -1;
}

enum media_kind media_kind(const char *name, const char *mime)
{
    for (int i = 0; mime && i < COUNT(types); ++i) if (!strncasecmp(mime, types[i].begins, strlen(types[i].begins))) return types[i].kind;
    // Many mails call everything a stream of bytes, and then only the name tells.
    int i = find(name);
    return i < 0 ? MEDIA_NONE : known[i].kind;
}

int media_stem(const char *name)
{
    const char *dot = strrchr(name, '.');
    return (int)(dot && dot > name && strlen(dot) <= 6 && !strchr(dot, ' ') ? (size_t)(dot - name) : strlen(name));
}

enum media_hint media_hint(const char *name)
{
    int i = find(name);
    return i < 0 ? MEDIA_NO_HINT : known[i].hint;
}

