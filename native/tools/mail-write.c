// Writing a mail: to whom, what about, the text, and then one look at all of it
// before it goes. Whatever was written is kept as a draft.
#include "app.h"
#include "lang.h"
#include "mail-tool.h"
#include "media.h"
#include "os.h"
#include "settings.h"
#include "text.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

enum { NOTE_MS = 3000, REPEAT_MS = 400 };
enum row { TO, FROM, SUBJECT, WORDS, ATTACHED, SEND, ROWS };

static enum { FORM, PEOPLE, ADD, TITLE, TEXT, DROP } page;
static bool flow;                   // From one field to the next, as in a new mail
static struct mail_draft draft;     // Being written
static struct mail_draft opened;    // As it was, to see whether there is anything to keep
static struct mail_account from[MAIL_ACCOUNTS];
static int senders;
static enum row shown[ROWS];
static struct ui_list form, people, found;
static char typed[MAIL_ADDRESS];
static struct ui_editor editor;
static int64_t ready_at;            // A second press of OK mustn't do the next thing already
static const char *note;
static int64_t note_until;

static void say(const char *what, int64_t now)
{
    note = what;
    note_until = now + NOTE_MS;
}
static bool noted(int64_t now) { return note && now < note_until; }
static bool is_back(enum handset_key k) { return k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT; }
static bool blank(const char *s) { return !s[strspn(s, " \n")]; }

// --- people ---

static const char *entry(const char *list, int i, int *size)
{
    while (*list) {
        list += strspn(list, ", ");
        *size = (int)strcspn(list, ",");
        if (*size && !i--) return list;
        list += *size;
    }
    return NULL;
}

bool mail_recipient(const char *list, int i, struct mail_person *out)
{
    int size;
    const char *one = entry(list, i, &size), *open = one ? memchr(one, '<', (size_t)size) : NULL;
    memset(out, 0, sizeof *out);
    if (!one) return false;
    int name = open ? (int)(open - one) : 0;
    while (name && one[name - 1] == ' ') --name;
    if (open) snprintf(out->address, sizeof out->address, "%.*s", (int)strcspn(open + 1, ">,"), open + 1);
    else snprintf(out->address, sizeof out->address, "%.*s", size, one);
    snprintf(out->name, sizeof out->name, "%.*s", name, one);
    return true;
}

const char *mail_recipients(const char *list)
{
    static char out[200];
    struct mail_person p;
    *out = 0;
    for (int i = 0; mail_recipient(list, i, &p); ++i) {
        size_t n = strlen(out);
        snprintf(out + n, sizeof out - n, "%s%s", i ? ", " : "", *p.name ? p.name : p.address);
    }
    return out;
}

static int recipients(void)
{
    struct mail_person p;
    int n = 0;
    while (mail_recipient(draft.to, n, &p)) ++n;
    return n;
}

static bool address_good(const char *s)
{
    const char *at = strchr(s, '@');
    return at && at != s && !strchr(at + 1, '@') && strchr(at, '.') && at[1] != '.' && s[strlen(s) - 1] != '.' && !strpbrk(s, " <>,\"");
}

// False if it's there already or the list is full.
static bool add_person(const struct mail_person *p)
{
    struct mail_person other;
    char name[MAIL_NAME];
    size_t n = strlen(draft.to);
    for (int i = 0; mail_recipient(draft.to, i, &other); ++i) if (!strcasecmp(other.address, p->address)) return false;
    COPY(name, p->name);
    for (char *c = name; *c; ++c) if (strchr(",<>\"", *c)) *c = ' ';
    if (n + strlen(name) + strlen(p->address) + 6 > sizeof draft.to) return false;
    snprintf(draft.to + n, sizeof draft.to - n, *name ? "%s%s <%s>" : "%s%s%s", n ? ", " : "", name, p->address);
    return true;
}

