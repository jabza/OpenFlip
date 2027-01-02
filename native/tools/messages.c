// Texts: the list of conversations, one of them, and writing.
#include "app.h"
#include "calls.h"
#include "contacts.h"
#include "lang.h"
#include "messages.h"
#include "notices.h"
#include "os.h"
#include "platform.h"
#include "text.h"
#include "ui.h"
#include "when.h"
#include <stdio.h>
#include <string.h>

enum { NOTE_MS = 3000, REPEAT_MS = 400, NEARLY_FULL = 30 };

static enum { LIST, TO, THREAD, OPTIONS, SURE, WRITE } page;
static bool fresh, direct;       // Direct: another Tool opened the conversation and gets it back
static char who[PHONE_NUMBER];   // The conversation that is open, or chosen in the list
static struct ui_list list, people, options;
static struct ui_editor editor;
static char to[PHONE_NUMBER], text[PHONE_TEXT];
static int64_t send_from, note_until;
static const char *note;
static bool sent;                // And not in the phone's records yet

static void say(const char *what, int64_t now)
{
    notices_hide(); // It takes the same place.
    note = what;
    note_until = now + NOTE_MS;
}

static bool is_back(enum handset_key k) { return k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT; }

static const char *title_of(const char *number)
{
    static char name[PHONE_NAME];
    return phone_name(number, name) ? name : *number ? number : T("Private number");
}

// Its place in the list, or -1.
static int find(const char *number, struct conversation *out)
{
    for (int i = 0; phone_conversations(i, out, 1); ++i)
        if (!strcmp(out->number, number) || phone_same_number(out->number, number)) return i;
    return -1;
}

static bool can_reply(void)
{
    char clean[PHONE_NUMBER];
    return phone_dialable(who, clean);
}

// Why it didn't work.
static const char *obstacle(void)
{
    struct phone_status s;
    phone_status(&s);
    return !can_reply() ? N_("You can't reply to this sender.") :
           s.known && !s.radio ? N_("Calls and messages are off. Check flight mode.") :
           s.sim == PHONE_SIM_ABSENT ? N_("There is no SIM card.") :
           s.sim == PHONE_SIM_LOCKED || s.sim == PHONE_SIM_BLOCKED ? N_("The SIM card is locked.") :
           N_("No network. Try again later.");
}

static void call(int64_t now) { calls_dial(who, now); }

// --- writing ---

static bool blank(void) { return !text[strspn(text, " \n")]; }

static void keep_draft(const char *draft)
{
    char saved[PHONE_TEXT];
    phone_draft(who, saved);
    if (strcmp(saved, draft)) phone_draft_save(who, draft);
}

static void start_writing(void)
{
    phone_draft(who, text);
    ui_editor_open(&editor, text, sizeof text);
    editor.multiline = true;
    editor.predict = setting(SET_predict) && !strcmp(lang_code(), "en"); // The only words so far
    // A second press of OK right after the first mustn't send an old draft.
    send_from = os_now() + REPEAT_MS;
    page = WRITE;
}

// Every way out leads through here, End too.
static void stop_writing(void)
{
    if (page != WRITE) return;
    ui_editor_tick(&editor, INT64_MAX); // The letter in hand
    keep_draft(blank() ? "" : text);
}

static void send_text(int64_t now)
{
    if (blank()) say("Write something first.", now);
    // It stays a draft until the service has taken it, or it could get lost.
    else if (keep_draft(text), !phone_sms_send(who, text)) say(obstacle(), now);
    else {
        thread_open(who, true);
        sent = true;
        page = THREAD;
    }
}

// --- the conversation ---

static void open_thread(const char *number)
{
    COPY(who, number);
    thread_open(who, false);
    sent = false;
    page = THREAD;
}

static enum app_action leave(void)
{
    if (direct) return APP_BACK;
    page = LIST;
    return APP_DRAW;
}

static enum app_action write_key(enum handset_key k, int64_t now)
{
    if (k == HS_OK && editor.symbol < 0 && now < send_from) return APP_IGNORED;
    enum ui_edit did = ui_editor_key(&editor, k, now);
    if (did == UI_EDIT_DONE) send_text(now);
    if (did != UI_EDIT_CANCEL) return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
    stop_writing();
    page = THREAD;
    return phone_sms_count(who) ? APP_DRAW : leave();
}

