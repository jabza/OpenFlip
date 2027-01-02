// openflip-find: answers one question of find.h and ends. systemd hands it the
// connection as its standard input, an account of its own and very little else.
// curl, as a child, does the talking. What comes back is read here, far from
// anything of the owner's, and only short lines of text go on to the shell.
#define _GNU_SOURCE
#include "find.h"
#include <ctype.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum { LOADED_MAX = 256 * 1024, DEPTH = 24, NAME = 80, ADDRESS = 120, FAR_M = 300000 };

// ---- JSON, read where it lies. Each function takes the start of a value, or
// NULL, and never goes past the final zero. ----

static const char *space(const char *p) { while (*p && strchr(" \t\r\n", *p)) ++p; return p; }

static const char *past(const char *p, int depth)       // the end of this value, or NULL
{
    p = space(p);
    if (*p == '"') {
        for (++p; *p && *p != '"'; ++p) if (*p == '\\' && !*++p) return NULL;
        return *p ? p + 1 : NULL;
    }
    if (*p == '{' || *p == '[') {
        char close = *p == '{' ? '}' : ']';
        if (depth >= DEPTH) return NULL;
        p = space(p + 1);
        while (*p != close) {
            if (close == '}') {
                if (*p != '"' || !(p = past(p, depth + 1)) || *(p = space(p)) != ':') return NULL;
                ++p;
            }
            if (!(p = past(p, depth + 1))) return NULL;
            p = space(p);
            if (*p == ',') p = space(p + 1);
            else if (*p != close) return NULL;
        }
        return p + 1;
    }
    const char *from = p;
    while (*p && (isalnum((unsigned char)*p) || strchr("+-.", *p))) ++p;
    return p > from ? p : NULL;
}

static const char *member(const char *object, const char *name)
{
    if (!object || *(object = space(object)) != '{') return NULL;
    size_t n = strlen(name);
    for (const char *p = space(object + 1); *p == '"';) {
        bool found = !strncmp(p + 1, name, n) && p[n + 1] == '"';
        p = past(p, 0);
        if (!p || *(p = space(p)) != ':') return NULL;
        if (found) return space(p + 1);
        p = past(p + 1, 0);
        if (!p || *(p = space(p)) != ',') return NULL;
        p = space(p + 1);
    }
    return NULL;
}

static const char *first(const char *array)
{
    if (!array || *(array = space(array)) != '[') return NULL;
    array = space(array + 1);
    return *array == ']' ? NULL : array;
}

static const char *after(const char *item)
{
    item = past(item, 0);
    return item && *(item = space(item)) == ',' ? space(item + 1) : NULL;
}

static unsigned code(const char **p)        // the four digits after \u
{
    unsigned value = 0;
    for (int i = 0; i < 4; ++i, ++*p) {
        int c = tolower((unsigned char)**p);
        if (!isxdigit(c)) return ' ';
        value = value * 16 + (unsigned)(c <= '9' ? c - '0' : c - 'a' + 10);
    }
    return value;
}

// The text of a string, on one line. Empty for anything else. Cuts at a whole letter.
static const char *words(const char *p, char *out, size_t size)
{
    size_t n = 0;
    *out = 0;
    if (!p || *p++ != '"') return out;
    while (*p && *p != '"') {
        char bytes[5] = { *p++ };
        if (*bytes == '\\') {
            char c = *p ? *p++ : ' ';
            if (c == 'u') {
                unsigned u = code(&p);
                if (u >= 0xd800 && u < 0xdc00 && p[0] == '\\' && p[1] == 'u') {
                    p += 2;
                    u = 0x10000 + ((u - 0xd800) << 10) + ((code(&p) - 0xdc00) & 0x3ff);
                }
                if (u < ' ' || (u >= 0xd800 && u < 0xe000)) u = ' ';
                if (u < 0x80) *bytes = (char)u;
                else if (u < 0x800) { bytes[0] = (char)(0xc0 | u >> 6); bytes[1] = (char)(0x80 | (u & 63)); }
                else if (u < 0x10000) {
                    bytes[0] = (char)(0xe0 | u >> 12); bytes[1] = (char)(0x80 | (u >> 6 & 63)); bytes[2] = (char)(0x80 | (u & 63));
                } else {
                    bytes[0] = (char)(0xf0 | u >> 18); bytes[1] = (char)(0x80 | (u >> 12 & 63));
                    bytes[2] = (char)(0x80 | (u >> 6 & 63)); bytes[3] = (char)(0x80 | (u & 63));
                }
            } else *bytes = strchr("\"\\/", c) && c ? c : ' ';
        } else if ((unsigned char)*bytes >= 0xc0) {
            for (int i = 1; i < 4 && ((unsigned char)*p & 0xc0) == 0x80; ++i) bytes[i] = *p++;
        } else if ((unsigned char)*bytes < ' ' || *bytes == 127) *bytes = ' ';
        size_t more = strlen(bytes);
        if (n + more >= size) break;
        memcpy(out + n, bytes, more + 1);
        n += more;
    }
    return out;
}