static void remove_person(int i)
{
    int size;
    char *one = (char *)entry(draft.to, i, &size);
    if (!one) return;
    char *rest = one + size;
    rest += strspn(rest, ", ");
    memmove(one, rest, strlen(rest) + 1);
    for (size_t n = strlen(draft.to); n && strchr(", ", draft.to[n - 1]);) draft.to[--n] = 0;
}

// --- the draft ---

static bool changed(void)
{
    return strcmp(draft.to, opened.to) || strcmp(draft.subject, opened.subject) || strcmp(draft.text, opened.text) ||
           strcmp(draft.file, opened.file) || draft.account != opened.account;
}

static void save(void)
{
    if (!draft.id || !changed()) return;
    draft.state = MAIL_DRAFT;
    opened = draft;
    mail_draft_save(&draft);
}

static void start(void)
{
    struct mail_account all[MAIL_ACCOUNTS];
    int n = mail_accounts(all);
    bool known = false;
    senders = 0;
    for (int i = 0; i < n; ++i) if (all[i].mail) from[senders++] = all[i];
    for (int i = 0; i < senders; ++i) known |= from[i].id == draft.account;
    if (!known) draft.account = senders ? from[0].id : 0;
    opened = draft;
    note = NULL;
}

static const char *sender(void)
{
    for (int i = 0; i < senders; ++i) if (from[i].id == draft.account) return from[i].address;
    return "";
}

static void edit(int which)
{
    char *field = which == ADD ? typed : which == TITLE ? draft.subject : draft.text;
    int size = which == ADD ? (int)sizeof typed : which == TITLE ? (int)sizeof draft.subject : (int)sizeof draft.text;
    if (which == ADD) *typed = 0;
    ui_editor_open(&editor, field, size);
    if (which == ADD) editor.mode = UI_LOWER;
    else editor.predict = setting(SET_predict) && !strcmp(lang_code(), "en");
    editor.multiline = which == TEXT;
    found = (struct ui_list){0};
    ready_at = os_now() + REPEAT_MS;
    page = which;
}

static void rows(void)
{
    enum row was = form.count ? shown[form.selected] : SEND;
    form.count = 0;
    for (enum row r = TO; r < ROWS; ++r) if (r != FROM || senders > 1) shown[form.count++] = r;
    for (int i = 0; i < form.count; ++i) if (shown[i] == was) form.selected = i;
}

static void show_form(enum row row)
{
    form = (struct ui_list){0};
    rows();
    for (int i = 0; i < form.count; ++i) if (shown[i] == row) form.selected = i;
    page = FORM;
    flow = false;
}

static void subject_of(const char *mark, const char *subject)
{
    // "Re:" and "Fwd:" stay as they are in every language, so that others find the thread.
    if (!strncasecmp(subject, mark, strlen(mark))) COPY(draft.subject, subject);
    else snprintf(draft.subject, sizeof draft.subject, "%s %.*s", mark, (int)sizeof draft.subject - 8, subject);
}

void mail_compose(enum mail_how how, const struct mail *about, bool all)
{
    draft = (struct mail_draft){ .id = mail_draft_new(), .how = how };
    if (about) {
        struct mail_person p = {0};
        struct mail_account mine[MAIL_ACCOUNTS];
        int n = mail_accounts(mine);
        draft.about = about->id;
        draft.account = about->account;
        subject_of(how == MAIL_FORWARD ? "Fwd:" : "Re:", about->subject);
        bool own = about->folder == MAIL_SENT; // Then it goes to the same people once more.
        if (how == MAIL_REPLY && !own) {
            COPY(p.name, about->name);
            COPY(p.address, about->address);
            if (address_good(p.address)) add_person(&p);
        }
        for (int i = 0; how == MAIL_REPLY && (all || own) && mail_recipient(about->to, i, &p); ++i) {
            bool me = false;
            for (int a = 0; a < n; ++a) me |= !strcasecmp(mine[a].address, p.address);
            if (!me) add_person(&p);
        }
    }
    start();
    flow = true;
    edit(how == MAIL_REPLY && *draft.to ? TEXT : ADD);
}