static enum option { RETRY, CALL, PERSON, DELETE_ONE, DELETE_ALL } offered[5];
static int64_t message_id;      // What Options is about, also if another text comes
static char message_start[80];

static void open_options(void)
{
    struct sms m;
    struct conversation c;
    int n = 0;
    bool any = thread_chosen(&m);
    if (any) {
        message_id = m.id;
        COPY(message_start, *m.text ? m.text : T("Picture message"));
        if (m.state == SMS_FAILED) offered[n++] = RETRY;
    }
    if (can_reply()) {
        offered[n++] = CALL;
        offered[n++] = PERSON;
    }
    if (any) offered[n++] = DELETE_ONE;
    if (find(who, &c) >= 0) offered[n++] = DELETE_ALL;
    options = (struct ui_list){ .count = n };
    if (n) page = OPTIONS;
}

static enum app_action thread_key(enum handset_key k, int64_t now)
{
    if (is_back(k)) return leave();
    if (k == HS_OK && can_reply()) start_writing();
    else if (k == HS_OK) say(obstacle(), now);
    else if (k == HS_CALL) call(now);
    else if (k == HS_RIGHT_SOFT) open_options();
    else if (!thread_scroll(k)) return APP_IGNORED;
    return APP_DRAW;
}

static void retry(int64_t now)
{
    struct phone_status s;
    phone_status(&s);
    if (!s.radio || s.sim != PHONE_SIM_READY) say(obstacle(), now);
    else phone_sms_retry(message_id);
}

static enum app_action options_key(enum handset_key k, int64_t now)
{
    char name[PHONE_NAME];
    if (ui_list_key(&options, k)) return APP_DRAW;
    if (is_back(k)) page = THREAD;
    else if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    else if (offered[options.selected] >= DELETE_ONE) page = SURE;
    else {
        page = THREAD;
        if (offered[options.selected] == RETRY) retry(now);
        else if (offered[options.selected] == CALL) call(now);
        else if (phone_name(who, name)) app_show("contacts", who);
        else contacts_add(who);
    }
    return APP_DRAW;
}

static enum app_action sure_key(enum handset_key k, int64_t now)
{
    (void)now;
    if (is_back(k)) page = OPTIONS;
    else if (k != HS_OK) return APP_IGNORED;
    else if (offered[options.selected] == DELETE_ALL) {
        phone_conversation_delete(who);
        notices_read(who);
        return leave();
    } else {
        phone_sms_delete(message_id);
        page = THREAD;
    }
    return APP_DRAW;
}

// --- who a new text goes to ---

static void picked(const char *number)
{
    open_thread(number);
    start_writing();
}

// People who fit what is typed, then the number itself.
static void fill_people(void)
{
    char clean[PHONE_NUMBER];
    people.count = !*to ? 1 : phone_contact_count(to) + phone_dialable(to, clean);
}

static void choose_person(void)
{
    struct contact c;
    if (!*to) contacts_pick(picked);
    else if (phone_contacts(to, people.selected, &c, 1)) picked(c.number);
    else picked(to);
}

static enum app_action to_key(enum handset_key k, int64_t now)
{
    fill_people();
    if (ui_list_key(&people, k)) return APP_DRAW;
    if (k == HS_OK) {
        if (!people.count) return APP_IGNORED;
        choose_person();
        return APP_DRAW;
    }
    // Holding 0 gives the plus of a number from abroad. The press wrote the 0.
    if (k == HS_HOLD_0 && !strcmp(to, "0")) {
        *to = '+';
        return APP_DRAW;
    }
    size_t before = strlen(to);
    enum ui_edit did = ui_editor_key(&editor, k, now);
    if (did == UI_EDIT_CANCEL) page = LIST;
    if (strlen(to) != before) people.selected = 0;
    return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
}

// --- the list ---

// A text may have moved it up. Stay on the same conversation.
static void follow(void)
{
    struct conversation c;
    int at = *who ? find(who, &c) : -1;
    list.count = phone_conversation_count();
    if (at >= 0) list.selected = at;
    if (list.selected >= list.count) list.selected = list.count ? list.count - 1 : 0;
    *who = 0;
    if (phone_conversations(list.selected, &c, 1)) COPY(who, c.number);
}