// ---- The network ----

static char loaded[LOADED_MAX + 1];
static bool refused;                        // The key is no good. Any other trouble is as no connection

// A GET of a fixed address, for JSON. The words are a value of its query, encoded by curl. A header may hold a key, so it
// goes through a pipe and not where every program can read it.
static bool load_with(const char *header, const char *address, const char *query)
{
    int pipes[2], head[2];
    if (pipe(pipes) || pipe(head)) return false;
    bool sent = write(head[1], header, strlen(header)) == (ssize_t)strlen(header);
    close(head[1]);
    pid_t parent = getpid(), pid = fork();
    if (pid < 0) return false;
    if (!pid) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (!sent || getppid() != parent || dup2(pipes[1], 1) < 0 || dup2(head[0], 0) < 0) _exit(126);
        execlp("curl", "curl", "--disable", "--silent", "--fail", "--proto", "=https", "--connect-timeout", "8", "--max-time", "12",
               "--max-filesize", "262144", "--user-agent", "OpenFlip/1.0", "--header", "@-", "--write-out", "%{http_code}",
               "--get", "--data-urlencode", query, "--globoff", address, NULL);
        _exit(127);
    }
    close(pipes[1]);
    close(head[0]);
    size_t size = 0;
    ssize_t n = 1;
    while (size < LOADED_MAX && (n = read(pipes[0], loaded + size, LOADED_MAX - size)) > 0) size += (size_t)n;
    close(pipes[0]);
    loaded[size] = 0;
    // The last three digits are how the server answered.
    int status, code = size < 3 ? 0 : atoi(loaded + size - 3);
    loaded[size -= size < 3 ? size : 3] = 0;
    bool ended = waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status);
    refused = code == 401 || code == 403;
    return ended && size + 3 < LOADED_MAX && strlen(loaded) == size && past(loaded, 0); // whole, and JSON
}

static bool load(const char *address, const char *query) { return load_with("", address, query); }

// ---- What to ask, and what to keep of it ----

struct found { double latitude, longitude, metres; char name[NAME], address[ADDRESS]; };
static struct found found[40];
static int count;
static char answer[FIND_ANSWER_MAX] = "ok\n";

static bool add(const char *format, ...) __attribute__((format(printf, 1, 2)));
static bool add(const char *format, ...)
{
    size_t n = strlen(answer);
    va_list list;
    va_start(list, format);
    int more = vsnprintf(answer + n, sizeof answer - n, format, list);
    va_end(list);
    if (more >= 0 && (size_t)more < sizeof answer - n) return true;
    answer[n] = 0;
    return false;
}

static double apart(double lat, double lon, double to_lat, double to_lon)
{
    double north = (lat - to_lat) * 111320, east = (lon - to_lon) * 111320 * cos(lat * 0.0174533);
    return sqrt(north * north + east * east);
}

