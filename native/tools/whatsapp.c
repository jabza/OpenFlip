// WhatsApp: the list of chats, one of them, and what can be done with a message.
// The service behind whatsapp/whatsapp.h talks to the network.
#include "app.h"
#include "calls.h"
#include "contacts.h"
#include "hardware.h"
#include "lang.h"
#include "messages.h"
#include "notices.h"
#include "os.h"
#include "platform.h"
#include "text.h"
#include "ui.h"
#include "viewer.h"
#include "whatsapp.h"
#include "when.h"
#include <stdio.h>
#include <string.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum { NOTE_MS = 3000, REPEAT_MS = 400, TYPING_MS = 4000, EDIT_MS = 15*60*1000, PLACE_NEW = 60000, FOUND = 16, PAN = 25, JUMP_MS = 10000 };

static enum { LIST, FIND, ASKING, NOT_THERE, CHAT, WRITE, OPTIONS, SURE, REACT, VOTE, VIEW, RECORD, PLACE,
              STARRED, INFO, CHOICES, PAGES } page;
static bool fresh, direct;       // Direct: another Tool opened the chat and gets it back
static bool archived, linking;
static bool sends_photo;         // What is written goes below one
static int64_t chat;             // The one that is open, or chosen in the list
static struct wa_chat now_open;
static struct wa_message about;  // What Options, a reaction or a picture is about, also if another one comes
static struct ui_list list, people, options, answers, stars;
static struct ui_editor editor;
static char to[WA_NUMBER], text[WA_TEXT];
static int64_t answering, editing, send_from, typed_at, note_until;
static const char *note;
static struct wa_view view;      // The picture on the screen
static enum { TO_WRITE, TO_FORWARD, TO_SEND_PERSON } purpose;

static void say(const char *what, int64_t now)
{
    notices_hide(); // It takes the same place.
    note = what;
    note_until = now + NOTE_MS;
}

static bool noted(int64_t now) { return note && now < note_until; }
// WhatsApp lets everybody change a message for a quarter of an hour.
static bool editable(const struct wa_message *m, int64_t now)
{
    return !*m->from && m->type == WA_WORDS && m->state != WA_FAILED && m->state != WA_SENDING && wall_clock(now) - m->when < EDIT_MS;
}
static bool is_back(enum handset_key k) { return k == HS_BACK || k == HS_LEFT; }

// --- the open chat ---

static void leave_chat(void)
{
    struct wa_audio a;
    wa_audio(&a);
    if (a.message) wa_play_stop();
    wa_open(0);
}

static void enter(int64_t id)
{
    chat = id;
    wa_chat(id, &now_open);
    chat_open(id, 0);
    page = CHAT;
}

static enum app_action leave(void)
{
    leave_chat();
    if (direct) return APP_BACK;
    page = LIST;
    return APP_DRAW;
}

// --- writing ---

static bool blank(void) { return !text[strspn(text, " \n")]; }

static void start_writing(int64_t answers_to, bool edits, bool photo)
{
    *text = 0;
    answering = answers_to;
    editing = edits ? about.id : 0;
    sends_photo = photo;
    if (edits) COPY(text, about.text);
    else if (!photo) wa_draft(chat, text);
    ui_editor_open(&editor, text, sizeof text);
    editor.multiline = editor.emoji = true;
    editor.predict = setting(SET_predict) && !strcmp(lang_code(), "en");
    send_from = os_now() + REPEAT_MS; // A second press of OK mustn't send an old draft.
    typed_at = 0;
    page = WRITE;
}

// Every way out leads through here, End too.
static void stop_writing(void)
{
    if (page != WRITE) return;
    char saved[WA_TEXT];
    ui_editor_tick(&editor, INT64_MAX); // The letter in hand
    if (sends_photo) {
        view = (struct wa_view){0};
        wa_show(&view);
        return;
    }
    wa_draft(chat, saved);
    if (!editing && strcmp(saved, blank() ? "" : text)) wa_draft_save(chat, blank() ? "" : text);
    if (typed_at) wa_typing(0);
}

static void send_text(int64_t now)
{
    if (sends_photo) {
        if (wa_picked() != WA_PICKED) return;
        wa_send_photo(chat, blank() ? "" : text);
        stop_writing();
        page = CHAT;
        chat_end();
        return;
    }
    if (blank()) {
        say("Write something first.", now);
        return;
    }
    if (editing) wa_edit(editing, text);
    else {
        wa_send(chat, text, answering);
        wa_draft_save(chat, "");
    }
    page = CHAT;
    if (!editing) chat_end();
}

static enum app_action write_key(enum handset_key k, int64_t now)
{
    if (k == HS_OK && editor.symbol < 0 && now < send_from) return APP_IGNORED;
    enum ui_edit did = ui_editor_key(&editor, k, now);
    if (did == UI_EDIT_DONE) send_text(now);
    if (did == UI_EDIT_CHANGED && !editing && !sends_photo && now - typed_at > TYPING_MS) {
        typed_at = now;
        wa_typing(chat);
    }
    if (did != UI_EDIT_CANCEL) return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
    stop_writing();
    page = CHAT;
    return APP_DRAW;
}

// --- what can be done with a message, or with the chat ---

static enum option { REPLY, SAVE, RETRY, FORWARD, STAR, UNSTAR, EDIT, DELETE_ONE, DELETE_ALL_SIDES,
                     CALL, SEND_PHOTO, SEND_PLACE, SEND_PERSON, DETAILS, MUTE, UNMUTE, PIN, UNPIN, ARCHIVE, UNARCHIVE, CLEAR,
                     OPTION_COUNT } offered[12];