static enum app_action list_key(enum handset_key k, int64_t now)
{
    follow();
    if (is_back(k)) return APP_BACK;
    if (k == HS_RIGHT_SOFT) {
        *to = 0;
        ui_editor_open(&editor, to, sizeof to);
        editor.digits = true;
        people = (struct ui_list){0};
        page = TO;
    } else if (ui_list_key(&list, k)) {
        *who = 0;
        follow();
    } else if (!list.count) return APP_IGNORED;
    else if (k == HS_OK || k == HS_RIGHT) open_thread(who);
    else if (k == HS_CALL) call(now);
    else return APP_IGNORED;
    return APP_DRAW;
}

static enum app_action key(enum handset_key k, int64_t now)
{
    static enum app_action (*const keys[])(enum handset_key, int64_t) = {
        [LIST] = list_key, [TO] = to_key, [THREAD] = thread_key, [OPTIONS] = options_key,
        [SURE] = sure_key, [WRITE] = write_key
    };
    bool said = note != NULL;
    note = NULL;
    fresh = false;
    enum app_action did = keys[page](k, now);
    return said && did == APP_IGNORED ? APP_DRAW : did;
}

// --- drawing ---

static void list_row(int i, struct ui_row *out, void *today)
{
    static struct conversation c;
    static char start[sizeof c.text + 32], tag[24];
    if (!phone_conversations(i, &c, 1)) return;
    readable(c.text);
    for (char *s = c.text; *s; ++s) if (*s == '\n') *s = ' ';
    // The selected row is bold as well, so unread has a sign of its own.
    snprintf(start, sizeof start, "%s%s%s", c.unread ? "\u2022 " : "",
             c.draft ? T("Draft: ") : c.failed ? T("Not sent: ") : c.mine ? T("You: ") : "", *c.text ? c.text : T("Picture message"));
    when_short(tag, sizeof tag, c.when, *(const int64_t *)today);
    *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = *c.name ? c.name : title_of(c.number), .detail = start,
                            .tag = tag, .strong = c.unread };
}

static void draw_list(int64_t now)
{
    int64_t today = wall_clock(now);
    follow();
    if (list.count) ui_list_draw(&list, 2, list_row, &today);
    else ui_empty(UI_ICON_MESSAGES, "No messages", T("Write the first one with New."));
    ui_keys("Back", list.count ? "Open" : NULL, "New");
}

static void person_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static struct contact c;
    if (!*to) *out = (struct ui_row){ .icon = UI_ICON_CONTACTS, .text = T("Contacts") };
    else if (phone_contacts(to, i, &c, 1)) {
        out->text = c.name;
        out->detail = c.number;
    } else {
        out->text = to;
        out->detail = T("Write to this number");
    }
}

static void draw_to(void)
{
    int y = UI_TOP + 8, h = ui_height(UI_BODY) + 14;
    ui_title(T("New message"));
    fill_people();
    ui_editor_draw(&editor, y, h);
    y += h + 8;
    if (!*to) y = ui_text(UI_PAD, y, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_MUTED, T("A number or a name")) + 8;
    ui_list_draw_in(&people, 2, y, UI_BOTTOM, person_row, NULL);
    ui_keys("Back", !*to ? "Open" : people.count ? "Write" : NULL, *to ? "Delete" : NULL);
}

static void draw_thread(int64_t now)
{
    char draft[PHONE_TEXT];
    struct conversation c;
    phone_draft(who, draft);
    ui_title(title_of(who));
    if (phone_sms_count(who)) {
        sent = false;
        // Read once it's on screen, and then there's no need to announce it.
        if (thread_draw(now) && find(who, &c) >= 0) {
            if (c.unread) phone_conversation_read(who);
            notices_read(who);
        }
    } else if (*draft) {
        char start[120];
        COPY(start, draft);
        readable(start);
        ui_empty(UI_ICON_EDIT, "Draft", start);
    } else ui_empty(UI_ICON_MESSAGES, sent ? "Sending" : "No messages", NULL);
    ui_keys("Back", !can_reply() ? NULL : *draft ? "Edit draft" : "Reply", "Options");
}

