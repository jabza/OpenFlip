// Calendars on a server that speaks CalDAV (RFC 4791), as Google does.
#define _GNU_SOURCE
#include "sync.h"
#include "text.h"
#include <expat.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// The span that's kept here, and how often it moves along. What doesn't repeat is
// known further ahead.
enum { BACK = 45 * DAY_S, AHEAD = 400 * DAY_S, FAR = 3650 * DAY_S, ANEW = 30 * DAY_S };
enum { AT_ONCE = 25, CALENDARS = 40 };
enum { OP_SAVED = 4, OP_REMOVED, OP_ANSWER };
enum { ONCE_MORE = -1 };     // In place of how it repeats, for a new event that is there already

// --- answers ---

// One entry of an answer. What the server doesn't say is empty.
struct item {
    char href[512], name[MAIL_NAME], tag[256], etag[128], principal[512], home[512];
    bool calendar, limited, events, rights, writes;
    struct text data;
};
typedef void dav_item(void *ctx, struct item *item);
struct reading {
    XML_Parser parser;
    struct item item;
    char *to;                // Where the text goes that comes now
    size_t room, used;
    bool data;
    enum { NOWHERE, IN_PRINCIPAL, IN_HOME, IN_RIGHTS, IN_PARTS } in;
    dav_item *found;
    void *ctx;
};
#define D "DAV:|"
#define C "urn:ietf:params:xml:ns:caldav|"

static void XMLCALL opened(void *ctx, const XML_Char *name, const XML_Char **values)
{
    struct reading *r = ctx;
    struct item *i = &r->item;
#define INTO(field) (r->to = i->field, r->room = sizeof i->field, r->used = 0, *i->field = 0)
    r->to = NULL;
    r->data = false;
    if (!strcmp(name, D "response")) {
        text_free(&i->data);
        memset(i, 0, sizeof *i);
        r->in = NOWHERE;
    } else if (!strcmp(name, D "href")) {
        if (r->in == IN_PRINCIPAL) INTO(principal);
        else if (r->in == IN_HOME) INTO(home);
        else if (!*i->href) INTO(href);
    } else if (!strcmp(name, D "displayname")) INTO(name);
    else if (!strcmp(name, "http://calendarserver.org/ns/|getctag")) INTO(tag);
    else if (!strcmp(name, D "getetag")) INTO(etag);
    else if (!strcmp(name, C "calendar-data")) r->data = true;
    else if (!strcmp(name, C "calendar")) i->calendar = true;
    else if (!strcmp(name, D "current-user-principal")) r->in = IN_PRINCIPAL;
    else if (!strcmp(name, C "calendar-home-set")) r->in = IN_HOME;
    else if (!strcmp(name, D "current-user-privilege-set")) r->in = IN_RIGHTS, i->rights = true;
    else if (!strcmp(name, C "supported-calendar-component-set")) r->in = IN_PARTS;
    else if (r->in == IN_RIGHTS && (!strcmp(name, D "write") || !strcmp(name, D "write-content") || !strcmp(name, D "all"))) i->writes = true;
    else if (r->in == IN_PARTS && !strcmp(name, C "comp"))
        for (i->limited = true; *values; values += 2) i->events |= !strcmp(values[0], "name") && !strcmp(values[1], "VEVENT");
}
static void XMLCALL closed(void *ctx, const XML_Char *name)
{
    struct reading *r = ctx;
    r->to = NULL;
    r->data = false;
    if (!strcmp(name, D "current-user-principal") || !strcmp(name, C "calendar-home-set") || !strcmp(name, D "current-user-privilege-set") ||
        !strcmp(name, C "supported-calendar-component-set")) r->in = NOWHERE;
    if (!strcmp(name, D "response") && *r->item.href) r->found(r->ctx, &r->item);
}
static void XMLCALL words(void *ctx, const XML_Char *s, int n)
{
    struct reading *r = ctx;
    if (r->data) text_add(&r->item.data, s, (size_t)n);
    if (!r->to || r->used + (size_t)n >= r->room) return;
    memcpy(r->to + r->used, s, (size_t)n);
    r->to[r->used += (size_t)n] = 0;
}
// Nothing here needs entities of its own, and they can be made to grow without end.
static void XMLCALL declares(void *ctx, const XML_Char *name, const XML_Char *system, const XML_Char *public, int inside)
{
    (void)name, (void)system, (void)public, (void)inside;
    XML_StopParser(((struct reading *)ctx)->parser, XML_FALSE);
}
static bool read_piece(void *ctx, const char *bytes, size_t size)
{
    return XML_Parse(((struct reading *)ctx)->parser, bytes, (int)size, 0) == XML_STATUS_OK;
}