static const char *const names[OPTION_COUNT] = {
    [REPLY] = N_("Reply"), [SAVE] = N_("Save"), [RETRY] = N_("Try again"),
    [FORWARD] = N_("Forward|message"), [STAR] = N_("Keep with a star"), [UNSTAR] = N_("Take the star off"), [EDIT] = N_("Edit"),
    [DELETE_ONE] = N_("Delete here"), [DELETE_ALL_SIDES] = N_("Delete for everyone"), [CALL] = N_("Call"),
    [SEND_PHOTO] = N_("Send a photo"), [SEND_PLACE] = N_("Send where I am"), [SEND_PERSON] = N_("Send a contact"),
    [DETAILS] = N_("Details"), [MUTE] = N_("Mute"), [UNMUTE] = N_("Unmute"), [PIN] = N_("Pin to the top"), [UNPIN] = N_("Unpin"),
    [ARCHIVE] = N_("Archive"), [UNARCHIVE] = N_("Take out of the archive"), [CLEAR] = N_("Delete all messages")
};

static bool has_file(const struct wa_message *m)
{
    return m->type == WA_PHOTO || m->type == WA_VIDEO || m->type == WA_VOICE || m->type == WA_SOUND || m->type == WA_FILE ||
           m->type == WA_STICKER;
}
// Pictures and documents can be opened by the Tools for them, and kept with their files.
static enum media_kind opens(const struct wa_message *m)
{
    if (m->file != WA_HERE) return MEDIA_NONE;
    return m->type == WA_PHOTO || m->type == WA_STICKER ? MEDIA_PICTURE : m->type == WA_FILE ? media_kind(m->text, NULL) : MEDIA_NONE;
}
static bool is_gone(const struct wa_message *m) { return m->type == WA_DELETED || m->type == WA_NEWS; }
static bool can_write(void) { return !now_open.closed; }

static void open_options(int64_t now)
{
    int n = 0;
    if (chat_chosen(&about)) {
        bool own = !*about.from, real = !is_gone(&about) && about.type != WA_CALL;
        if (about.type == WA_NEWS) return;
        if (about.state == WA_FAILED) offered[n++] = RETRY;
        if (real && can_write()) offered[n++] = REPLY;
        if (real && about.type != WA_ONCE && about.type != WA_UNKNOWN && about.type != WA_POLL) offered[n++] = FORWARD;
        if (real) offered[n++] = about.starred ? UNSTAR : STAR;
        if (opens(&about)) offered[n++] = SAVE;
        if (editable(&about, now)) offered[n++] = EDIT;
        if (own && real && about.state != WA_FAILED) offered[n++] = DELETE_ALL_SIDES;
        offered[n++] = DELETE_ONE;
    } else {
        about.id = 0;
        if (*now_open.number) offered[n++] = CALL;
        if (can_write()) {
            offered[n++] = SEND_PHOTO;
            offered[n++] = SEND_PLACE;
            offered[n++] = SEND_PERSON;
        }
        offered[n++] = DETAILS;
        offered[n++] = now_open.muted ? UNMUTE : MUTE;
        offered[n++] = now_open.pinned ? UNPIN : PIN;
        offered[n++] = now_open.archived ? UNARCHIVE : ARCHIVE;
        offered[n++] = CLEAR;
    }
    options = (struct ui_list){ .count = n };
    page = OPTIONS;
}

static void find_someone(int why)
{
    purpose = why;
    *to = 0;
    ui_editor_open(&editor, to, sizeof to);
    editor.digits = true;
    people = (struct ui_list){0};
    page = FIND;
}

// The Gallery hands over a picture of the owner's own.
static void got_photo(const char *path)
{
    if (!wa_pick(path)) {
        say("Can't send this picture", os_now());
        return;
    }
    start_writing(0, false, true);
}

static void save(int64_t now)
{
    char path[WA_PATH];
    if (!wa_file(about.id, path) || !viewer_save(path)) say("Couldn't save it", now);
}

static void do_option(enum option what, int64_t now)
{
    page = CHAT;
    switch (what) {
    case REPLY: start_writing(about.id, false, false); break;
    case SAVE: save(now); break;
    case RETRY: wa_retry(about.id); break;
    case FORWARD: find_someone(TO_FORWARD); break;
    case STAR: case UNSTAR: wa_star(about.id, what == STAR); break;
    case EDIT: start_writing(0, true, false); break;
    case SEND_PHOTO: media_pick(got_photo); break;
    case SEND_PLACE: page = PLACE; break;
    case CALL: calls_dial(now_open.number, now); break;
    case SEND_PERSON: find_someone(TO_SEND_PERSON); break;
    case DETAILS: info_open(chat); page = INFO; break;
    case MUTE: case UNMUTE: wa_mark(chat, WA_MUTE, what == MUTE); break;
    case PIN: case UNPIN: wa_mark(chat, WA_PIN, what == PIN); break;
    case ARCHIVE: case UNARCHIVE: wa_mark(chat, WA_ARCHIVE, what == ARCHIVE); break;
    default: page = SURE;
    }
}

static enum app_action options_key(enum handset_key k, int64_t now)
{
    if (ui_list_key(&options, k)) return APP_DRAW;
    if (is_back(k)) page = CHAT;
    else if (k == HS_OK || k == HS_RIGHT) do_option(offered[options.selected], now);
    else return APP_IGNORED;
    return APP_DRAW;
}

static enum app_action sure_key(enum handset_key k, int64_t now)
{
    (void)now;
    if (is_back(k)) page = OPTIONS;
    else if (k != HS_OK) return APP_IGNORED;
    else if (offered[options.selected] == CLEAR) {
        wa_clear(chat);
        return leave();
    } else {
        wa_delete(about.id, offered[options.selected] == DELETE_ALL_SIDES);
        page = CHAT;
    }
    return APP_DRAW;
}

// --- a reaction, with a key of its own for each of the usual ones ---

static const char *const usual[] = { "👍", "❤", "😂", "😮", "😢", "🙏" };
static int reaction;