// "12 High Street" and "Leeds LS1 4DY" from the parts that OpenStreetMap has.
static void describe(const char *item, struct found *f)
{
    static const char *const towns[] = { "city", "town", "village", "suburb", "municipality", "county" };
    const char *parts = member(item, "address");
    char number[16], road[NAME], town[NAME] = "", code[16], street[NAME + 20] = "";
    words(member(parts, "house_number"), number, sizeof number);
    words(member(parts, "road"), road, sizeof road);
    words(member(parts, "postcode"), code, sizeof code);
    for (int i = 0; i < COUNT(towns) && !*town; ++i) words(member(parts, towns[i]), town, sizeof town);
    if (*road) snprintf(street, sizeof street, "%s%s%s", number, *number ? " " : "", road);
    words(member(item, "name"), f->name, sizeof f->name);
    if (!*f->name) snprintf(f->name, sizeof f->name, "%.*s", NAME - 1, *street ? street : *town ? town : code);
    if (!strcmp(f->name, town)) words(member(parts, "state"), town, sizeof town);
    bool own = !strcmp(f->name, street) || (!*number && !strcmp(f->name, road));
    if (own) *street = 0;
    snprintf(f->address, sizeof f->address, "%.60s%s%.40s%s%s", street, *street && (*town || *code) ? ", " : "", town,
             *town && *code ? " " : "", code);
}

static int nearer(const void *a, const void *b)
{
    double x = ((const struct found *)a)->metres, y = ((const struct found *)b)->metres;
    return (x > y) - (x < y);
}

static bool places(const char *list, bool here, double lat, double lon)
{
    count = 0;
    if (*space(list) != '[') return false;
    for (const char *item = first(list); item && count < COUNT(found); item = after(item)) {
        struct found *f = &found[count];
        char number[32];
        f->latitude = atof(words(member(item, "lat"), number, sizeof number));
        f->longitude = atof(words(member(item, "lon"), number, sizeof number));
        if (!*number || !(fabs(f->latitude) <= 90) || !(fabs(f->longitude) <= 180)) continue;
        describe(item, f);
        if (!*f->name) continue;
        f->metres = here ? apart(lat, lon, f->latitude, f->longitude) : 0;
        // Nobody should go to King's Cross and find themselves in Houston.
        char country[40];
        size_t used = strlen(f->address);
        if ((!here || f->metres > FAR_M) && *words(member(member(item, "address"), "country"), country, sizeof country) && strcmp(country, f->name))
            snprintf(f->address + used, sizeof f->address - used, "%s%s", used ? ", " : "", country);
        // A street comes once for each of its pieces.
        bool twice = false;
        for (int i = 0; i < count; ++i)
            twice |= !strcmp(found[i].name, f->name) && apart(found[i].latitude, found[i].longitude, f->latitude, f->longitude) < 400;
        count += !twice;
    }
    return true;
}

// ---- Trains. National Rail says "On time", "Delayed" or "Cancelled" in place of a time. ----

static bool is_time(const char *s)
{
    return isdigit((unsigned char)s[0]) && isdigit((unsigned char)s[1]) && s[2] == ':' && isdigit((unsigned char)s[3]) && isdigit((unsigned char)s[4]);
}

// As find.h has an expected time. Empty stays empty.
static const char *expected(const char *value, const char *planned, char out[6])
{
    char said[24];
    words(value, said, sizeof said);
    if (is_time(said)) snprintf(out, 6, "%.5s", said);
    else snprintf(out, 6, "%s", !strcmp(said, "On time") ? planned : !strcmp(said, "Cancelled") ? "x" : *said ? "?" : "");
    return out;
}

static const char *planned(const char *value, char out[6])
{
    char said[24];
    snprintf(out, 6, "%.5s", is_time(words(value, said, sizeof said)) ? said : "");
    return out;
}

static bool yes(const char *value) { return value && !strncmp(value, "true", 4); }

// A train that divides has a list for each part. This one is the part that goes to, or comes from, the station.
static const char *stop_in(const char *parts, const char *code, const char **list)
{
    for (const char *part = first(parts); part; part = after(part)) {
        *list = member(part, "callingPoint");
        for (const char *stop = first(*list); stop; stop = after(stop)) {
            char is[8];
            if (!strcmp(words(member(stop, "crs"), is, sizeof is), code)) return stop;
        }
    }
    return NULL;
}