static enum mail_trouble trouble(const struct web *w)
{
    if (!w->status) return w->why == WIRE_UNSAFE ? MAIL_REFUSED : MAIL_OFFLINE;
    if (w->status == 401) return MAIL_SIGN_IN;
    if (w->status == 429 || w->status >= 500) return MAIL_OFFLINE; // Later
    return w->status >= 200 && w->status < 300 ? MAIL_FINE : MAIL_REFUSED;
}

static enum mail_trouble ask(struct sync *s, const char *method, const char *url, int depth, const char *body, dav_item *found, void *ctx)
{
    struct reading *r = calloc(1, sizeof *r);
    if (!r || !(r->parser = XML_ParserCreateNS(NULL, '|'))) return free(r), MAIL_FULL;
    r->found = found;
    r->ctx = ctx;
    XML_SetUserData(r->parser, r);
    XML_SetElementHandler(r->parser, opened, closed);
    XML_SetCharacterDataHandler(r->parser, words);
    XML_SetStartDoctypeDeclHandler(r->parser, declares);
    const char *headers[] = { "Content-Type: application/xml; charset=utf-8", depth ? "Depth: 1" : "Depth: 0", NULL };
    web_do(&s->web, method, url, s->user, s->secret, headers, body, strlen(body), read_piece, r);
    enum mail_trouble why = trouble(&s->web);
    store_pause(s->store);
    if (why == MAIL_FINE && XML_Parse(r->parser, "", 0, 1) != XML_STATUS_OK) why = MAIL_REFUSED; // A page for people, or only half of it
#ifdef MAIL_TEST
    if (getenv("OPENFLIP_MAIL_SAY")) fprintf(stderr, "%s %s %ld %d\n", method, url, s->web.status, why);
#endif
    text_free(&r->item.data);
    XML_ParserFree(r->parser);
    free(r);
    return why;
}

// --- which calendars there are ---

#define NAMES "xmlns:d=\"DAV:\" xmlns:c=\"urn:ietf:params:xml:ns:caldav\" xmlns:s=\"http://calendarserver.org/ns/\""
#define WHO "<d:propfind " NAMES "><d:prop><d:current-user-principal/><c:calendar-home-set/><d:resourcetype/></d:prop></d:propfind>"
#define LIST "<d:propfind " NAMES "><d:prop><d:displayname/><d:resourcetype/><s:getctag/><d:current-user-privilege-set/>" \
             "<c:supported-calendar-component-set/></d:prop></d:propfind>"

struct who { char principal[512], home[512]; bool calendar; };
static void who_item(void *ctx, struct item *i)
{
    struct who *w = ctx;
    if (*i->principal) COPY(w->principal, i->principal);
    if (*i->home) COPY(w->home, i->home);
    w->calendar |= i->calendar;
}

struct found { struct sync *s; struct one { int64_t id; char url[512], tag[256]; } list[CALENDARS]; int count; bool failed; };
static void list_item(void *ctx, struct item *i)
{
    struct found *f = ctx;
    char url[512];
    if (!i->calendar || (i->limited && !i->events) || f->count == CALENDARS || !web_join(url, sizeof url, f->s->web.where, i->href)) return;
    struct store *db = f->s->store;
    store_batch(db);
    char name[MAIL_NAME];
    COPY(name, *i->name ? i->name : f->s->address);
    store_run(db, "INSERT INTO calendars(account, remote, name, writable) VALUES(?1,?2,?3,?4) ON CONFLICT(account, remote) DO UPDATE SET name=?3, writable=?4",
              "issi", f->s->account, url, name, (int64_t)(!i->rights || i->writes));
    struct one *o = &f->list[f->count];
    o->id = store_number(db, 0, "SELECT id FROM calendars WHERE account=? AND remote=?", "is", f->s->account, url);
    COPY(o->url, url);
    COPY(o->tag, i->tag);
    if (o->id) ++f->count;
}