static enum app_action react_key(enum handset_key k, int64_t now)
{
    // All the others come from the editor's own page of them.
    if (editor.symbol >= 0) {
        enum ui_edit did = ui_editor_key(&editor, k, now);
        if (*text) {
            wa_react(about.id, text);
            page = CHAT;
        }
        return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
    }
    int n = COUNT(usual);
    if (k >= HS_DIGIT_1 && (int)k < HS_DIGIT_1 + n) { reaction = k - HS_DIGIT_1; k = HS_OK; }
    if (k == HS_BACK || k == HS_UP || k == HS_DOWN) page = CHAT;
    else if (k == HS_LEFT) reaction = (reaction + n) % (n + 1);
    else if (k == HS_RIGHT) reaction = (reaction + 1) % (n + 1);
    else if (k == HS_STAR || (k == HS_OK && reaction == n)) {
        *text = 0;
        ui_editor_open(&editor, text, sizeof text);
        editor.emoji = true;
        ui_editor_key(&editor, HS_STAR, now);
    } else if (k == HS_OK || k == HS_RIGHT_SOFT) {
        wa_react(about.id, k == HS_OK ? usual[reaction] : "");
        page = CHAT;
    } else return APP_IGNORED;
    return APP_DRAW;
}

// --- a poll ---

static struct wa_poll asks;

static enum app_action vote_key(enum handset_key k, int64_t now)
{
    (void)now;
    if (ui_list_key(&answers, k)) return APP_DRAW;
    if (is_back(k)) page = CHAT;
    else if (k == HS_OK) {
        bool on = !asks.option[answers.selected].mine;
        unsigned all = 0;
        for (int i = 0; i < asks.count; ++i) {
            if (i == answers.selected) asks.option[i].mine = on;
            else if (!asks.many) asks.option[i].mine = false;
            all |= (unsigned)asks.option[i].mine << i;
        }
        wa_vote(about.id, all);
        if (!asks.many) page = CHAT;
    } else return APP_IGNORED;
    return APP_DRAW;
}

// --- a picture on the whole screen ---

static int caption_height(void)
{
    int h = *about.text ? ui_para_height(UI_W - 2*UI_PAD, UI_SMALL, about.text) + 10 : 0;
    return h > 66 ? 66 : h;
}

static void look_at(void)
{
    char said[WA_TEXT];
    COPY(said, about.text);
    readable(said);
    COPY(about.text, said);
    view = (struct wa_view){ .message = about.id, .width = UI_W, .height = UI_BOTTOM - UI_TOP - caption_height(), .zoom = 1, .x = 50, .y = 50 };
    wa_show(&view);
    if (about.type == WA_VIDEO) wa_play(about.id);
    page = VIEW;
}

static bool film(void) { return about.type == WA_VIDEO; }
static bool is_wide(void) { return about.width > about.height; }

static void close_view(void)
{
    if (film()) wa_play_stop();
    view = (struct wa_view){0};
    page = CHAT;
}

// A film. Turned, it fills the screen and has no room for what the keys do.
static enum app_action film_key(enum handset_key k)
{
    struct wa_audio a;
    wa_audio(&a);
    if (k == HS_OK) {
        wa_play(about.id);          // Also once more from the start
        return APP_DRAW;
    }
    if ((k == HS_LEFT || k == HS_RIGHT) && a.message) wa_play_from(a.ms + (k == HS_LEFT ? -JUMP_MS : JUMP_MS));
    else if ((k == HS_RIGHT_SOFT && is_wide()) || (k == HS_BACK && view.turned)) {
        view.turned = !view.turned;
        view.height = view.turned ? UI_H : UI_BOTTOM - UI_TOP - caption_height();
    } else if (k == HS_BACK) close_view();
    else return APP_IGNORED;
    wa_show(&view);
    return APP_DRAW;
}

static enum app_action view_key(enum handset_key k, int64_t now)
{
    (void)now;
    if (film()) return film_key(k);
    int *move = k == HS_LEFT || k == HS_RIGHT ? &view.x : &view.y;
    if (k == HS_BACK || (view.zoom == 1 && k == HS_LEFT)) close_view();
    else if (k == HS_OK) {
        view.zoom = view.zoom == 4 ? 1 : view.zoom * 2;
        view.height = UI_BOTTOM - UI_TOP - (view.zoom == 1 ? caption_height() : 0);
        view.x = view.y = 50;
    } else if (view.zoom > 1 && (k == HS_LEFT || k == HS_RIGHT || k == HS_UP || k == HS_DOWN)) {
        *move += k == HS_LEFT || k == HS_UP ? -PAN : PAN;
        *move = *move < 0 ? 0 : *move > 100 ? 100 : *move;
    } else if (k == HS_RIGHT_SOFT) {
        save(now);
        return APP_DRAW;
    } else return APP_IGNORED;
    wa_show(&view);
    return APP_DRAW;
}

// --- where I am ---

static bool placed(struct position *p) { return place_get(p) && p->age < PLACE_NEW; }

static enum app_action place_key(enum handset_key k, int64_t now)
{
    (void)now;
    struct position p;
    if (is_back(k)) page = CHAT;
    else if (k == HS_OK && placed(&p)) {
        wa_send_place(chat, p.latitude, p.longitude);
        page = CHAT;
        chat_end();
    } else return APP_IGNORED;
    return APP_DRAW;
}

static void draw_place(void)
{
    struct position p;
    char line[64];
    bool here = placed(&p);
    if (here) snprintf(line, sizeof line, T("Within %d metres"), p.metres < 1 ? 1 : (int)p.metres);
    ui_empty(UI_ICON_MAP, here ? "Send where you are?" : "Looking for where you are", here ? line : T("It works best outside."));
    ui_keys(NULL, here ? "Send" : NULL, NULL);
}