void mail_compose_to(const char *address)
{
    struct mail_person p = {0};
    mail_compose(MAIL_NEW, NULL, false);
    COPY(p.address, address);
    if (!address_good(address)) return;
    add_person(&p);
    edit(TITLE);
}

static void chosen_file(const char *path)
{
    COPY(draft.file, path);
    draft.picked = true;
}
void mail_compose_file(const char *path)
{
    mail_compose(MAIL_NEW, NULL, false);
    chosen_file(path);
}

void mail_compose_draft(int64_t id)
{
    if (!mail_draft(id, &draft)) draft = (struct mail_draft){ .id = mail_draft_new() };
    start();
    show_form(draft.state == MAIL_FAILED ? SEND : !*draft.to ? TO : blank(draft.text) ? WORDS : SEND);
    if (draft.state == MAIL_FAILED) say("This mail wasn't sent.", os_now());
}

// --- keys ---

static enum app_action send(int64_t now)
{
    struct mail_person p;
    for (int i = 0; mail_recipient(draft.to, i, &p); ++i)
        if (!address_good(p.address)) return say("An address isn't complete.", now), APP_DRAW;
    if (!*draft.to) return say("Say who it's for first.", now), APP_DRAW;
    if (blank(draft.text) && blank(draft.subject) && !*draft.file) return say("Write something first.", now), APP_DRAW;
    mail_send(&draft);
    draft.id = 0; // It isn't a draft of this page any more.
    mail_say(N_("Sending"));
    return APP_BACK;
}

static enum app_action leave(void)
{
    save();
    draft.id = 0;
    return APP_BACK;
}

static enum app_action form_key(enum handset_key k, int64_t now)
{
    rows();
    enum row row = shown[form.selected];
    if (ui_list_key(&form, k)) return APP_DRAW;
    if (is_back(k)) return leave();
    if (k == HS_RIGHT_SOFT) {
        if (row == ATTACHED && *draft.file) *draft.file = 0, draft.picked = false;
        else page = DROP;
    } else if (k != HS_OK && (k != HS_RIGHT || row == SEND)) return APP_IGNORED;
    else if (now < ready_at) return APP_IGNORED;
    else if (row == TO) {
        people = (struct ui_list){0};
        if (recipients()) page = PEOPLE;
        else edit(ADD);
    } else if (row == FROM) {
        for (int i = 0; i < senders; ++i)
            if (from[i].id == draft.account) { draft.account = from[(i + 1) % senders].id; break; }
    } else if (row == SUBJECT) edit(TITLE);
    else if (row == WORDS) edit(TEXT);
    else if (row == ATTACHED) media_pick_file(chosen_file);
    else return send(now);
    return APP_DRAW;
}

static enum app_action people_key(enum handset_key k)
{
    int n = recipients();
    people.count = n + 1;
    if (ui_list_key(&people, k)) return APP_DRAW;
    if (is_back(k)) page = FORM;
    else if (k == HS_RIGHT_SOFT && people.selected < n) {
        remove_person(people.selected);
        if (n == 1) page = FORM;
    } else if ((k == HS_OK || k == HS_RIGHT) && people.selected == n) edit(ADD);
    else return APP_IGNORED;
    return APP_DRAW;
}

// Known people who fit what is typed, then the address itself.
static int matches(struct mail_person *out)
{
    enum { MOST = 6 };
    static struct mail_person all[MOST + 1];
    char start[sizeof typed];
    COPY(start, typed);
    int n = mail_people(start, all, MOST);
    if (address_good(start)) {
        bool known = false;
        for (int i = 0; i < n; ++i) known |= !strcasecmp(all[i].address, start);
        if (!known) {
            all[n] = (struct mail_person){0};
            COPY(all[n++].address, start);
        }
    }
    found.count = n;
    if (found.selected >= n) found.selected = n ? n - 1 : 0;
    if (out && n) *out = all[found.selected];
    return n;
}