static void remember_home(struct sync *s, const char *home)
{
    COPY(s->home, home);
    store_run(s->store, "UPDATE accounts SET home=? WHERE id=?", "si", home, s->account);
}

static enum mail_trouble find_home(struct sync *s)
{
    struct who w = {0};
    enum mail_trouble why = ask(s, "PROPFIND", s->dav, 0, WHO, who_item, &w);
    char url[512];
    if (why != MAIL_FINE) return why;
    if (!*w.home && *w.principal && web_join(url, sizeof url, s->web.where, w.principal)) {
        why = ask(s, "PROPFIND", url, 0, WHO, who_item, &w);
        if (why != MAIL_FINE) return why;
    }
    if (*w.home && web_join(url, sizeof url, s->web.where, w.home)) remember_home(s, url);
    else if (w.calendar) remember_home(s, s->web.where);
    else return MAIL_REFUSED;
    return MAIL_FINE;
}

static enum mail_trouble list_calendars(struct sync *s, struct found *f)
{
    enum mail_trouble why = *s->home ? MAIL_FINE : find_home(s);
    if (why == MAIL_FINE) why = ask(s, "PROPFIND", s->home, 1, LIST, list_item, f);
    if (s->kind == MAIL_GOOGLE && (why == MAIL_REFUSED || (why == MAIL_FINE && !f->count))) {
        // The main one always has this address.
        char url[300];
        snprintf(url, sizeof url, "%.250s", s->dav);
        char *end = strstr(url, "/user/");
        if (end) strcpy(end, "/events/");
        f->count = 0;
        why = ask(s, "PROPFIND", url, 0, LIST, list_item, f);
        if (why == MAIL_FINE && f->count) remember_home(s, url);
    }
    if (why == MAIL_REFUSED) remember_home(s, ""); // Look for it again next time.
    if (why != MAIL_FINE || !f->count) return why;
    char gone[40 * CALENDARS + 100], *c = gone + sprintf(gone, "DELETE FROM calendars WHERE account=? AND id NOT IN (0");
    for (int i = 0; i < f->count; ++i) c += sprintf(c, ",%" PRId64, f->list[i].id);
    strcpy(c, ")");
    store_run(s->store, gone, "i", s->account);
    return MAIL_FINE;
}

// --- what's in one ---

struct keeping { struct store *db; int64_t series; };
static void keep_time(void *ctx, const struct ics_event *e)
{
    struct keeping *k = ctx;
    store_run(k->db, "INSERT INTO events(series, which, start, end, all_day, repeats, remind, title, place) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9)"
                     " ON CONFLICT(series, which) DO UPDATE SET start=?3, end=?4, all_day=?5, repeats=?6, remind=?7, title=?8, place=?9, seen=1", "iiiiiiiss",
              k->series, e->which, e->start, e->end, (int64_t)e->all_day, (int64_t)e->repeats, (int64_t)e->remind, e->title, e->place);
}
// Works out all its times. Those that were there before keep their number.
static bool spread(struct store *db, int64_t series, const char *source, const char *me)
{
    struct keeping k = { .db = db, .series = series };
    struct ics_series is;
    int64_t now = (int64_t)time(NULL);
    store_run(db, "UPDATE events SET seen=0 WHERE series=?", "i", series);
    bool good = ics_times(source, me, now - BACK, now + AHEAD, &is, keep_time, &k);
    store_run(db, "DELETE FROM events WHERE series=? AND NOT seen", "i", series);
    store_run(db, "UPDATE series SET uid=?, reply=? WHERE id=?", "sii", is.uid, (int64_t)is.reply, series);
    return good;
}