// --- a voice message of my own ---

static enum app_action record_key(enum handset_key k, int64_t now)
{
    (void)now;
    struct wa_audio a;
    wa_audio(&a);
    if (is_back(k) || k == HS_RIGHT_SOFT) {
        wa_record_drop();
        page = CHAT;
    } else if (k == HS_OK && a.recording) wa_record_stop();
    else if (k == HS_OK) {
        wa_record_send(chat);
        page = CHAT;
        chat_end();
    } else if (k == HS_LEFT_SOFT && !a.recording) wa_play(0);
    else return APP_IGNORED;
    return APP_DRAW;
}

// --- the chat ---

// What the centre key does with the chosen message
static enum deed { WRITES, REPLIES, VIEWS, LOADS, PLAYS, PAUSES, VOTES, MAPS, ADDS, CALLS, RETRIES, OPENS, NOTHING } deed(const struct wa_message *m)
{
    struct wa_audio a;
    wa_audio(&a);
    if (m->state == WA_FAILED) return RETRIES;
    if (has_file(m) && m->file != WA_HERE) return m->file == WA_NOT_HERE ? LOADS : NOTHING;
    switch (m->type) {
    case WA_VIDEO: return PLAYS;
    case WA_PHOTO: case WA_STICKER: return VIEWS;
    case WA_VOICE: case WA_SOUND: return a.message == m->id && !a.paused ? PAUSES : PLAYS;
    case WA_FILE: return opens(m) ? OPENS : NOTHING;
    case WA_PLACE: return MAPS;
    case WA_PERSON: return ADDS;
    case WA_POLL: return VOTES;
    case WA_CALL: return CALLS;
    case WA_WORDS: return can_write() ? REPLIES : NOTHING;
    default: return NOTHING;
    }
}

static void do_deed(int64_t now)
{
    char name[WA_NAME], number[WA_NUMBER], place[48], path[WA_PATH];
    double latitude, longitude;
    if (!chat_chosen(&about)) {
        if (can_write()) start_writing(0, false, false);
        else say("You can't write here", now);
        return;
    }
    switch (deed(&about)) {
    case REPLIES: start_writing(about.id, false, false); break;
    case VIEWS: look_at(); break;
    case LOADS: wa_fetch(about.id); break;
    case PLAYS: case PAUSES:
        if (film()) look_at();
        else wa_play(about.id);
        break;
    case OPENS:
        if (wa_file(about.id, path)) app_show(opens(&about) == MEDIA_PDF ? "pdf" : "gallery", path);
        break;
    case RETRIES: wa_retry(about.id); break;
    case CALLS: if (*now_open.number) calls_dial(now_open.number, now); break;
    case VOTES:
        wa_poll(about.id, &asks);
        answers = (struct ui_list){ .count = asks.count };
        page = VOTE;
        break;
    case MAPS:
        if (!wa_place(about.id, &latitude, &longitude)) break;
        snprintf(place, sizeof place, "%.6f,%.6f", latitude, longitude);
        app_show("maps", place);
        break;
    case ADDS:
        if (!wa_person(about.id, name, number)) break;
        if (phone_name(number, name)) app_show("contacts", number);
        else contacts_add(number);
        break;
    default: break;
    }
}

static enum app_action chat_key(enum handset_key k, int64_t now)
{
    bool message = false;
    if (k == HS_LEFT_SOFT) message = chat_chosen(&about);
    if (is_back(k)) return leave();
    if (k == HS_OK) do_deed(now);
    else if (k == HS_CALL && *now_open.number) calls_dial(now_open.number, now);
    else if (k == HS_RIGHT_SOFT) open_options(now);
    else if (k == HS_LEFT_SOFT && message && !is_gone(&about) && about.type != WA_CALL) {
        reaction = 0;
        editor.symbol = -1;
        page = REACT;
    } else if (k == HS_LEFT_SOFT && !message && can_write()) {
        wa_record();
        page = RECORD;
    } else if (((k >= HS_DIGIT_0 && k <= HS_DIGIT_9) || k == HS_STAR) && can_write()) {
        // Writing can begin right away.
        chat_end();
        start_writing(0, false, false);
        write_key(k, now);
    } else if (!chat_scroll(k)) return APP_IGNORED;
    return APP_DRAW;
}

// --- someone to write to ---

static int groups[FOUND], group_count; // Chats that aren't with one of the contacts

static void fill_people(void)
{
    struct wa_chat c;
    char name[PHONE_NAME], clean[PHONE_NUMBER];
    group_count = 0;
    for (int i = 0; group_count < FOUND && purpose != TO_SEND_PERSON && wa_chats(false, to, i, &c); ++i)
        if (*to ? c.group || !phone_name(c.number, name) : purpose == TO_FORWARD) groups[group_count++] = i;
    bool all = purpose == TO_FORWARD && !*to;
    people.count = group_count + (all ? 0 : phone_contact_count(to)) + (*to && purpose == TO_WRITE && phone_dialable(to, clean));
    if (people.selected >= people.count) people.selected = people.count ? people.count - 1 : 0;
}

// Whoever it was for. The chat is known now.
static void arrive(int64_t id)
{
    if (purpose == TO_FORWARD) wa_forward(about.id, id);
    enter(id);
    chat_end();
}

static void choose_person(void)
{
    struct wa_chat c;
    struct contact person;
    bool known = people.selected >= group_count && phone_contacts(to, people.selected - group_count, &person, 1);
    if (people.selected < group_count) {
        if (wa_chats(false, to, groups[people.selected], &c)) arrive(c.id);
    } else if (purpose == TO_SEND_PERSON) {
        if (known) wa_send_person(chat, person.name, person.number);
        page = CHAT;
        chat_end();
    } else {
        if (known) COPY(to, person.number);
        wa_find(to);
        page = ASKING;
    }
}