static bool add_stop(const char *code, const char *name, const char *plan, const char *now, bool was)
{
    return add("S\t%s\t%s\t%s\t%s\t%s\n", code, name, plan, now, was ? "1" : "");
}

static bool add_stops(const char *from, const char *until, bool also)
{
    for (const char *stop = from; stop && (stop != until || also); stop = after(stop)) {
        char code[8], name[40], plan[6], now[6];
        bool was = *words(member(stop, "at"), name, sizeof name);
        planned(member(stop, "st"), plan);
        expected(member(stop, was ? "at" : "et"), plan, now);
        words(member(stop, "crs"), code, sizeof code);
        words(member(stop, "locationName"), name, sizeof name);
        if (!add_stop(code, name, plan, yes(member(stop, "isCancelled")) ? "x" : now, was)) return false;
        if (stop == until) break;
    }
    return true;
}

static bool trains(const char *ask)
{
    char what, from[4], to[4], wanted[6], key[FIND_KEY], url[300], query[24], header[FIND_KEY + 24], rest;
    int offset, window;
    if (sscanf(ask, "%c %3[A-Z] %3[A-Z] %5s %d %d %128[A-Za-z0-9_-]%c", &what, from, to, wanted, &offset, &window, key, &rest) != 7) return false;
    if ((what != 'd' && what != 'a') || abs(offset) > 119 || window < 1 || window > 120) return false;
    bool leaves = what == 'd';
    snprintf(url, sizeof url, "https://api1.raildata.org.uk/1010-live-arrival-and-departure-boards-arr-and-dep1_1/LDBWS/api/20220120/"
             "GetArrDepBoardWithDetails/%s?numRows=10&filterCrs=%s&filterType=%s&timeOffset=%d", leaves ? from : to, leaves ? to : from,
             leaves ? "to" : "from", offset);
    snprintf(query, sizeof query, "timeWindow=%d", window);
    snprintf(header, sizeof header, "x-apikey: %s\n", key);
    if (!load_with(header, url, query)) return refused && add("R\n");
    if (!member(loaded, "crs")) return false;
    char here[40];
    words(member(loaded, "locationName"), here, sizeof here);
    for (int bus = 0; bus < 2; ++bus) {
        for (const char *t = first(member(loaded, bus ? "busServices" : "trainServices")); t; t = after(t)) {
            char std[6], etd[6], sta[6], eta[6], platform[8], company[40], ends[40], why[ADDRESS], far[24];
            const char *list = NULL, *stop = stop_in(member(t, leaves ? "subsequentCallingPoints" : "previousCallingPoints"), leaves ? to : from, &list);
            if (!stop) continue;
            bool off = yes(member(t, "isCancelled")), was = *words(member(stop, "at"), far, sizeof far);
            const char *other = member(stop, was ? "at" : "et");
            planned(member(stop, "st"), leaves ? sta : std);
            expected(other, leaves ? sta : std, leaves ? eta : etd);
            planned(member(t, leaves ? "std" : "sta"), leaves ? std : sta);
            expected(member(t, leaves ? "etd" : "eta"), leaves ? std : sta, leaves ? etd : eta);
            if (yes(member(stop, "isCancelled")) || yes(member(t, "filterLocationCancelled"))) off = true;
            words(member(t, "platform"), platform, sizeof platform);
            words(member(t, "operator"), company, sizeof company);
            words(member(first(member(t, "destination")), "locationName"), ends, sizeof ends);
            words(member(t, off ? "cancelReason" : "delayReason"), why, sizeof why);
            if (!add("T\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n", std, etd, sta, eta, platform, off ? "x" : bus ? "b" : "", company, ends, why)) return true;
            if (strcmp(std, wanted)) continue;
            if (leaves) add_stop(from, here, std, etd, false);
            add_stops(leaves ? first(list) : stop, leaves ? stop : NULL, true);
            if (!leaves) add_stop(to, here, sta, eta, false);
        }
    }
    return true;
}