static enum app_action add_key(enum handset_key k, int64_t now)
{
    struct mail_person p;
    int n = matches(&p);
    if (editor.symbol < 0 && !editor.pending && ui_list_key(&found, k)) return APP_DRAW;
    if (k == HS_OK && editor.symbol < 0) {
        if (now < ready_at) return APP_IGNORED;
        ui_editor_tick(&editor, INT64_MAX); // The letter in hand
        n = matches(&p);
        if (!n) {
            editor.error = *typed ? N_("The address isn't complete") : NULL;
            return APP_DRAW;
        }
        add_person(&p);
        if (flow) edit(*draft.subject ? TEXT : TITLE);
        else show_form(TO);
        return APP_DRAW;
    }
    enum ui_edit did = ui_editor_key(&editor, k, now);
    if (did == UI_EDIT_CANCEL) {
        if (flow && !changed()) return leave();
        show_form(TO);
    } else if (did != UI_EDIT_IGNORED) found.selected = 0;
    return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
}

static enum app_action write_key(enum handset_key k, int64_t now)
{
    if (k == HS_OK && editor.symbol < 0 && now < ready_at) return APP_IGNORED;
    enum ui_edit did = ui_editor_key(&editor, k, now);
    if (did == UI_EDIT_DONE) {
        if (page == TITLE && flow) edit(TEXT);
        else show_form(page == TITLE ? SUBJECT : SEND);
        ready_at = now + REPEAT_MS;
    } else if (did == UI_EDIT_CANCEL) {
        ui_editor_tick(&editor, INT64_MAX);
        if (flow && !changed()) return leave();
        show_form(page == TITLE ? SUBJECT : WORDS);
    }
    return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
}

static enum app_action key(enum handset_key k, int64_t now)
{
    bool said = note != NULL;
    note = NULL;
    enum app_action did = APP_DRAW;
    if (page == FORM) did = form_key(k, now);
    else if (page == PEOPLE) did = people_key(k);
    else if (page == ADD) did = add_key(k, now);
    else if (page == TITLE || page == TEXT) did = write_key(k, now);
    else if (k == HS_OK) {
        mail_draft_delete(draft.id);
        draft.id = 0;
        return APP_BACK;
    } else if (is_back(k)) page = FORM;
    else did = APP_IGNORED;
    return said && did == APP_IGNORED ? APP_DRAW : did;
}

// --- drawing ---

static const char *page_title(void)
{
    return draft.how == MAIL_REPLY ? T("Reply") : draft.how == MAIL_FORWARD ? T("Forward|mail") : T("New mail");
}

static void form_row(int i, struct ui_row *out, void *ctx)
{
    static const char *const names[ROWS] = {
        N_("To|mail"), N_("From|mail"), N_("Subject"), N_("Text|mail"), N_("Attach"), N_("Send")
    };
    static char words[80];
    (void)ctx;
    const char *slash = strrchr(draft.file, '/');
    out->text = T(names[shown[i]]);
    switch (shown[i]) {
    case TO: out->tag = mail_recipients(draft.to); break;
    case FROM: out->tag = sender(); break;
    case SUBJECT: out->tag = draft.subject; break;
    case WORDS:
        COPY(words, draft.text + strspn(draft.text, " \n"));
        for (char *c = words; *c; ++c) if (*c == '\n') *c = ' ';
        out->tag = words;
        break;
    case ATTACHED: out->tag = *draft.file ? slash ? slash + 1 : draft.file : T("None|file"); break;
    default: out->mark = UI_MORE;
    }
}

static void people_row(int i, struct ui_row *out, void *ctx)
{
    static struct mail_person p;
    (void)ctx;
    if (!mail_recipient(draft.to, i, &p)) {
        out->text = T("Add person");
        return;
    }
    out->text = *p.name ? p.name : p.address;
    out->detail = *p.name ? p.address : NULL;
}

static void found_row(int i, struct ui_row *out, void *ctx)
{
    static struct mail_person p;
    (void)ctx;
    int was = found.selected;
    found.selected = i;
    matches(&p);
    found.selected = was;
    out->text = *p.name ? p.name : p.address;
    out->detail = *p.name ? p.address : T("Write to this address");
}