static enum app_action find_key(enum handset_key k, int64_t now)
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
    if (did == UI_EDIT_CANCEL || (!before && k == HS_BACK)) page = purpose == TO_WRITE ? LIST : CHAT;
    if (strlen(to) != before) people.selected = 0;
    return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
}

static enum app_action asking_key(enum handset_key k, int64_t now)
{
    (void)now;
    if (is_back(k)) page = LIST;
    else if (k == HS_OK && page == NOT_THERE) app_show("messages", to);
    else return APP_IGNORED;
    return APP_DRAW;
}

// The answer to a question that was asked before
static void settle(int64_t now)
{
    int64_t id;
    if (page == WRITE && sends_photo && wa_picked() == WA_NO_PHOTO) {
        stop_writing();
        say("Can't send this picture", now);
        page = CHAT;
    }
    if (page != ASKING) return;
    enum wa_search is = wa_found(&id);
    if (is == WA_FOUND) arrive(id);
    else if (is == WA_NOT_THERE) page = NOT_THERE;
    else if (is == WA_NO_ANSWER) {
        say("No connection. Try again later.", now);
        page = LIST;
    }
}

// --- the list ---

static int chats;                 // Archived, Starred and Settings follow after them.
static bool has_archive, has_stars;

// A message may have moved it up. Stay on the same chat.
static void follow(void)
{
    struct wa_chat c;
    chats = wa_chat_count(archived, NULL);
    has_archive = !archived && wa_chat_count(true, NULL);
    has_stars = !archived && wa_starred_count();
    list.count = chats + (archived ? 0 : has_archive + has_stars + 1);
    for (int i = 0; chat && i < chats; ++i) if (wa_chats(archived, NULL, i, &c) && c.id == chat) list.selected = i;
    if (list.selected >= list.count) list.selected = list.count ? list.count - 1 : 0;
    chat = wa_chats(archived, NULL, list.selected, &c) ? c.id : 0;
}

static enum app_action list_key(enum handset_key k, int64_t now)
{
    follow();
    if (is_back(k)) {
        if (!archived) return APP_BACK;
        archived = false;
        list = (struct ui_list){ .selected = wa_chat_count(false, NULL) };
        chat = 0;
    } else if (k == HS_RIGHT_SOFT && !archived) find_someone(TO_WRITE);
    else if (k >= HS_DIGIT_0 && k <= HS_DIGIT_9 && !archived) {
        find_someone(TO_WRITE);
        find_key(k, now);
    } else if (ui_list_key(&list, k)) {
        chat = 0;
        follow();
    } else if (k == HS_CALL && chat) {
        struct wa_chat c;
        if (!wa_chat(chat, &c) || !*c.number) return APP_IGNORED;
        calls_dial(c.number, now);
    } else if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    else if (chat) enter(chat);
    else if (has_archive && list.selected == chats) {
        archived = true;
        list = (struct ui_list){0};
    } else if (has_stars && list.selected == chats + has_archive) {
        stars = (struct ui_list){0};
        page = STARRED;
    } else if (!archived) {
        choices_open();
        page = CHOICES;
    }
    return APP_DRAW;
}

// --- what has a star, of all chats ---

static enum app_action starred_key(enum handset_key k, int64_t now)
{
    (void)now;
    struct wa_chat c;
    int64_t id;
    if (ui_list_key(&stars, k)) return APP_DRAW;
    if (is_back(k)) page = LIST;
    else if ((k == HS_OK || k == HS_RIGHT) && wa_starred(stars.selected, &id, &about) && wa_chat(id, &c)) {
        enter(id);
        chat_open(id, about.id);
    } else return APP_IGNORED;
    return APP_DRAW;
}

static void starred_row(int i, struct ui_row *out, void *today)
{
    static struct wa_message m;
    static struct wa_chat c;
    static char line[WA_START], tag[24];
    int64_t id;
    if (!wa_starred(i, &id, &m)) return;
    wa_chat(id, &c);
    readable(m.text);
    chat_about(line, sizeof line, m.type, m.text);
    when_short(tag, sizeof tag, m.when, *(const int64_t *)today);
    *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = line, .detail = !*m.from ? T("You") : c.group ? m.from : c.name, .tag = tag };
}

static void draw_starred(int64_t now)
{
    int64_t today = wall_clock(now);
    stars.count = wa_starred_count();
    if (stars.selected >= stars.count) stars.selected = stars.count ? stars.count - 1 : 0;
    ui_title(T("With a star"));
    if (!stars.count) ui_empty(UI_ICON_TEXT, "Nothing has a star", NULL);
    else ui_list_draw(&stars, 2, starred_row, &today);
    ui_keys(NULL, stars.count ? "Open" : NULL, NULL);
}

static enum app_action info_key_(enum handset_key k, int64_t now) { if (!info_key(k, now)) page = CHAT; return APP_DRAW; }
static enum app_action choices_key_(enum handset_key k, int64_t now) { if (!choices_key(k, now)) page = LIST; return APP_DRAW; }

static enum app_action key(enum handset_key k, int64_t now)
{
    static enum app_action (*const keys[PAGES])(enum handset_key, int64_t) = {
        [LIST] = list_key, [FIND] = find_key, [ASKING] = asking_key, [NOT_THERE] = asking_key, [CHAT] = chat_key, [WRITE] = write_key,
        [OPTIONS] = options_key, [SURE] = sure_key, [REACT] = react_key, [VOTE] = vote_key, [VIEW] = view_key, [RECORD] = record_key,
        [PLACE] = place_key, [STARRED] = starred_key,
        [INFO] = info_key_, [CHOICES] = choices_key_
    };
    bool said = note != NULL;
    note = NULL;
    fresh = false;
    if (linking) {
        enum link_step did = link_key(k, now);
        return did == LINK_LEAVES ? APP_BACK : did == LINK_IGNORES ? APP_IGNORED : APP_DRAW;
    }
    settle(now);
    if (chat) wa_chat(chat, &now_open);
    enum app_action did = keys[page](k, now);
    return said && did == APP_IGNORED ? APP_DRAW : did;
}