struct filling { struct sync *s; int64_t calendar; };
static void tag_item(void *ctx, struct item *i)
{
    struct filling *f = ctx;
    char url[512];
    if (*i->etag && web_join(url, sizeof url, f->s->web.where, i->href))
        store_run(f->s->store, "INSERT OR REPLACE INTO temp.inside(remote, etag) VALUES(?,?)", "ss", url, i->etag);
}
static void event_item(void *ctx, struct item *i)
{
    struct filling *f = ctx;
    struct store *db = f->s->store;
    char url[512];
    if (!i->data.size || !web_join(url, sizeof url, f->s->web.where, i->href)) return;
    store_batch(db);
    // Changed here a moment ago: that goes there first, and then it's read again.
    if (store_number(db, 0, "SELECT 1 FROM ops o JOIN series s ON s.id=o.item WHERE o.kind IN (4, 5) AND s.calendar=? AND s.remote=?", "is", f->calendar, url)) return;
    store_run(db, "INSERT INTO series(calendar, remote, etag) VALUES(?1,?2,?3) ON CONFLICT(calendar, remote) DO UPDATE SET etag=?3, source=''", "iss", f->calendar, url, i->etag);
    int64_t series = store_number(db, 0, "SELECT id FROM series WHERE calendar=? AND remote=?", "is", f->calendar, url);
    spread(db, series, i->data.data, f->s->address);
}

static void escape(struct text *out, const char *s)
{
    for (; *s; ++s) {
        if (*s == '&') text_put(out, "&amp;");
        else if (*s == '<') text_put(out, "&lt;");
        else if (*s == '>') text_put(out, "&gt;");
        else text_add(out, s, 1);
    }
}
static const char *path_of(const char *url)
{
    const char *host = strstr(url, "://"), *path = host ? strchr(host + 3, '/') : NULL;
    return path ? path : url;
}

static enum mail_trouble fill(struct sync *s, const struct one *c, bool anew)
{
    struct store *db = s->store;
    struct filling f = { .s = s, .calendar = c->id };
    time_t now = time(NULL), from = now - BACK, to = now + FAR;
    struct tm a, b;
    char begin[32], end[32];
    strftime(begin, sizeof begin, "%Y%m%dT000000Z", gmtime_r(&from, &a));
    strftime(end, sizeof end, "%Y%m%dT000000Z", gmtime_r(&to, &b));
    struct text body = {0};
    text_format(&body, "<c:calendar-query " NAMES "><d:prop><d:getetag/></d:prop><c:filter><c:comp-filter name=\"VCALENDAR\"><c:comp-filter name=\"VEVENT\">"
                       "<c:time-range start=\"%s\" end=\"%s\"/></c:comp-filter></c:comp-filter></c:filter></c:calendar-query>", begin, end);
    store_run(db, "CREATE TEMP TABLE IF NOT EXISTS inside(remote TEXT PRIMARY KEY, etag TEXT NOT NULL)", "");
    store_run(db, "DELETE FROM temp.inside", "");
    enum mail_trouble why = body.bad ? MAIL_FULL : ask(s, "REPORT", c->url, 1, body.data, tag_item, &f);
    text_free(&body);
    if (why != MAIL_FINE) return why;
    store_begin(db);
    // What was made here and isn't there yet stays.
    store_run(db, "DELETE FROM series WHERE calendar=? AND source='' AND remote NOT IN (SELECT remote FROM temp.inside)", "i", c->id);
    if (!anew) store_run(db, "DELETE FROM temp.inside WHERE etag=(SELECT etag FROM series WHERE calendar=? AND series.remote=inside.remote)", "i", c->id);
    store_commit(db, true);
    while (why == MAIL_FINE) {
        char last[512] = "";
        int n = 0;
        text_put(&body, "<c:calendar-multiget " NAMES "><d:prop><d:getetag/><c:calendar-data/></d:prop>");
        sqlite3_stmt *q = store_ask(db, "SELECT remote FROM temp.inside ORDER BY remote LIMIT ?", "i", (int64_t)AT_ONCE);
        for (; store_row(q); ++n) {
            STORE_TEXT(last, q, 0);
            text_put(&body, "<d:href>");
            escape(&body, path_of(last));
            text_put(&body, "</d:href>");
        }
        store_done(db, q);
        text_put(&body, "</c:calendar-multiget>");
        if (n && body.bad) why = MAIL_FULL;
        if (n && why == MAIL_FINE) {
            why = ask(s, "REPORT", c->url, 1, body.data, event_item, &f);
            store_run(db, "DELETE FROM temp.inside WHERE remote<=?", "s", last);
        }
        text_free(&body);
        if (!n) break;
        if (s->changed) s->changed(s->ctx);
    }
    if (why == MAIL_FINE) store_run(db, anew ? "UPDATE calendars SET state=?, filled=? WHERE id=?" : "UPDATE calendars SET state=?1 WHERE id=?3", "sii", c->tag, (int64_t)now, c->id);
    return why;
}