#define OSM "https://nominatim.openstreetmap.org/"
static bool look_for(char what, bool here, double lat, double lon, const char *language, const char *text)
{
    char url[512], query[FIND_ASK_MAX + 16];
    if (what == 'w') {
        snprintf(url, sizeof url, "https://%s.wikipedia.org/w/rest.php/v1/search/title?limit=%d", language, FIND_RESULTS);
        snprintf(query, sizeof query, "q=%s", text);
        if (!load(url, query)) return false;
        const char *pages = member(loaded, "pages");
        if (!pages) return false;
        for (const char *page = first(pages); page; page = after(page)) {
            char title[NAME * 2], about[ADDRESS];
            words(member(page, "title"), title, sizeof title);
            if (*title && !add("%s\t%s\n", title, words(member(page, "description"), about, sizeof about))) break;
        }
        return true;
    }
    if (what == 'a') {
        snprintf(url, sizeof url, OSM "reverse?format=jsonv2&zoom=18&lat=%.5f&lon=%.5f", lat, lon);
        snprintf(query, sizeof query, "accept-language=%s", language);
        struct found f;
        if (!here || !load(url, query)) return false;
        describe(loaded, &f);
        return !*f.name || add("%.6f\t%.6f\t%s\t%s\n", lat, lon, f.name, f.address);
    }
    if (what == 't') return trains(text);
    // For a kind of place look around the corner first, and then in the whole town.
    for (int wide = 0; wide < (what == 'n' ? 2 : 1); ++wide) {
        double up = what == 'p' ? 0.5 : wide ? 0.09 : 0.012, across = up / fmax(cos(lat * 0.0174533), 0.1);
        int n = snprintf(url, sizeof url, OSM "search?format=jsonv2&addressdetails=1&limit=%d&accept-language=%s", what == 'n' ? 40 : 10, language);
        int digits = what == 'p' ? 1 : 4;   // By name, the region is enough to go by. Nobody needs the street.
        if (here) n += snprintf(url + n, sizeof url - (size_t)n, "&viewbox=%.*f,%.*f,%.*f,%.*f%s", digits, lon - across, digits, lat + up,
                                digits, lon + across, digits, lat - up, what == 'n' ? "&bounded=1" : "");
        snprintf(query, sizeof query, what == 'n' ? "q=[amenity=%s]" : "q=%s", text);
        if (what == 'n' && strchr(text, '=')) snprintf(query, sizeof query, "q=[%s]", text);
        if (wide) sleep(1);         // OpenStreetMap asks for no more than one a second
        if ((what == 'n' && !here) || !load(url, query) || !places(loaded, here, lat, lon)) return false;
        if (count >= 3) break;
    }
    if (what == 'n') qsort(found, (size_t)count, sizeof *found, nearer);
    for (int i = 0; i < count && i < FIND_RESULTS; ++i)
        add("%.6f\t%.6f\t%s\t%s\n", found[i].latitude, found[i].longitude, found[i].name, found[i].address);
    return true;
}

int main(void)
{
    char ask[FIND_ASK_MAX + 1], *line[4] = { ask };
    struct timeval wait = { .tv_sec = 5 };
    setsockopt(0, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    ssize_t n = recv(0, ask, sizeof ask - 1, 0);
    if (n <= 0) return 1;
    ask[n] = 0;
    for (int i = 1; i < 4; ++i) {
        line[i] = strchr(line[i - 1], '\n');
        if (!line[i]) return 1;
        *line[i]++ = 0;
    }
    double lat = 0, lon = 0;
    bool here = sscanf(line[1], "%lf %lf", &lat, &lon) == 2 && fabs(lat) <= 90 && fabs(lon) <= 180;
    const char *language = line[2];
    if (strlen(ask) != 1 || !strchr("pnawt", *ask) || strlen(language) != 2 || !islower((unsigned char)language[0]) ||
        !islower((unsigned char)language[1]) || (*line[3] == 0) != (*ask == 'a')) return 1;
    if (*ask == 'n') for (const char *c = line[3]; *c; ++c) if (!islower((unsigned char)*c) && !strchr("_=", *c)) return 1;
    if (!look_for(*ask, here, lat, lon, language, line[3])) strcpy(answer, "no\n");
    return send(0, answer, strlen(answer), MSG_NOSIGNAL) == (ssize_t)strlen(answer) ? 0 : 1;
}