// --- drawing ---

static void list_row(int i, struct ui_row *out, void *today)
{
    static struct wa_chat c;
    static char line[WA_START + 2*WA_NAME], tag[24], first[WA_NAME], what[WA_START + 32];
    if (i >= chats) {
        bool archive = has_archive && i == chats, starred = has_stars && i == chats + has_archive;
        *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = archive ? T("Archived") : starred ? T("With a star") : T("Settings"), .mark = UI_MORE };
        return;
    }
    if (!wa_chats(archived, NULL, i, &c)) return;
    readable(c.last);
    chat_first_name(first, sizeof first, c.who);
    if (*c.typing) {
        chat_first_name(first, sizeof first, c.typing);
        snprintf(line, sizeof line, T("%s is writing"), first);
    } else {
        chat_about(what, sizeof what, c.draft ? WA_WORDS : c.type, c.last);
        bool own = c.state != WA_RECEIVED;
        // The selected row is bold as well, so unread has a sign of its own.
        snprintf(line, sizeof line, "%s%s%s%s", c.unread ? "\u2022 " : "",
                 c.draft ? T("Draft: ") : c.state == WA_FAILED ? T("Not sent: ") : own ? T("You: ") : *first ? first : "",
                 !c.draft && !own && *first ? ": " : "", what);
    }
    when_short(tag, sizeof tag, c.when, *(const int64_t *)today);
    *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = c.name, .detail = line, .tag = tag, .strong = c.unread };
}

static void draw_list(int64_t now)
{
    struct wa_status s;
    char loading[48];
    int64_t today = wall_clock(now);
    wa_status(&s);
    follow();
    snprintf(loading, sizeof loading, T("Loading %d%%"), s.loading);
    ui_title(archived ? T("Archived") : s.online == WA_CONNECTING ? T("Connecting") : s.online == WA_OFFLINE ? T("Offline") :
             s.loading >= 0 ? loading : "WhatsApp");
    ui_list_draw(&list, 2, list_row, &today);
    ui_keys(NULL, "Open", archived ? NULL : "New");
}

static void person_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static struct wa_chat c;
    static struct contact person;
    if (i < group_count) {
        if (!wa_chats(false, to, groups[i], &c)) return;
        out->text = c.name;
        out->detail = c.group ? T("Group") : calls_number(c.number);
    } else if (phone_contacts(to, i - group_count, &person, 1)) {
        out->text = person.name;
        out->detail = calls_number(person.number);
    } else {
        out->text = to;
        out->detail = T("Write to this number");
    }
}

static void draw_find(void)
{
    int y = UI_TOP + 8, h = ui_height(UI_BODY) + 14;
    ui_title(purpose == TO_FORWARD ? T("Forward to") : purpose == TO_SEND_PERSON ? T("Send a contact") : T("New message"));
    fill_people();
    ui_editor_draw(&editor, y, h);
    y += h + 8;
    if (!*to) y = ui_text(UI_PAD, y, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_MUTED, T("A number or a name")) + 8;
    ui_list_draw_in(&people, 2, y, UI_BOTTOM, person_row, NULL);
    ui_keys(NULL, !people.count ? NULL : purpose == TO_WRITE ? "Write" : "Send", *to ? UI_ERASE : NULL);
}

static void chat_title(void)
{
    static char line[WA_NAME + 32];
    struct wa_status s;
    wa_status(&s);
    if (*now_open.typing) {
        char first[WA_NAME];
        chat_first_name(first, sizeof first, now_open.typing);
        snprintf(line, sizeof line, T("%s is writing"), first);
    } else COPY(line, now_open.name);
    ui_title(line);
}

static void draw_chat(int64_t now)
{
    static const char *const deeds[] = {
        [WRITES] = N_("Write"), [REPLIES] = N_("Reply"), [VIEWS] = N_("View"), [LOADS] = N_("Load"), [PLAYS] = N_("Play"),
        [PAUSES] = N_("Pause"), [VOTES] = N_("Vote"), [MAPS] = N_("Map"), [ADDS] = N_("Contact"), [CALLS] = N_("Call"),
        [RETRIES] = N_("Try again"), [OPENS] = N_("Open"), [NOTHING] = NULL
    };
    struct wa_message m;
    chat_title();
    chat_draw(now, UI_BOTTOM, false);
    char this[24];
    snprintf(this, sizeof this, "#%lld", (long long)chat);
    notices_read(this);
    bool message = chat_chosen(&m);
    ui_keys(message ? is_gone(&m) || m.type == WA_CALL ? NULL : "React" : can_write() ? "Voice" : NULL,
            message ? deeds[deed(&m)] : can_write() ? "Write" : NULL, message && m.type == WA_NEWS ? NULL : "Options");
}

static void draw_photo(int bottom)
{
    int w, h;
    if (view.message != WA_PICK || view.height != bottom - UI_TOP) {
        view = (struct wa_view){ .message = WA_PICK, .width = UI_W, .height = bottom - UI_TOP, .zoom = 1, .x = 50, .y = 50 };
        wa_show(&view);
    }
    const uint16_t *pixels = wa_shown(&w, &h);
    if (pixels && h <= bottom - UI_TOP) ui_image((UI_W - w)/2, UI_TOP + (bottom - UI_TOP - h)/2, w, h, pixels);
    else ui_text(0, UI_TOP + (bottom - UI_TOP - ui_height(UI_BODY))/2, UI_W, UI_CENTRE, UI_BODY, UI_MUTED, T("Opening"));
}