static void option_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static const struct ui_row rows[] = {
        [RETRY] = { .icon = UI_ICON_RESTART, .text = N_("Try again") }, [CALL] = { .icon = UI_ICON_PHONE, .text = N_("Call") },
        [PERSON] = { .icon = UI_ICON_PERSON, .text = N_("Contact") },
        [DELETE_ONE] = { .icon = UI_ICON_DELETE, .text = N_("Delete message") },
        [DELETE_ALL] = { .icon = UI_ICON_DELETE, .text = N_("Delete all") }
    };
    char name[PHONE_NAME];
    *out = rows[offered[i]];
    out->text = T(out->text);
    if (offered[i] == PERSON && !phone_name(who, name))
        *out = (struct ui_row){ .icon = UI_ICON_ADD, .text = T("Add to contacts") };
}

static void draw_sure(void)
{
    bool all = offered[options.selected] == DELETE_ALL;
    ui_title(title_of(who));
    ui_confirm(UI_ICON_DELETE, all ? "Delete all messages?" : "Delete this message?", all ? title_of(who) : message_start);
    ui_keys("Back", "Delete", NULL);
}

static void draw_write(void)
{
    bool symbols = editor.symbol >= 0;
    int y = UI_TOP + 8, step = ui_height(UI_BODY) + 2;
    int room = (symbols ? 130 : UI_BOTTOM - ui_height(UI_SMALL) - 12) - y;
    int h = (room - 12) / step * step + 10;
    // The kit draws the first thousand bytes. Further on, leave out the start,
    // in large steps so that the lines don't move with each letter.
    struct ui_editor view = editor;
    if (view.cursor > 800) {
        int from = view.cursor / 400 * 400 - 400;
        while ((text[from] & 0xc0) == 0x80) ++from;
        view.text += from;
        view.cursor -= from;
    }
    ui_title(title_of(who));
    ui_editor_draw(&view, y, h);
    y += h + 6;
    ui_editor_hint(&editor, y);
    struct sms_size size = sms_size(text);
    if (!symbols && !editor.error && !*editor.keys && (size.parts > 1 || size.room - size.used <= NEARLY_FULL)) {
        char line[24];
        snprintf(line, sizeof line, "%d/%d %d", size.used, size.room, size.parts);
        // In place of the hint for the symbols, which is known by now.
        ui_fill(UI_W/2, y, UI_W/2, ui_height(UI_SMALL), UI_BG);
        ui_text(UI_W/2, y, UI_W/2 - UI_PAD, UI_RIGHT, UI_SMALL, UI_MUTED, line);
    }
    ui_keys("Back", symbols ? "Insert" : blank() ? NULL : "Send", symbols ? NULL : "Delete");
}

static void draw(int64_t now)
{
    if (page == LIST) draw_list(now);
    else if (page == TO) draw_to();
    else if (page == THREAD) draw_thread(now);
    else if (page == WRITE) draw_write();
    else if (page == SURE) draw_sure();
    else {
        ui_title(title_of(who));
        ui_list_draw(&options, 1, option_row, NULL);
        ui_keys("Back", "Choose", NULL);
    }
    if (note && now < note_until) ui_note(note);
}

static int64_t next(int64_t now)
{
    int64_t due = note && now < note_until ? note_until : APP_IDLE;
    if (page != WRITE) return due;
    if (ui_editor_tick(&editor, now)) return now;
    int64_t letter = ui_editor_due(&editor);
    return letter && letter < due ? letter : due;
}

static void open(int64_t now)
{
    (void)now;
    page = LIST;
    list = (struct ui_list){0};
    *who = 0;
    note = NULL;
    fresh = true;
    direct = false;
}

// After open() if this Tool wasn't open yet. Back then returns to the other one.
static void show(const char *number)
{
    struct conversation c;
    stop_writing();
    direct |= fresh;
    open_thread(number);
    // Nothing to read yet, so the owner came here to write.
    if (find(who, &c) < 0 && can_reply()) start_writing();
}

static void close(void)
{
    stop_writing();
    page = LIST;
}

// With these, holding a key gives its digit, or the plus.
static bool typing(void) { return page == TO || (page == WRITE && ui_editor_holds(&editor)); }

const struct app messages_app = {
    .name = N_("Messages"), .open = open, .close = close, .key = key, .draw = draw, .next = next, .typing = typing, .show = show
};
