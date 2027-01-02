#include "kind.h"
#include <stddef.h>
#include <stdio.h>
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

// What browsers and servers call the common ones
static const char *const type_endings[][2] = {
    { "application/pdf", "pdf" }, { "image/jpeg", "jpg" }, { "image/png", "png" }, { "image/gif", "gif" }, { "image/webp", "webp" },
    { "image/heic", "heic" }, { "video/mp4", "mp4" }, { "video/webm", "webm" }, { "video/quicktime", "mov" }, { "audio/mpeg", "mp3" },
    { "audio/mp4", "m4a" }, { "audio/ogg", "ogg" }, { "text/csv", "csv" }, { "text/calendar", "ics" }, { "text/vcard", "vcf" },
    { "text/plain", "txt" }, { "application/zip", "zip" }, { "application/x-zip-compressed", "zip" }, { "application/epub+zip", "epub" },
    { "application/msword", "doc" }, { "application/vnd.ms-excel", "xls" }, { "application/vnd.ms-powerpoint", "ppt" },
    { "application/vnd.openxmlformats-officedocument.wordprocessingml.document", "docx" },
    { "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet", "xlsx" },
    { "application/vnd.openxmlformats-officedocument.presentationml.presentation", "pptx" },
    { "application/vnd.oasis.opendocument.text", "odt" }, { "application/vnd.oasis.opendocument.spreadsheet", "ods" },
};

// Bytes of a letter that nobody sees, or that turns the line around: "fdp.exe" can look like "exe.pdf".
static int unseen(const unsigned char *s)
{
    if (*s < ' ' || *s == 127) return 1;
    if (*s == 0xc2 && ((s[1] >= 0x80 && s[1] < 0xa0) || s[1] == 0xad)) return 2;
    if (*s == 0xd8 && s[1] == 0x9c) return 2;
    if (*s == 0xe2 && s[1] == 0x80 && ((s[2] >= 0x8b && s[2] <= 0x8f) || (s[2] >= 0xa8 && s[2] <= 0xae))) return 3;
    if (*s == 0xe2 && s[1] == 0x81 && s[2] >= 0xa0 && s[2] <= 0xaf) return 3;
    return *s == 0xef && s[1] == 0xbb && s[2] == 0xbf ? 3 : 0;
}

void media_name(char *out, size_t size, const char *name, const char *mime)
{
    char clean[256], ending[16] = "";
    size_t n = 0;
    for (const char *c = name; *c; ++c) if (*c == '/' || *c == '\\') name = c + 1;
    while (*name == '.' || *name == ' ') ++name;
    while (*name && n + 1 < sizeof clean) {
        int skip = unseen((const unsigned char *)name);
        if (skip) name += skip;
        else clean[n++] = *name++;
    }
    while (n && (clean[n-1] == ' ' || clean[n-1] == '.')) --n;
    clean[n] = 0;
    const char *known_as = NULL;
    for (int i = 0; mime && i < COUNT(type_endings); ++i) if (!strncasecmp(mime, type_endings[i][0], strlen(type_endings[i][0]))) known_as = type_endings[i][1];
    int stem = media_stem(clean);
    if (find(clean) < 0 && known_as) {
        snprintf(ending, sizeof ending, ".%s", known_as);
        stem = (int)n;
    } else if (n - (size_t)stem < sizeof ending) strcpy(ending, clean + stem);
    // Cut a long one before its ending, and never within a letter.
    size_t room = size - 1 - strlen(ending), cut = (size_t)stem < room ? (size_t)stem : room;
    while (cut && ((unsigned char)clean[cut] & 0xc0) == 0x80) --cut;
    snprintf(out, size, "%.*s%s", cut ? (int)cut : 4, cut ? clean : "file", ending);
}

void media_size(char *out, size_t size, int64_t bytes)
{
    if (bytes < 1000000) snprintf(out, size, "%d KB", bytes < 1000 ? 1 : (int)(bytes / 1000));
    else snprintf(out, size, "%d.%d MB", (int)(bytes / 1000000), (int)(bytes / 100000 % 10));
}

enum media_hint media_hint(const char *name)
{
    int i = find(name);
    return i < 0 ? MEDIA_NO_HINT : known[i].hint;
}