// --- what was done here ---

static bool take_all(void *ctx, const char *bytes, size_t size)
{
    text_add(ctx, bytes, size);
    return !((struct text *)ctx)->bad;
}
static enum mail_trouble put(struct sync *s, const char *url, const struct text *source, const char *etag)
{
    char match[160];
    snprintf(match, sizeof match, etag ? "If-Match: %s" : "If-None-Match: *", etag);
    const char *headers[] = { "Content-Type: text/calendar; charset=utf-8", match, NULL };
    if (source->bad || !source->data) return MAIL_REFUSED;
    web_do(&s->web, "PUT", url, s->user, s->secret, !etag || *etag ? headers : (const char *[]){ headers[0], NULL }, source->data, source->size, NULL, NULL);
    return trouble(&s->web);
}

static void note(struct store *s, int64_t account, int kind, int64_t item, int64_t target)
{
    store_run(s, "INSERT INTO ops(account, kind, item, target) VALUES(?,?,?,?)", "iiii", account, (int64_t)kind, item, target);
}

struct doing { int64_t op, item, target; int kind, tries; };

static enum mail_trouble do_event(struct sync *s, const struct doing *d)
{
    struct store *db = s->store;
    sqlite3_stmt *q = store_ask(db, "SELECT remote, source FROM series WHERE id=?", "i", d->item);
    char url[512];
    struct text source = {0}, made = {0};
    bool there = store_row(q);
    if (there) {
        STORE_TEXT(url, q, 0);
        text_put(&source, (const char *)sqlite3_column_text(q, 1));
    }
    store_done(db, q);
    if (!there) return text_free(&source), MAIL_FINE;
    enum mail_trouble why;
    int64_t now = (int64_t)time(NULL);
    if (d->kind == OP_SAVED && source.size) {
        why = put(s, url, &source, d->target == ONCE_MORE ? "" : NULL);
        if (s->web.status == 412) why = MAIL_FINE; // It arrived the last time.
        if (why == MAIL_FINE) {
            store_run(db, "UPDATE series SET source='', etag='' WHERE id=? AND source=?", "is", d->item, source.data);
            // Changed here while it was on its way
            if (!sqlite3_changes(db->db)) note(db, s->account, OP_SAVED, d->item, ONCE_MORE);
        }
    } else if (d->kind == OP_REMOVED && !d->target) {
        web_do(&s->web, "DELETE", url, s->user, s->secret, NULL, NULL, 0, NULL, NULL);
        why = s->web.status == 404 || s->web.status == 410 ? MAIL_FINE : trouble(&s->web);
        if (why == MAIL_FINE) store_run(db, "DELETE FROM series WHERE id=?", "i", d->item);
    } else {
        source.size = 0;
        web_do(&s->web, "GET", url, s->user, s->secret, NULL, NULL, 0, take_all, &source);
        why = source.bad ? MAIL_FULL : trouble(&s->web);
        bool gone = s->web.status == 404 || s->web.status == 410, good = false;
        char etag[128];
        COPY(etag, s->web.etag);
        if (why == MAIL_FINE && d->kind == OP_REMOVED) good = ics_without(&made, source.data, d->target, now);
        else if (why == MAIL_FINE && d->kind == OP_ANSWER) good = ics_reply(&made, source.data, s->address, (int)d->target, now);
        else if (why == MAIL_FINE) {
            struct ics_event e = {0};
            q = store_ask(db, "SELECT start, end, all_day, remind, title, place FROM events WHERE series=?", "i", d->item);
            good = store_row(q);
            if (good) {
                e = (struct ics_event){ .start = sqlite3_column_int64(q, 0), .end = sqlite3_column_int64(q, 1), .all_day = sqlite3_column_int(q, 2), .remind = sqlite3_column_int(q, 3) };
                STORE_TEXT(e.title, q, 4);
                STORE_TEXT(e.place, q, 5);
            }
            store_done(db, q);
            good = good && ics_change(&made, source.data, &e, (int)d->target, now); // The target is how it repeats.
        }
        if (good) why = put(s, url, &made, etag);
        else if (why == MAIL_FINE) why = MAIL_REFUSED;
        if (gone) why = MAIL_FINE;
        if (why == MAIL_FINE) store_run(db, "UPDATE series SET etag='' WHERE id=?", "i", d->item);
    }
    if (why == MAIL_FINE) store_run(db, "UPDATE calendars SET state='' WHERE id=(SELECT calendar FROM series WHERE id=?)", "i", d->item);
    text_free(&source);
    text_free(&made);
    return why;
}