static void draw_text(int64_t now)
{
    bool symbols = editor.symbol >= 0;
    int y = UI_TOP + 8, step = ui_height(UI_BODY) + 2;
    int room = (symbols ? 130 : UI_BOTTOM - ui_height(UI_SMALL) - 12) - y;
    int h = (room - 12) / step * step + 10;
    // The kit draws the first thousand bytes. Further on, leave out the start,
    // in large steps so that the lines don't move with each letter.
    struct ui_editor view = editor;
    if (view.cursor > 800) {
        int start = view.cursor / 400 * 400 - 400;
        while ((draft.text[start] & 0xc0) == 0x80) ++start;
        view.text += start;
        view.cursor -= start;
    }
    ui_title(page_title());
    ui_editor_draw(&view, y, h);
    if (!noted(now)) ui_editor_hint(&editor, y + h + 6);
    ui_keys("Back", symbols ? "Insert" : blank(draft.text) && !editor.pending ? NULL : "Done", symbols ? NULL : UI_ERASE);
}

static void draw(int64_t now)
{
    bool symbols = editor.symbol >= 0;
    int y = UI_TOP + 8, h = ui_height(UI_BODY) + 14;
    switch (page) {
    case FORM:
        rows();
        ui_title(page_title());
        ui_list_draw(&form, 1, form_row, NULL);
        ui_keys("Back", shown[form.selected] == SEND ? "Send" : shown[form.selected] == ATTACHED ? "Choose" : "Change",
                shown[form.selected] == ATTACHED && *draft.file ? "Remove" : "Delete");
        break;
    case PEOPLE:
        people.count = recipients() + 1;
        ui_title(T("To|mail"));
        ui_list_draw(&people, 2, people_row, NULL);
        ui_keys("Back", people.selected == recipients() ? "Add" : NULL, people.selected == recipients() ? NULL : "Remove");
        break;
    case ADD:
        ui_title(draft.how == MAIL_NEW ? T("New mail") : page_title());
        ui_editor_draw(&editor, y, h);
        y += h + 8;
        matches(NULL);
        if (!symbols) {
            if (editor.error || !*typed || !found.count) {
                if (!editor.error && !*typed) y = ui_text(UI_PAD, y, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_MUTED, T("A name or an address")) + 8;
                else ui_editor_hint(&editor, y);
            }
            if (!editor.error) ui_list_draw_in(&found, 2, y, UI_BOTTOM, found_row, NULL);
        }
        ui_keys("Back", symbols ? "Insert" : found.count ? "Choose" : NULL, symbols ? NULL : UI_ERASE);
        break;
    case TITLE:
        ui_title(T("Subject"));
        ui_editor_draw(&editor, y, h);
        ui_editor_hint(&editor, y + h + 6);
        ui_keys("Back", symbols ? "Insert" : flow ? "Next" : "Done", symbols ? NULL : UI_ERASE);
        break;
    case TEXT: draw_text(now); break;
    case DROP:
        ui_title(page_title());
        ui_confirm(UI_ICON_DELETE, "Delete this draft?", *draft.subject ? draft.subject : mail_recipients(draft.to));
        ui_keys("Back", "Delete", NULL);
    }
    if (noted(now)) ui_note(note);
}

static bool editing(void) { return page == ADD || page == TITLE || page == TEXT; }
static int64_t next(int64_t now)
{
    int64_t due = noted(now) ? note_until : APP_IDLE;
    if (!editing()) return due;
    if (ui_editor_tick(&editor, now)) return now;
    int64_t letter = ui_editor_due(&editor);
    return letter && letter < due ? letter : due;
}

// End keeps what was written, too.
static void close(void)
{
    if (editing()) ui_editor_tick(&editor, INT64_MAX);
    save();
    draft.id = 0;
}
static bool typing(void) { return editing() && ui_editor_holds(&editor); }

const struct app mail_write_app = { .name = N_("New mail"), .close = close, .key = key, .draw = draw, .next = next, .typing = typing };