// The field grows with the text, and what is answered stays in view above it.
static void draw_write(int64_t now)
{
    enum { ROOM = UI_W - 32, MOST = 5 };
    bool symbols = editor.symbol >= 0;
    int step = ui_height(UI_BODY) + 2, small = ui_height(UI_SMALL), count = 0, h, y;
    // The kit draws the first thousand bytes. Further on, leave out the start,
    // in large steps so that the lines don't move with each letter.
    struct ui_editor shown = editor;
    if (shown.cursor > 800) {
        int from = shown.cursor / 400 * 400 - 400;
        while ((text[from] & 0xc0) == 0x80) ++from;
        shown.text += from;
        shown.cursor -= from;
    }
    char line[120];
    for (const char *rest = shown.text; count < MOST && take_line(&rest, line, sizeof line, ROOM - 20, UI_BODY);) ++count;
    if (count < 2) count = 2;
    chat_title();
    if (symbols) {
        y = UI_TOP + 8;
        h = (UI_BOTTOM - (editor.faces ? 176 : 158) - y) / step * step;
    } else {
        h = count*step + 10;
        y = UI_BOTTOM - small - 8 - h;
        if (sends_photo) draw_photo(y - 4);
        else chat_draw(now, y - 4 - (editing ? small + 4 : 0), true);
        if (editing) ui_text(UI_PAD, y - small - 4, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_ACCENT, T("Change your message"));
    }
    ui_editor_draw(&shown, y, h);
    if (sends_photo && !*text && editor.pending == HS_NONE) ui_text(20, y + 5, ROOM - 20, UI_LEFT, UI_BODY, UI_MUTED, T("A few words"));
    if (!symbols) ui_editor_hint(&editor, y + h + 4);
    ui_keys(NULL, symbols ? "Insert" : sends_photo ? wa_picked() == WA_PICKED ? "Send" : NULL : blank() ? NULL : editing ? "Save" : "Send", symbols ? NULL : UI_ERASE);
}

static void option_row(int i, struct ui_row *out, void *ctx) { (void)ctx; out->text = T(names[offered[i]]); }

static void draw_sure(void)
{
    char what[WA_START + 32];
    enum option is = offered[options.selected];
    chat_about(what, sizeof what, about.type, about.text);
    readable(what);
    ui_confirm(UI_ICON_DELETE, is == CLEAR ? "Delete all messages?" : is == DELETE_ONE ? "Delete this message?" : "Delete for everyone?",
               is == CLEAR ? T("Also on your other phone") : is == DELETE_ONE ? T("The others keep it.") : what);
    ui_keys(NULL, "Delete", NULL);
}

static void draw_react(int64_t now)
{
    enum { STEP = 32, X = 8 };
    int h = ui_height(UI_SMALL), y = UI_BOTTOM - 42 - h;
    if (editor.symbol >= 0) {
        ui_editor_draw(&editor, UI_TOP + 8, ui_height(UI_BODY) + 14);
        ui_keys(NULL, "React", NULL);
        return;
    }
    chat_draw(now, y - 8, false);
    ui_fill(0, y - 8, UI_W, 1, UI_ACCENT);
    for (int i = 0; i <= COUNT(usual); ++i) {
        int x = X + i*STEP;
        char digit[2] = { (char)('1' + i), 0 };
        if (i == reaction) ui_select(x, y, STEP, 30);
        ui_text(x, y + (30 - ui_height(UI_BODY))/2, STEP, UI_CENTRE, UI_BODY, i == reaction ? UI_ON_SELECT : UI_INK, i < COUNT(usual) ? usual[i] : "...");
        ui_text(x, y + 33, STEP, UI_CENTRE, UI_SMALL, UI_MUTED, i < COUNT(usual) ? digit : "*");
    }
    ui_keys(NULL, "React", *about.reactions ? "None" : NULL);
}

static void answer_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static char votes[12];
    snprintf(votes, sizeof votes, "%d", asks.option[i].votes);
    *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = asks.option[i].text, .tag = votes, .mark = asks.option[i].mine ? UI_CHOSEN : UI_NOT_CHOSEN };
}

static void draw_vote(void)
{
    int y = ui_para(UI_PAD, UI_TOP + 8, UI_W - 2*UI_PAD, UI_LEFT, UI_BOLD, UI_INK, about.text) + 4;
    y = ui_text(UI_PAD, y, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_MUTED, asks.many ? T("More than one is fine") : T("One answer")) + 8;
    ui_list_draw_in(&answers, 1, y, UI_BOTTOM, answer_row, NULL);
    ui_keys(NULL, asks.option[answers.selected].mine ? "Take back" : "Vote", NULL);
}

static void draw_view(int64_t now)
{
    int w, h, room = view.height;
    char title[WA_NAME], time[24];
    const uint16_t *pixels = wa_shown(&w, &h);
    chat_first_name(title, sizeof title, *about.from ? about.from : T("You"));
    when_short(time, sizeof time, about.when, wall_clock(now));
    char line[WA_NAME + 32];
    snprintf(line, sizeof line, "%s, %s", title, time);
    ui_title(line);
    if (view.turned) {
        if (pixels) ui_full(w, h, pixels, false);
        return;
    }
    if (pixels) ui_image((UI_W - w)/2, UI_TOP + (room - h)/2, w, h, pixels);
    else ui_empty(UI_ICON_CAMERA, "Opening", NULL);
    if (view.zoom == 1 && *about.text) ui_para(UI_PAD, UI_TOP + room + 5, UI_W - 2*UI_PAD, UI_CENTRE, UI_SMALL, UI_INK, about.text);
    if (film()) {
        struct wa_audio a;
        char at[16], all[16];
        wa_audio(&a);
        when_length(at, sizeof at, a.ms/1000);
        when_length(all, sizeof all, about.seconds);
        int small = ui_height(UI_SMALL), y = UI_TOP + room - small - 10;
        ui_fill(0, y, UI_W, small + 10, UI_BG);
        ui_text(8, y + 5, 40, UI_LEFT, UI_SMALL, UI_INK, at);
        ui_text(UI_W - 48, y + 5, 40, UI_RIGHT, UI_SMALL, UI_MUTED, all);
        ui_fill(50, y + 4 + small/2, UI_W - 100, 2, UI_LINE);
        if (a.length) ui_fill(50, y + 3 + small/2, (UI_W - 100) * (a.ms < a.length ? a.ms : a.length) / a.length, 4, UI_ACCENT);
        ui_keys(NULL, a.message && !a.paused ? "Pause" : "Play", is_wide() ? "Turn" : NULL);
        return;
    }
    ui_keys(NULL, view.zoom == 4 ? "Whole" : "Zoom", T("Save"));
}