// An answer goes into the calendar, and the server tells whoever invited. If the
// event isn't there, it goes to them as a mail.
static enum mail_trouble do_answer(struct sync *s, struct doing *d)
{
    struct store *db = s->store;
    sqlite3_stmt *q = store_ask(db, "SELECT s.id FROM invites i JOIN series s ON s.uid=i.uid JOIN calendars c ON c.id=s.calendar WHERE i.mail=? AND i.uid!='' AND c.account=? AND c.writable",
                                "ii", d->item, s->account);
    int64_t series = store_row(q) ? sqlite3_column_int64(q, 0) : 0, mail = d->item;
    store_done(db, q);
    if (series) {
        struct doing there = *d;
        there.item = series;
        enum mail_trouble why = do_event(s, &there);
        if (why != MAIL_REFUSED) {
            if (why == MAIL_FINE) store_run(db, "UPDATE invites SET reply=? WHERE mail=?", "ii", d->target, mail);
            return why;
        }
    }
    struct text source = {0}, made = {0};
    char organiser[MAIL_ADDRESS] = "", answer[MAIL_SUBJECT] = "";
    q = store_ask(db, "SELECT source, organiser, answer FROM invites WHERE mail=?", "i", mail);
    if (store_row(q)) {
        text_put(&source, (const char *)sqlite3_column_text(q, 0));
        STORE_TEXT(organiser, q, 1);
        STORE_TEXT(answer, q, 2);
    }
    store_done(db, q);
    if (mime_mailbox(organiser) && source.size && ics_answer(&made, source.data, s->address, s->name, (int)d->target, (int64_t)time(NULL))) {
        store_run(db, "INSERT INTO drafts(id, account, about, how, state, recipients, subject, text, file, time, calendar)"
                      " VALUES((SELECT max(coalesce(max(id), 0), ?2*1000) + 1 FROM drafts),?1,0,0,?3,?4,?5,?5,'',?2*1000,?6)", "iiisss",
                  s->account, (int64_t)time(NULL), (int64_t)MAIL_WAITING, organiser, answer, made.data);
        store_run(db, "UPDATE invites SET reply=? WHERE mail=?", "ii", d->target, mail);
    }
    text_free(&source);
    text_free(&made);
    return MAIL_FINE;
}

static enum mail_trouble do_all(struct sync *s, bool answers, bool *any)
{
    for (;;) {
        sqlite3_stmt *q = store_ask(s->store, answers ? "SELECT id, kind, item, target, tries FROM ops WHERE account=? AND kind=6 ORDER BY id LIMIT 1" :
                                                        "SELECT id, kind, item, target, tries FROM ops WHERE account=? AND kind IN (4, 5) ORDER BY id LIMIT 1", "i", s->account);
        bool more = store_row(q);
        struct doing d = {0};
        if (more) d = (struct doing){ .op = sqlite3_column_int64(q, 0), .kind = sqlite3_column_int(q, 1), .item = sqlite3_column_int64(q, 2),
                                      .target = sqlite3_column_int64(q, 3), .tries = sqlite3_column_int(q, 4) };
        store_done(s->store, q);
        if (!more) return MAIL_FINE;
        enum mail_trouble why = d.kind == OP_ANSWER ? do_answer(s, &d) : do_event(s, &d);
        if (why == MAIL_OFFLINE || why == MAIL_SIGN_IN) return why;
        if (why != MAIL_FINE && d.tries < 2) {
            store_run(s->store, "UPDATE ops SET tries=tries+1 WHERE id=?", "i", d.op);
            return why;
        }
        *any = true;
        store_begin(s->store);
        store_run(s->store, "DELETE FROM ops WHERE id=?", "i", d.op);
        if (why != MAIL_FINE) {
            // It won't have it. What the server has comes back.
            store_run(s->store, "UPDATE calendars SET state='' WHERE id=(SELECT calendar FROM series WHERE id=?)", "i", d.item);
            store_run(s->store, "UPDATE series SET etag='', source='' WHERE id=?", "i", d.item);
        }
        store_commit(s->store, true);
    }
}

enum mail_trouble sync_calendars(struct sync *s)
{
    struct store *db = s->store;
    bool any = false;
    // Without a calendar there an answer still goes as a mail.
    if (!*s->dav) return do_all(s, true, &any);
    enum mail_trouble why = do_all(s, false, &any);
    struct found *f = calloc(1, sizeof *f);
    if (!f) return MAIL_FULL;
    f->s = s;
    if (why == MAIL_FINE) why = list_calendars(s, f);
    for (int round = 0; round < 2 && why == MAIL_FINE; ++round) {
        for (int i = 0; i < f->count && why == MAIL_FINE; ++i) {
            struct one *c = &f->list[i];
            char state[256] = "";
            int64_t filled = 0;
            sqlite3_stmt *q = store_ask(db, "SELECT state, filled FROM calendars WHERE id=? AND shown", "i", c->id);
            bool shown = store_row(q);
            if (shown) STORE_TEXT(state, q, 0), filled = sqlite3_column_int64(q, 1);
            store_done(db, q);
            bool anew = filled < (int64_t)time(NULL) - ANEW || filled > (int64_t)time(NULL) + DAY_S;
            if (!shown || (*c->tag && !strcmp(c->tag, state) && !anew) || (round && *state)) continue;
            why = fill(s, c, anew);
        }
        any = false;
        if (round || why != MAIL_FINE) break;
        why = do_all(s, true, &any);
        if (!any) break;
    }
    free(f);
    return why;
}

// --- changes from the screens ---

static int64_t account_of(struct store *s, int64_t calendar) { return store_number(s, 0, "SELECT account FROM calendars WHERE id=? AND writable", "i", calendar); }