static void draw_record(void)
{
    struct wa_audio a;
    char time[16];
    wa_audio(&a);
    when_length(time, sizeof time, a.ms/1000);
    int y = UI_TOP + 34;
    ui_icon((UI_W - 36)/2, y, UI_L, UI_ICON_MIC, a.recording ? UI_ALERT : UI_ACCENT);
    y = ui_text(0, y + 48, UI_W, UI_CENTRE, UI_DIGITS, UI_INK, time) + 10;
    if (a.recording) ui_bar(40, y, UI_W - 80, 12, a.level, 100);
    else ui_bar(40, y, UI_W - 80, 12, a.ms, a.length ? a.length : 1);
    ui_text(0, y + 24, UI_W, UI_CENTRE, UI_SMALL, UI_MUTED, a.recording ? T("Recording") : T("Ready to send"));
    ui_keys(a.recording ? NULL : a.message || a.paused ? "Pause" : "Listen", a.recording ? "Stop" : "Send", "Discard");
}

static void draw(int64_t now)
{
    struct wa_status s;
    wa_status(&s);
    // Linked while this page waited, or unlinked from the other phone
    if (linking != (s.link != WA_LINKED)) {
        linking = s.link != WA_LINKED;
        if (linking) link_open();
        page = LIST;
        list = (struct ui_list){0};
        chat = 0;
    }
    if (linking) {
        link_draw(now);
        return;
    }
    settle(now);
    if (chat) wa_chat(chat, &now_open);
    switch (page) {
    case LIST: draw_list(now); break;
    case FIND: draw_find(); break;
    case ASKING: ui_empty(UI_ICON_SEARCH, "Looking for this number", calls_number(to)); ui_keys(NULL, NULL, NULL); break;
    case NOT_THERE: ui_empty(UI_ICON_PERSON, "Not on WhatsApp", calls_number(to)); ui_keys(NULL, "Send a text", NULL); break;
    case CHAT: draw_chat(now); break;
    case WRITE: draw_write(now); break;
    case OPTIONS: chat_title(); ui_list_draw(&options, 1, option_row, NULL); ui_keys(NULL, "Choose", NULL); break;
    case SURE: chat_title(); draw_sure(); break;
    case REACT: chat_title(); draw_react(now); break;
    case VOTE: chat_title(); draw_vote(); break;
    case VIEW: draw_view(now); break;
    case RECORD: chat_title(); draw_record(); break;
    case PLACE: chat_title(); draw_place(); break;
    case STARRED: draw_starred(now); break;
    case INFO: info_draw(now); break;
    default: choices_draw(now);
    }
    if (noted(now)) ui_note(note);
    else viewer_note(now);
}

static int64_t next(int64_t now)
{
    int64_t due = noted(now) ? note_until : viewer_next(now);
    if (linking) return link_next(now);
    if (page == PLACE) return now + 1000;
    if (page != WRITE) return due;
    if (ui_editor_tick(&editor, now)) return now;
    int64_t letter = ui_editor_due(&editor);
    return letter && letter < due ? letter : due;
}

static void open(int64_t now)
{
    struct wa_status s;
    (void)now;
    wa_status(&s);
    page = LIST;
    list = (struct ui_list){0};
    chat = 0;
    note = NULL;
    fresh = true;
    direct = archived = false;
    linking = s.link != WA_LINKED;
    if (linking) link_open();
}

// After open() if this Tool wasn't open yet. Back then returns to the other one.
static void show(const char *number)
{
    if (linking) return;
    stop_writing();
    leave_chat();
    direct |= fresh;
    if (*number == '#') {          // A chat by its own number, from a notice
        int64_t id = 0;
        for (const char *c = number + 1; *c >= '0' && *c <= '9'; ++c) id = id*10 + *c - '0';
        if (wa_chat(id, &now_open)) enter(id);
        return;
    }
    purpose = TO_WRITE;
    COPY(to, number);
    wa_find(to);
    page = ASKING;
}

static void close(void)
{
    struct wa_status s;
    wa_status(&s);
    stop_writing();
    if (page == RECORD) wa_record_drop();
    if (page == VIEW) wa_show(&(struct wa_view){0});
    if (s.link == WA_LINKING) wa_link_stop();
    leave_chat();
    chat_close();
    viewer_forget();
    page = LIST;
}

// With these, holding a key gives its digit, or the plus.
static bool typing(void)
{
    return linking ? link_typing() : page == FIND || page == LIST || page == CHAT || (page == WRITE && ui_editor_holds(&editor));
}

bool whatsapp_film(void)
{
    struct wa_audio a;
    wa_audio(&a);
    return page == VIEW && film() && a.message && !a.paused;
}

const struct app whatsapp_app = {
    .name = "WhatsApp", .open = open, .close = close, .key = key, .draw = draw, .next = next, .typing = typing, .show = show
};