bool sync_event_save(struct store *s, const struct agenda *e, const struct ics_zone *zone)
{
    struct ics_event to = { .start = e->start / 1000, .end = e->end / 1000, .all_day = e->all_day, .remind = e->remind };
    if (e->all_day) {
        to.start = (int64_t)(e->day - FIRST_DAY_OF_1970) * DAY_S;
        to.end = (int64_t)((e->last > e->day ? e->last : e->day) + 1 - FIRST_DAY_OF_1970) * DAY_S;
    }
    if (to.end < to.start) to.end = to.start;
    COPY(to.title, e->title);
    COPY(to.place, e->place);
    int64_t account, series;
    store_begin(s);
    bool good = false;
    if (e->id) {
        series = store_number(s, 0, "SELECT series FROM events WHERE id=? AND NOT repeats", "i", e->id);
        account = account_of(s, store_number(s, 0, "SELECT calendar FROM series WHERE id=?", "i", series));
        bool fresh = store_number(s, 0, "SELECT source!='' FROM series WHERE id=?", "i", series);
        good = series && account && store_run(s, "UPDATE events SET start=?2, end=?3, which=?2, all_day=?4, remind=?5, title=?6, place=?7 WHERE id=?1", "iiiiiss",
                                              e->id, to.start, to.end, (int64_t)to.all_day, (int64_t)to.remind, to.title, to.place);
        if (good && !fresh) note(s, account, OP_SAVED, series, e->repeat);
        if (good && fresh) {
            // It never left. So the new one goes instead.
            char uid[256];
            sqlite3_stmt *q = store_ask(s, "SELECT uid FROM series WHERE id=?", "i", series);
            if (store_row(q)) STORE_TEXT(uid, q, 0);
            store_done(s, q);
            struct text made = {0};
            good = ics_make(&made, &to, e->repeat, uid, zone, (int64_t)time(NULL)) && store_run(s, "UPDATE series SET source=? WHERE id=?", "si", made.data, series);
            text_free(&made);
        }
    } else {
        account = account_of(s, e->calendar);
        unsigned char random[16];
        char uid[64], file[80], folder[400] = "", remote[512], me[MAIL_ADDRESS] = "", *c = uid;
        sqlite3_randomness(sizeof random, random);
        for (size_t i = 0; i < sizeof random; ++i) c += sprintf(c, "%02x", random[i]);
        snprintf(file, sizeof file, "%s.ics", uid);
        sqlite3_stmt *q = store_ask(s, "SELECT c.remote, a.address FROM calendars c JOIN accounts a ON a.id=c.account WHERE c.id=?", "i", e->calendar);
        if (store_row(q)) STORE_TEXT(folder, q, 0), STORE_TEXT(me, q, 1);
        store_done(s, q);
        struct text made = {0};
        snprintf(remote, sizeof remote, "%s%s%s", folder, *folder && folder[strlen(folder)-1] == '/' ? "" : "/", file);
        good = account && ics_make(&made, &to, e->repeat, uid, zone, (int64_t)time(NULL)) &&
               store_run(s, "INSERT INTO series(calendar, remote, uid, source) VALUES(?,?,?,?)", "isss", e->calendar, remote, uid, made.data);
        series = good ? sqlite3_last_insert_rowid(s->db) : 0;
        good = good && spread(s, series, made.data, me);
        if (good) note(s, account, OP_SAVED, series, 0);
        text_free(&made);
    }
    return store_commit(s, good);
}

bool sync_event_delete(struct store *s, int64_t id)
{
    store_begin(s);
    int64_t series = store_number(s, 0, "SELECT series FROM events WHERE id=?", "i", id), which = store_number(s, 0, "SELECT which FROM events WHERE id=? AND repeats", "i", id);
    int64_t account = account_of(s, store_number(s, 0, "SELECT calendar FROM series WHERE id=?", "i", series));
    bool good = series && account && store_run(s, "DELETE FROM events WHERE id=?", "i", id);
    if (good) note(s, account, OP_REMOVED, series, which);
    return store_commit(s, good);
}

bool sync_answer(struct store *s, int64_t mail, enum mail_reply reply, const char *subject)
{
    store_begin(s);
    int64_t account = store_number(s, 0, "SELECT account FROM mails WHERE id=?", "i", mail);
    bool good = account && reply > MAIL_NO_REPLY && reply <= MAIL_NO && store_run(s, "UPDATE invites SET answer=? WHERE mail=?", "si", subject, mail);
    store_run(s, "DELETE FROM ops WHERE kind=6 AND item=?", "i", mail); // The last one counts.
    if (good) note(s, account, OP_ANSWER, mail, reply);
    return store_commit(s, good);
}
