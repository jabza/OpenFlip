// Messages: the list of chats, one of them, and what can be done with a message. Texts
// and the chats of Signal and Telegram look and work the same, as far as each can do it.
// What they are comes from talk/talk.h.
#include "app.h"
#include "arrows.h"
#include "calls.h"
#include "contacts.h"
#include "hardware.h"
#include "lang.h"
#include "media.h"
#include "messages.h"
#include "notices.h"
#include "os.h"
#include "platform.h"
#include "text.h"
#include "ui.h"
#include "web/app.h"
#include "when.h"
#include <stdio.h>
#include <string.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum { NOTE_MS = 3000, REPEAT_MS = 400, TYPING_MS = 4000, EDIT_MS = 24*60*60*1000, PLACE_NEW = 60000, FOUND = 16, PAN = 25, JUMP_MS = 10000,
       INVITED = 32, GIF_MS = 70, SAVING_MS = 200, GIFS = 4, SEEK_MS = 700, NEARLY_FULL = 30 };

static enum { LIST, FIND, WAYS, GROUP_NAME, ASKING, CHAT, WRITE, OPTIONS, SEND, SURE, REACT, VOTE, VIEW, SHOOT, GIF, RECORD, PLACE,
              LINKED, STARRED, INFO, CHOICES, PAGES } page;
static bool fresh, direct;       // Direct: another Tool opened the chat and gets it back
static bool archived, joining;    // joining: an account, in messages-join.c
static bool put_off;              // Signal's puzzle, by going back
static bool sends_photo;         // What is written goes below one, or below a film
static int64_t chat;             // The one that is open, or chosen in the list
static struct talk_chat now_open;
static struct talk_message about;  // What Options, a reaction or a picture is about, also if another one comes
static struct ui_list list, people, options, answers, stars;
static struct ui_editor editor;
static char to[TALK_NUMBER], text[TALK_TEXT];
static int64_t answering, editing, send_from, typed_at, note_until;
static const char *note;
static struct talk_view view;      // The picture on the screen
static enum { TO_WRITE, TO_FORWARD, TO_SEND_PERSON, TO_INVITE } purpose;

static void say(const char *what, int64_t now)
{
    notices_hide(); // It takes the same place.
    note = what;
    note_until = now + NOTE_MS;
}

static bool noted(int64_t now) { return note && now < note_until; }
// Signal lets everybody change a message for a day, and Telegram for two.
static bool editable(const struct talk_message *m, int64_t now)
{
    return !*m->from && m->type == TALK_WORDS && m->state != TALK_FAILED && m->state != TALK_SENDING && wall_clock(now) - m->when < EDIT_MS;
}
static bool is_back(enum handset_key k) { return k == HS_BACK || k == HS_LEFT; }

static bool in_use(enum talk_net net)
{
    struct talk_account a;
    talk_account(net, &a);
    return a.link == TALK_IN;
}

static int accounts(void)
{
    struct talk_status s;
    talk_status(&s);
    return s.accounts;
}

static bool by_text(void) { return now_open.net == TALK_SMS; }

// Why a text can't leave
static const char *obstacle(void)
{
    struct phone_status s;
    phone_status(&s);
    return now_open.closed ? N_("You can't reply to this sender.") :
           s.known && !s.radio ? N_("Calls and messages are off. Check flight mode.") :
           s.sim == PHONE_SIM_ABSENT ? N_("There is no SIM card.") :
           s.sim == PHONE_SIM_LOCKED || s.sim == PHONE_SIM_BLOCKED ? N_("The SIM card is locked.") :
           N_("No network. Try again later.");
}

// --- the open chat ---

static void leave_chat(void)
{
    struct talk_audio a;
    talk_audio(&a);
    if (a.message) talk_play_stop();
    talk_open(0);
}

static void enter(int64_t id)
{
    if (!talk_chat(id, &now_open)) return;
    chat = id;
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
    else if (!photo) talk_draft(chat, text);
    ui_editor_open(&editor, text, by_text() ? PHONE_TEXT : sizeof text);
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
    char saved[TALK_TEXT];
    ui_editor_tick(&editor, INT64_MAX); // The letter in hand
    if (sends_photo) {
        view = (struct talk_view){0};
        talk_show(&view);
        return;
    }
    talk_draft(chat, saved);
    if (!editing && strcmp(saved, blank() ? "" : text)) talk_draft_save(chat, blank() ? "" : text);
    if (typed_at) talk_typing(0);
}

static void send_text(int64_t now)
{
    if (sends_photo) {
        bool is_film;
        if (talk_picked(&is_film) != TALK_PICKED) return;
        talk_send_picked(chat, blank() ? "" : text, answering);
        stop_writing();
        page = CHAT;
        chat_end();
        return;
    }
    if (blank()) {
        say("Write something first.", now);
        return;
    }
    if (editing) talk_edit(editing, text);
    else if (!talk_send(chat, text, answering)) {
        say(obstacle(), now);
        return;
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
        talk_typing(chat);
    }
    if (did != UI_EDIT_CANCEL) return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
    stop_writing();
    page = CHAT;
    return APP_DRAW;
}

// --- what can be done with a message, or with the chat ---

static enum option { OPEN_LINK, REPLY, SAVE, RETRY, FORWARD, STAR, UNSTAR, EDIT, DELETE_ONE, DELETE_ALL_SIDES,
                     CALL, VIDEO_CALL, SEND_SOMETHING, DETAILS, PERSON, OTHER_WAY, MUTE, UNMUTE, PIN, UNPIN, ARCHIVE, UNARCHIVE, CLEAR,
                     OPTION_COUNT } offered[12];
static const char *const names[OPTION_COUNT] = {
    [OPEN_LINK] = N_("Open the link"), [REPLY] = N_("Reply"), [SAVE] = N_("Save"), [RETRY] = N_("Try again"),
    [FORWARD] = N_("Forward|message"), [STAR] = N_("Keep with a star"), [UNSTAR] = N_("Take the star off"), [EDIT] = N_("Edit"),
    [DELETE_ONE] = N_("Delete here"), [DELETE_ALL_SIDES] = N_("Delete for everyone"),
    [CALL] = N_("Call"), [VIDEO_CALL] = N_("Video call"), [SEND_SOMETHING] = N_("Send something"),
    [DETAILS] = N_("Details"), [PERSON] = N_("Contact"), [OTHER_WAY] = N_("Write another way"), [MUTE] = N_("Mute"), [UNMUTE] = N_("Unmute"), [PIN] = N_("Pin to the top"), [UNPIN] = N_("Unpin"),
    [ARCHIVE] = N_("Archive"), [UNARCHIVE] = N_("Take out of the archive"), [CLEAR] = N_("Delete the chat")
};
// What can be sent besides words. The last two also fit into a text.
enum { AS_WORDS = 2 };
static const struct thing { enum ui_icon icon; const char *text; } things[] = {
    { UI_ICON_CAMERA, N_("Camera") }, { UI_ICON_GALLERY, N_("From the Gallery") }, { UI_ICON_PLAY, "GIF" },
    { UI_ICON_PIN, N_("Where I am") }, { UI_ICON_PERSON, N_("A contact") }
};
static struct ui_list sends;
// Texts take only the last ones. And it's Telegram that looks for short films.
static bool finds_gifs(void) { struct talk_account a; talk_account(TALK_TELEGRAM, &a); return a.link == TALK_IN; }
static const struct thing *thing(int i)
{
    if (sends.count == AS_WORDS) return &things[COUNT(things) - AS_WORDS + i];
    return &things[i + (i >= 2 && sends.count < COUNT(things))];
}

static bool has_file(const struct talk_message *m)
{
    return m->type == TALK_PHOTO || m->type == TALK_VIDEO || m->type == TALK_VOICE || m->type == TALK_SOUND || m->type == TALK_FILE ||
           m->type == TALK_STICKER || m->type == TALK_GIF;
}
// Files opens them, of whatever kind they are, and keeps them.
static bool opens(const struct talk_message *m)
{
    return m->file == TALK_HERE && !m->once && (m->type == TALK_PHOTO || m->type == TALK_STICKER || m->type == TALK_FILE);
}
static bool is_gone(const struct talk_message *m) { return m->type == TALK_DELETED || m->type == TALK_NEWS; }
static bool can_write(void) { return !now_open.closed; }
static bool has_links(const struct talk_message *m)
{
    struct link found[LINKS_MOST];
    return !is_gone(m) && m->type != TALK_CALL && find_links(m->text, found);
}
// What the centre key does with the chosen message
enum deed { WRITES, REPLIES, FOLLOWS, VIEWS, LOADS, PLAYS, PAUSES, VOTES, MAPS, ADDS, CALLS, RETRIES, OPENS, NOTHING };
static enum deed deed(const struct talk_message *m);

static void open_options(int64_t now)
{
    int n = 0;
    if (chat_chosen(&about)) {
        bool own = !*about.from, real = !is_gone(&about) && about.type != TALK_CALL;
        if (about.type == TALK_NEWS) return;
        if (about.state == TALK_FAILED) offered[n++] = RETRY;
        if (has_links(&about) && deed(&about) != FOLLOWS) offered[n++] = OPEN_LINK;
        if (real && can_write()) offered[n++] = REPLY;
        if (real && !about.once && about.type != TALK_UNKNOWN && about.type != TALK_POLL) offered[n++] = FORWARD;
        if (real) offered[n++] = about.starred ? UNSTAR : STAR;
        if (opens(&about)) offered[n++] = SAVE;
        if (editable(&about, now)) offered[n++] = EDIT;
        if (own && real && about.state != TALK_FAILED && !by_text()) offered[n++] = DELETE_ALL_SIDES;
        offered[n++] = DELETE_ONE;
    } else {
        about.id = 0;
        if (can_write()) offered[n++] = SEND_SOMETHING;
        if (now_open.callable) offered[n++] = CALL;
        if (now_open.callable && !by_text()) offered[n++] = VIDEO_CALL;
        if (!by_text()) offered[n++] = DETAILS;
        else if (*now_open.number) offered[n++] = PERSON;
        if (*now_open.number && accounts()) offered[n++] = OTHER_WAY;
        offered[n++] = now_open.muted ? UNMUTE : MUTE;
        offered[n++] = now_open.pinned ? UNPIN : PIN;
        offered[n++] = now_open.archived ? UNARCHIVE : ARCHIVE;
        offered[n++] = CLEAR;
    }
    options = (struct ui_list){ .count = n };
    page = OPTIONS;
}

static int gif_at;               // The chosen one
static int64_t gif_seek;         // When to look for the words, once no more letters come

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
    if (!talk_pick(path)) {
        say("Can't send this picture", os_now());
        return;
    }
    start_writing(0, false, true);
}

static void find_gif(void)
{
    *to = 0;
    ui_editor_open(&editor, to, sizeof to);
    talk_gifs_find("");
    gif_at = gif_seek = 0;
    page = GIF;
}

static bool keeping;             // A file is being copied to the phone's own
static void save(int64_t now)
{
    char path[TALK_PATH];
    keeping = talk_file(about.id, path) && media_keep(path);
    if (!keeping) say("Couldn't save it", now);
}
static void saved(int64_t now)
{
    enum media_kept how = media_kept();
    if (!keeping || how == MEDIA_KEEPING) return;
    keeping = false;
    say(how == MEDIA_KEPT ? "Saved on the phone" : how == MEDIA_NO_ROOM ? "No room on the phone" : "Couldn't save it", now);
}

static void retry(int64_t now)
{
    struct phone_status s;
    phone_status(&s);
    if (by_text() && (!s.radio || s.sim != PHONE_SIM_READY)) say(obstacle(), now);
    else talk_retry(about.id);
}

static void show_person(const char *number)
{
    char name[PHONE_NAME];
    if (phone_name(number, name)) app_show("contacts", number);
    else contacts_add(number);
}

// --- links in a message ---

static struct link links[LINKS_MOST];
static struct ui_list which;

static void visit(int i, int64_t now)
{
    static char address[LINK_SIZE];
    if (link_address(about.text, &links[i], address)) web_app_visit(address, NULL);
    else say("This link is too long", now);
}

static void follow_link(int64_t now)
{
    which = (struct ui_list){ .count = find_links(about.text, links) };
    if (which.count == 1) visit(0, now);
    else page = LINKED;
}

static enum app_action linked_key(enum handset_key k, int64_t now)
{
    if (ui_list_key(&which, k)) return APP_DRAW;
    if (is_back(k)) page = CHAT;
    else if (k == HS_OK || k == HS_RIGHT) {
        page = CHAT;
        visit(which.selected, now);
    } else return APP_IGNORED;
    return APP_DRAW;
}

// Where it leads comes first, as the rest may not fit.
static void link_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static char address[LINK_SIZE], site[80];
    if (!link_address(about.text, &links[i], address)) return;
    const char *host = address + strlen("https://");
    int size = (int)strcspn(host, "/?#");
    snprintf(site, sizeof site, "%.*s", size, host);
    out->text = site;
    out->detail = host[size] ? host + size : NULL;
}

static void other_way(const char *number, int why);

static void do_option(enum option what, int64_t now)
{
    page = CHAT;
    switch (what) {
    case OPEN_LINK: follow_link(now); break;
    case REPLY: start_writing(about.id, false, false); break;
    case SAVE: save(now); break;
    case RETRY: retry(now); break;
    case FORWARD: find_someone(TO_FORWARD); break;
    case STAR: case UNSTAR: talk_star(about.id, chat, what == STAR); break;
    case EDIT: start_writing(0, true, false); break;
    case SEND_SOMETHING: sends = (struct ui_list){ .count = by_text() ? AS_WORDS : COUNT(things) - !finds_gifs() }; page = SEND; break;
    case CALL: case VIDEO_CALL: calls_chat(chat, what == VIDEO_CALL, now); break;
    case PERSON: show_person(now_open.number); break;
    case OTHER_WAY: other_way(now_open.number, TO_WRITE); break;
    case DETAILS: info_open(chat); page = INFO; break;
    case MUTE: case UNMUTE: talk_mark(chat, TALK_MUTE, what == MUTE); break;
    case PIN: case UNPIN: talk_mark(chat, TALK_PIN, what == PIN); break;
    case ARCHIVE: case UNARCHIVE: talk_mark(chat, TALK_ARCHIVE, what == ARCHIVE); break;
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

static enum app_action send_key(enum handset_key k, int64_t now)
{
    (void)now;
    if (ui_list_key(&sends, k)) return APP_DRAW;
    if (is_back(k)) page = OPTIONS;
    else if (k == HS_OK || k == HS_RIGHT) {
        page = CHAT;
        switch (thing(sends.selected)->icon) {
        case UI_ICON_CAMERA: talk_camera_open(); page = SHOOT; break;
        case UI_ICON_GALLERY: media_pick(got_photo); break;
        case UI_ICON_PLAY: find_gif(); break;
        case UI_ICON_PIN: page = PLACE; break;
        default: find_someone(TO_SEND_PERSON);
        }
    } else return APP_IGNORED;
    return APP_DRAW;
}

static enum app_action sure_key(enum handset_key k, int64_t now)
{
    (void)now;
    if (is_back(k)) page = OPTIONS;
    else if (k != HS_OK) return APP_IGNORED;
    else if (offered[options.selected] == CLEAR) {
        char key[TALK_KEY];
        talk_key(chat, key, sizeof key);
        talk_clear(chat);
        notices_read(key);
        return leave();
    } else {
        talk_delete(about.id, offered[options.selected] == DELETE_ALL_SIDES);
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
            talk_react(about.id, text);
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
        talk_react(about.id, k == HS_OK ? usual[reaction] : "");
        page = CHAT;
    } else return APP_IGNORED;
    return APP_DRAW;
}

// --- a poll ---

static struct talk_poll asks;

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
        talk_vote(about.id, all);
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

static bool film(void) { return about.type == TALK_VIDEO || about.type == TALK_GIF; }

static void look_at(void)
{
    char said[TALK_TEXT];
    COPY(said, about.text);
    readable(said);
    COPY(about.text, said);
    view = (struct talk_view){ .message = about.id, .width = UI_W, .height = UI_BOTTOM - UI_TOP - caption_height(), .zoom = 1, .x = 50, .y = 50 };
    talk_show(&view);
    if (film()) talk_play(about.id);
    page = VIEW;
}

static bool is_wide(void) { return about.width > about.height; }

static void close_view(void)
{
    if (film()) talk_play_stop();
    view = (struct talk_view){0};
    page = CHAT;
}

// A film. Turned, it fills the screen and has no room for what the keys do.
static enum app_action film_key(enum handset_key k, int64_t now)
{
    static struct arrows arrows;
    struct talk_audio a;
    talk_audio(&a);
    if (k == HS_OK) {
        talk_play(about.id);          // Also once more from the start
        return APP_DRAW;
    }
    if (about.type == TALK_GIF && k == HS_LEFT) k = HS_BACK;
    if ((k == HS_LEFT || k == HS_RIGHT) && a.message) {
        int64_t to = arrows_to(&arrows, k, JUMP_MS, a.ms, a.length, now);
        if (to < 0) return APP_IGNORED;
        talk_play_from((int)to);
    } else if ((k == HS_RIGHT_SOFT && is_wide()) || (k == HS_BACK && view.turned)) {
        view.turned = !view.turned;
        view.height = view.turned ? UI_H : UI_BOTTOM - UI_TOP - caption_height();
    } else if (k == HS_BACK) close_view();
    else return APP_IGNORED;
    talk_show(&view);
    return APP_DRAW;
}

static enum app_action view_key(enum handset_key k, int64_t now)
{
    if (film()) return film_key(k, now);
    int *move = k == HS_LEFT || k == HS_RIGHT ? &view.x : &view.y;
    if (k == HS_BACK || (view.zoom == 1 && k == HS_LEFT)) close_view();
    else if (k == HS_OK) {
        view.zoom = view.zoom == 4 ? 1 : view.zoom * 2;
        view.height = UI_BOTTOM - UI_TOP - (view.zoom == 1 ? caption_height() : 0);
        view.x = view.y = 50;
    } else if (view.zoom > 1 && (k == HS_LEFT || k == HS_RIGHT || k == HS_UP || k == HS_DOWN)) {
        *move += k == HS_LEFT || k == HS_UP ? -PAN : PAN;
        *move = *move < 0 ? 0 : *move > 100 ? 100 : *move;
    } else if (k == HS_RIGHT_SOFT && !about.once) {
        save(now);
        return APP_DRAW;
    } else return APP_IGNORED;
    talk_show(&view);
    return APP_DRAW;
}

// --- a picture from the camera ---

static void leave_camera(void)
{
    view = (struct talk_view){0};
    talk_show(&view);
    talk_camera_close();
}

static enum app_action camera_key(enum handset_key k, int64_t now)
{
    (void)now;
    struct talk_camera c;
    talk_camera(&c);
    if (is_back(k) && !c.filming) {
        leave_camera();
        page = CHAT;
    } else if (k == HS_OK && c.filming) talk_camera_film(false);
    else if (k == HS_OK && c.there) talk_camera_snap();
    else if (k == HS_RIGHT_SOFT && c.there && !c.filming) talk_camera_film(true);
    else return APP_IGNORED;
    return APP_DRAW;
}

static void draw_camera(void)
{
    struct talk_camera c;
    char time[24];
    int w, h;
    talk_camera(&c);
    when_length(time, sizeof time, c.ms/1000);
    ui_title(c.filming ? time : T("Camera"));
    if (c.failed) {
        ui_empty(UI_ICON_CAMERA, "The camera doesn't answer", T("Another Tool may be using it."));
        ui_keys(NULL, NULL, NULL);
        return;
    }
    if (view.message != TALK_FINDER) {
        view = (struct talk_view){ .message = TALK_FINDER, .width = UI_W, .height = UI_BOTTOM - UI_TOP, .zoom = 1, .x = 50, .y = 50 };
        talk_show(&view);
    }
    const uint16_t *pixels = talk_shown(&w, &h);
    if (pixels && h <= UI_BOTTOM - UI_TOP) ui_image((UI_W - w)/2, UI_TOP + (UI_BOTTOM - UI_TOP - h)/2, w, h, pixels);
    else ui_empty(UI_ICON_CAMERA, "Opening camera", NULL);
    if (c.filming) ui_icon(UI_W - 34, UI_TOP + 8, UI_M, UI_ICON_VIDEO, UI_ALERT);
    ui_keys(NULL, c.filming ? "Stop" : c.there ? "Photo" : NULL, c.there && !c.filming ? "Video" : NULL);
}

// --- a GIF ---

static enum app_action gif_key(enum handset_key k, int64_t now)
{
    int count;
    talk_gifs(&count);
    if (count && (k == HS_LEFT || k == HS_RIGHT || k == HS_UP || k == HS_DOWN)) {
        int to_ = gif_at + (k == HS_LEFT ? -1 : k == HS_RIGHT ? 1 : k == HS_UP ? -2 : 2);
        if (k == HS_LEFT && !gif_at) page = CHAT;
        else if (to_ >= 0 && to_ < count) gif_at = to_;
        else if (k == HS_DOWN && gif_at/2 < (count - 1)/2) gif_at = count - 1;
        return APP_DRAW;
    }
    if (k == HS_OK) {
        if (!count) return APP_IGNORED;
        talk_send_gif(chat, gif_at, 0);
        page = CHAT;
        chat_end();
        return APP_DRAW;
    }
    bool empty = !*to;
    enum ui_edit did = ui_editor_key(&editor, k, now);
    if (did == UI_EDIT_CANCEL || (empty && k == HS_BACK)) page = CHAT;
    if (did == UI_EDIT_CHANGED) gif_seek = now + SEEK_MS;
    return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
}

static void draw_gifs(int64_t now)
{
    static uint16_t pixels[GIFS][TALK_GIF_W * TALK_GIF_H];
    enum { X = 8, STEP = TALK_GIF_W + 8 };
    int count, h = ui_height(UI_BODY) + 14, y = UI_TOP + 8;
    enum talk_search is = talk_gifs(&count);
    if (gif_seek && now >= gif_seek && editor.pending == HS_NONE) {
        talk_gifs_find(to);
        gif_at = gif_seek = 0;
    }
    if (gif_at >= count) gif_at = 0;
    ui_title("GIF");
    ui_editor_draw(&editor, y, h);
    if (!*to && editor.pending == HS_NONE) ui_text(20, y + 7, UI_W - 40, UI_LEFT, UI_BODY, UI_MUTED, T("What should it show?"));
    y += h + 8;
    int first = gif_at/2 * 2;
    if (first && first + 2 >= count) first -= 2;
    for (int i = 0; i < GIFS && first + i < count; ++i) {
        int x = X + i%2 * STEP, at = y + i/2 * (TALK_GIF_H + 8);
        if (talk_gif(first + i, now, pixels[i])) ui_image(x, at, TALK_GIF_W, TALK_GIF_H, pixels[i]);
        else ui_fill(x, at, TALK_GIF_W, TALK_GIF_H, UI_FIELD);
        if (first + i == gif_at) ui_ring(x, at, TALK_GIF_W, TALK_GIF_H);
    }
    if (!count) ui_text(0, y + 60, UI_W, UI_CENTRE, UI_BODY, UI_MUTED, is == TALK_ASKING ? T("Looking") : is == TALK_NO_ANSWER ? T("No connection") : T("Nothing found"));
    ui_keys(NULL, count ? "Send" : NULL, *to ? "Delete" : NULL);
}

// --- where I am ---

static bool placed(struct position *p) { return place_get(p) && p->age < PLACE_NEW; }

static enum app_action place_key(enum handset_key k, int64_t now)
{
    struct position p;
    if (is_back(k)) page = CHAT;
    else if (k == HS_OK && placed(&p)) {
        if (!talk_send_place(chat, p.latitude, p.longitude)) say(obstacle(), now);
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
    ui_empty(UI_ICON_PIN, here ? "Send where you are?" : "Looking for where you are", here ? line : T("It works best outside."));
    ui_keys(NULL, here ? "Send" : NULL, NULL);
}

// --- a voice message of my own ---

static enum app_action record_key(enum handset_key k, int64_t now)
{
    (void)now;
    struct talk_audio a;
    talk_audio(&a);
    if (is_back(k) || k == HS_RIGHT_SOFT) {
        talk_record_drop();
        page = CHAT;
    } else if (k == HS_OK && a.recording) talk_record_stop();
    else if (k == HS_OK) {
        talk_record_send(chat);
        page = CHAT;
        chat_end();
    } else if (k == HS_LEFT_SOFT && !a.recording) talk_play(0);
    else return APP_IGNORED;
    return APP_DRAW;
}

// --- the chat ---

static enum deed deed(const struct talk_message *m)
{
    struct talk_audio a;
    talk_audio(&a);
    if (m->state == TALK_FAILED) return RETRIES;
    if (m->once && m->file == TALK_LOST) return NOTHING;
    if (has_file(m) && m->file != TALK_HERE) return m->file == TALK_NOT_HERE ? LOADS : NOTHING;
    switch (m->type) {
    case TALK_VIDEO: case TALK_GIF: return PLAYS;
    case TALK_PHOTO: case TALK_STICKER: return VIEWS;
    case TALK_VOICE: case TALK_SOUND: return a.message == m->id && !a.paused ? PAUSES : PLAYS;
    case TALK_FILE: return opens(m) ? OPENS : NOTHING;
    case TALK_PLACE: return MAPS;
    case TALK_PERSON: return ADDS;
    case TALK_POLL: return VOTES;
    case TALK_CALL: return now_open.callable ? CALLS : NOTHING;
    case TALK_WORDS: return has_links(m) ? FOLLOWS : can_write() ? REPLIES : NOTHING;
    default: return NOTHING;
    }
}

static void do_deed(int64_t now)
{
    char name[TALK_NAME], number[TALK_NUMBER], place[48], path[TALK_PATH];
    double latitude, longitude;
    if (!chat_chosen(&about)) {
        if (can_write()) start_writing(0, false, false);
        else say(by_text() ? obstacle() : "You can't write here", now);
        return;
    }
    switch (deed(&about)) {
    case REPLIES: start_writing(about.id, false, false); break;
    case FOLLOWS: follow_link(now); break;
    case VIEWS: look_at(); break;
    case LOADS: talk_fetch(about.id); break;
    case PLAYS: case PAUSES:
        if (film()) look_at();
        else talk_play(about.id);
        break;
    case OPENS:
        if (talk_file(about.id, path)) app_show("files", path);
        break;
    case RETRIES: retry(now); break;
    case CALLS: calls_chat(chat, about.video, now); break;
    case VOTES:
        talk_poll(about.id, &asks);
        answers = (struct ui_list){ .count = asks.count };
        page = VOTE;
        break;
    case MAPS:
        if (!talk_place(about.id, &latitude, &longitude)) break;
        snprintf(place, sizeof place, "%.6f,%.6f", latitude, longitude);
        app_show("maps", place);
        break;
    case ADDS:
        if (talk_person(about.id, name, number)) show_person(number);
        break;
    default: break;
    }
}

static bool can_react(const struct talk_message *m) { return !by_text() && !is_gone(m) && m->type != TALK_CALL; }

static enum app_action chat_key(enum handset_key k, int64_t now)
{
    bool message = false;
    if (k == HS_LEFT_SOFT) message = chat_chosen(&about);
    if (is_back(k)) return leave();
    if (k == HS_OK) do_deed(now);
    else if (k == HS_CALL && now_open.callable) calls_chat(chat, false, now);
    else if (k == HS_RIGHT_SOFT) open_options(now);
    else if (k == HS_LEFT_SOFT && message && can_react(&about)) {
        reaction = 0;
        editor.symbol = -1;
        page = REACT;
    } else if (k == HS_LEFT_SOFT && !message && can_write() && !by_text()) {
        talk_record();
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
static int before;                // 1 if the row for a new group is above them
static enum talk_net group_net;
static char invited[INVITED][TALK_NUMBER];
static int invited_count;

static int invited_at(const char *number)
{
    for (int i = 0; i < invited_count; ++i) if (!strcmp(invited[i], number)) return i;
    return -1;
}

static void fill_people(void)
{
    struct talk_chat c;
    char name[PHONE_NAME], clean[PHONE_NUMBER];
    group_count = 0;
    bool chats_too = purpose == TO_WRITE || purpose == TO_FORWARD;
    for (int i = 0; group_count < FOUND && chats_too && talk_chats(false, to, i, &c); ++i)
        if (c.closed || (purpose == TO_FORWARD && !talk_can_forward(&about, c.id))) continue;
        else if (*to ? c.group || !phone_name(c.number, name) : purpose == TO_FORWARD) groups[group_count++] = i;
    bool all = purpose == TO_FORWARD && !*to;
    before = purpose == TO_WRITE && !*to && accounts();
    people.count = before + group_count + (all ? 0 : phone_contact_count(to)) +
                   (*to && (purpose == TO_WRITE || purpose == TO_INVITE) && phone_dialable(to, clean));
    if (people.selected >= people.count) people.selected = people.count ? people.count - 1 : 0;
}

// Whoever it was for. The chat is known now.
static void arrive(int64_t id)
{
    bool left = purpose != TO_FORWARD || talk_forward(&about, id);
    enter(id);
    if (purpose != TO_WRITE) chat_end();
    if (!left) say(obstacle(), os_now());
    // Nothing to read yet, so the owner came here to write.
    else if (purpose == TO_WRITE && !talk_message_count(id) && can_write()) start_writing(0, false, false);
}

// --- which way to write to somebody, or where a new group goes ---

static enum talk_net way[TALK_WAYS];
static struct ui_list ways;
static int64_t there[TALK_WAYS];  // The chat with them in each, as far as it's known
static enum talk_search looking;
static bool moved;                // The owner has looked at the rows already
static bool instead;              // Of the chat that is open

static bool passable(int i)
{
    return purpose == TO_INVITE || (there[way[i]] && (purpose != TO_FORWARD || talk_can_forward(&about, there[way[i]])));
}

static void other_way(const char *number, int why)
{
    char person[TALK_NUMBER];
    COPY(person, number);
    COPY(to, person);
    instead = page == CHAT;
    purpose = why;
    ways = (struct ui_list){0};
    for (int i = 0; i < TALK_NETS; ++i) if (in_use(i)) way[ways.count++] = i;
    memset(there, 0, sizeof there);
    moved = false;
    if (why != TO_INVITE) {
        way[ways.count++] = TALK_SMS;
        talk_find(to);
        looking = TALK_ASKING;
    }
    page = WAYS;
}

// Without a choice to make it goes straight there. Somebody known is written to where
// that was done last.
static void write_to(const char *number, int why)
{
    struct talk_chat c;
    int64_t id = talk_latest(number);
    if (!id && !accounts()) id = talk_text_chat(number);
    purpose = why;
    if (id && talk_chat(id, &c) && !c.closed && (why != TO_FORWARD || talk_can_forward(&about, id))) arrive(id);
    else if (accounts()) other_way(number, why);
    else if (id) enter(id);
}

static void name_group(void)
{
    *text = 0;
    ui_editor_open(&editor, text, TALK_NAME);
    page = GROUP_NAME;
}

static void begin_group(enum talk_net net)
{
    group_net = net;
    invited_count = 0;
    find_someone(TO_INVITE);
}

static void new_group(void)
{
    if (accounts() > 1) other_way("", TO_INVITE);
    else begin_group(in_use(TALK_SIGNAL) ? TALK_SIGNAL : TALK_TELEGRAM);
}

static void choose_person(void)
{
    struct talk_chat c;
    struct contact person;
    int i = people.selected - before;
    bool known = i >= group_count && phone_contacts(to, i - group_count, &person, 1);
    if (i < 0) new_group();
    else if (i < group_count) {
        if (talk_chats(false, to, groups[i], &c)) arrive(c.id);
    } else if (purpose == TO_SEND_PERSON) {
        if (known && !talk_send_person(chat, person.name, person.number)) say(obstacle(), os_now());
        page = CHAT;
        chat_end();
    } else if (purpose == TO_INVITE) {
        const char *number = known ? person.number : to;
        int at = invited_at(number);
        if (at >= 0) memmove(invited[at], invited[at + 1], (size_t)(--invited_count - at) * sizeof *invited);
        else if (invited_count < INVITED) COPY(invited[invited_count++], number);
        if (*to) find_someone(TO_INVITE);
    } else write_to(known ? person.number : to, purpose);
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
    if (k == HS_RIGHT_SOFT && !*to && purpose == TO_INVITE && invited_count) {
        name_group();
        return APP_DRAW;
    }
    // Holding 0 gives the plus of a number from abroad. The press wrote the 0.
    if (k == HS_HOLD_0 && !strcmp(to, "0")) {
        *to = '+';
        return APP_DRAW;
    }
    size_t was = strlen(to);
    enum ui_edit did = ui_editor_key(&editor, k, now);
    if (did == UI_EDIT_CANCEL || (!was && k == HS_BACK)) page = purpose == TO_WRITE || purpose == TO_INVITE ? LIST : CHAT;
    if (strlen(to) != was) people.selected = 0;
    return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
}

static enum app_action group_name_key(enum handset_key k, int64_t now)
{
    enum ui_edit did = ui_editor_key(&editor, k, now);
    if (did == UI_EDIT_CANCEL) find_someone(TO_INVITE);
    if (did == UI_EDIT_DONE && !blank()) {
        const char *numbers[INVITED];
        for (int i = 0; i < invited_count; ++i) numbers[i] = invited[i];
        talk_group(group_net, text, numbers, invited_count);
        COPY(to, text);
        page = ASKING;
    }
    return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
}

static enum app_action ways_key(enum handset_key k, int64_t now)
{
    (void)now;
    moved = true;
    if (ui_list_key(&ways, k)) return APP_DRAW;
    if (is_back(k)) page = instead || purpose == TO_FORWARD ? CHAT : LIST;
    else if ((k != HS_OK && k != HS_RIGHT) || !passable(ways.selected)) return APP_IGNORED;
    else if (purpose == TO_INVITE) begin_group(way[ways.selected]);
    else arrive(there[way[ways.selected]]);
    return APP_DRAW;
}

static void way_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->icon = chat_net_icon(way[i]);
    out->text = chat_net(way[i]);
    if (purpose == TO_INVITE) return;
    bool text = way[i] == TALK_SMS;
    out->detail = there[way[i]] ? !passable(i) ? T("Takes only words") : text ? T("Reaches any phone") : T("They are here") :
                  text ? T("Not for this number") : looking == TALK_ASKING ? T("Looking") : looking == TALK_NO_ANSWER ? T("No connection") : T("Not there");
}

static void draw_ways(void)
{
    char name[PHONE_NAME];
    bool group = purpose == TO_INVITE;
    ui_title(group ? T("New group") : phone_name(to, name) ? name : calls_number(to));
    int y = ui_para(UI_PAD, UI_TOP + 12, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_MUTED,
                    group ? T("Everybody in it has to be on the same one.") : T("How do you want to write?")) + 8;
    ui_list_draw_in(&ways, group ? 1 : 2, y, UI_BOTTOM, way_row, NULL);
    ui_keys(NULL, passable(ways.selected) ? "Choose" : NULL, NULL);
}

static enum app_action asking_key(enum handset_key k, int64_t now)
{
    (void)now;
    if (!is_back(k)) return APP_IGNORED;
    page = LIST;
    return APP_DRAW;
}

// The answer to a question that was asked before
static void settle(int64_t now)
{
    bool is_film;
    if (page == SHOOT && talk_picked(&is_film) >= TALK_PICKING) {
        leave_camera();
        start_writing(0, false, true);
    }
    if (page == WRITE && sends_photo && talk_picked(&is_film) == TALK_NO_PHOTO) {
        stop_writing();
        say("Can't send this picture", now);
        page = CHAT;
    }
    if (page == WAYS && purpose != TO_INVITE && looking == TALK_ASKING) {
        looking = talk_found(there);
        // The first one that works, but not the one that the owner comes from
        for (int i = ways.count; !moved && i--;) if (passable(i) && !(instead && there[way[i]] == chat)) ways.selected = i;
    }
    if (page != ASKING) return;
    enum talk_search is = talk_found(there);
    if (is == TALK_FOUND) arrive(there[group_net]);
    else if (is != TALK_ASKING) {
        say(is == TALK_NO_ANSWER ? "No connection. Try again later." : "The group couldn't be started", now);
        page = LIST;
    }
}

// --- the list ---

static int chats;                 // Archived, Starred and Settings or joining follow after them.
static bool has_archive, has_stars;

// A message may have moved it up. Stay on the same chat.
static void follow(void)
{
    struct talk_chat c;
    chats = talk_chat_count(archived, NULL);
    has_archive = !archived && talk_chat_count(true, NULL);
    has_stars = !archived && talk_starred_count();
    list.count = chats + (archived ? 0 : has_archive + has_stars + 1);
    for (int i = 0; chat && i < chats; ++i) if (talk_chats(archived, NULL, i, &c) && c.id == chat) list.selected = i;
    if (list.selected >= list.count) list.selected = list.count ? list.count - 1 : 0;
    chat = talk_chats(archived, NULL, list.selected, &c) ? c.id : 0;
}

static enum app_action list_key(enum handset_key k, int64_t now)
{
    follow();
    if (is_back(k)) {
        if (!archived) return APP_BACK;
        archived = false;
        list = (struct ui_list){ .selected = talk_chat_count(false, NULL) };
        chat = 0;
    } else if (k == HS_RIGHT_SOFT && !archived) find_someone(TO_WRITE);
    else if (k >= HS_DIGIT_0 && k <= HS_DIGIT_9 && !archived) {
        find_someone(TO_WRITE);
        find_key(k, now);
    } else if (ui_list_key(&list, k)) {
        chat = 0;
        follow();
    } else if (k == HS_CALL && chat) {
        struct talk_chat c;
        if (!talk_chat(chat, &c) || !c.callable) return APP_IGNORED;
        calls_chat(chat, false, now);
    } else if (k != HS_OK && k != HS_RIGHT) return APP_IGNORED;
    else if (chat) enter(chat);
    else if (has_archive && list.selected == chats) {
        archived = true;
        list = (struct ui_list){0};
    } else if (has_stars && list.selected == chats + has_archive) {
        stars = (struct ui_list){0};
        page = STARRED;
    } else if (archived) return APP_IGNORED;
    else if (accounts()) {
        choices_open();
        page = CHOICES;
    } else {
        join_open();
        joining = true;
    }
    return APP_DRAW;
}

// --- what has a star, of all chats ---

static enum app_action starred_key(enum handset_key k, int64_t now)
{
    (void)now;
    struct talk_chat c;
    int64_t id;
    if (ui_list_key(&stars, k)) return APP_DRAW;
    if (is_back(k)) page = LIST;
    else if ((k == HS_OK || k == HS_RIGHT) && talk_starred(stars.selected, &id, &about) && talk_chat(id, &c)) {
        enter(id);
        chat_open(id, about.id);
    } else return APP_IGNORED;
    return APP_DRAW;
}

static void starred_row(int i, struct ui_row *out, void *today)
{
    static struct talk_message m;
    static struct talk_chat c;
    static char line[TALK_START], tag[24];
    int64_t id;
    if (!talk_starred(i, &id, &m)) return;
    talk_chat(id, &c);
    readable(m.text);
    chat_about(line, sizeof line, m.type, m.text);
    when_short(tag, sizeof tag, m.when, *(const int64_t *)today);
    *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = line, .detail = !*m.from ? T("You") : c.group ? m.from : c.name, .tag = tag };
}

static void draw_starred(int64_t now)
{
    int64_t today = wall_clock(now);
    stars.count = talk_starred_count();
    if (stars.selected >= stars.count) stars.selected = stars.count ? stars.count - 1 : 0;
    ui_title(T("With a star"));
    if (!stars.count) ui_empty(UI_ICON_TEXT, "Nothing has a star", NULL);
    else ui_list_draw(&stars, 2, starred_row, &today);
    ui_keys(NULL, stars.count ? "Open" : NULL, NULL);
}

static enum app_action info_key_(enum handset_key k, int64_t now)
{
    enum info_did did = info_key(k, now);
    if (did == INFO_LEAVES) page = CHAT;
    if (did != INFO_WRITES) return APP_DRAW;
    char number[TALK_NUMBER];
    info_who(number);
    write_to(number, TO_WRITE);
    return APP_DRAW;
}

static enum app_action choices_key_(enum handset_key k, int64_t now)
{
    enum choice_did did = choices_key(k, now);
    if (did == CHOICE_LEAVES) page = LIST;
    if (did == CHOICE_JOINS) {
        join_one(choices_net());
        joining = true;
    }
    return APP_DRAW;
}

// Joined while the steps were on the screen
static void finish(void)
{
    if (!join_asks()) put_off = false;
    else if (!joining && !put_off && (page == LIST || page == CHAT)) {
        // It comes once, and again when this Tool is opened again.
        joining = put_off = true;
        join_puzzle();
    }
    if (!joining || !join_done()) return;
    joining = false;
    if (join_puzzling()) return;
    page = LIST;
    list = (struct ui_list){0};
    chat = 0;
}

static enum app_action key(enum handset_key k, int64_t now)
{
    static enum app_action (*const keys[PAGES])(enum handset_key, int64_t) = {
        [LIST] = list_key, [FIND] = find_key, [WAYS] = ways_key, [GROUP_NAME] = group_name_key, [SEND] = send_key, [SHOOT] = camera_key,
        [GIF] = gif_key, [ASKING] = asking_key, [CHAT] = chat_key, [WRITE] = write_key, [LINKED] = linked_key,
        [OPTIONS] = options_key, [SURE] = sure_key, [REACT] = react_key, [VOTE] = vote_key, [VIEW] = view_key, [RECORD] = record_key,
        [PLACE] = place_key, [STARRED] = starred_key,
        [INFO] = info_key_, [CHOICES] = choices_key_
    };
    bool said = note != NULL;
    note = NULL;
    fresh = false;
    finish();
    if (joining) {
        enum join_did did = join_key(k, now);
        if (did == JOIN_LEAVES) joining = false; // Back to the list or the settings
        return did == JOIN_IGNORES ? APP_IGNORED : APP_DRAW;
    }
    settle(now);
    if (chat) talk_chat(chat, &now_open);
    enum app_action did = keys[page](k, now);
    return said && did == APP_IGNORED ? APP_DRAW : did;
}

// --- drawing ---

// The last row while there's no account
static void join_row(struct ui_row *out)
{
    *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = T("Add an account"), .detail = T("Signal or Telegram"), .mark = UI_MORE };
    for (int i = 0; i < TALK_NETS; ++i) {
        struct talk_account a;
        talk_account(i, &a);
        if (a.link != TALK_JOINING) continue;
        out->text = T("Go on joining");
        out->detail = chat_net(i);
    }
}

static void list_row(int i, struct ui_row *out, void *used)
{
    static struct talk_chat c;
    static char line[TALK_START + 2*TALK_NAME], tag[24], first[TALK_NAME], what[TALK_START + 32];
    if (i >= chats) {
        bool archive = has_archive && i == chats, starred = has_stars && i == chats + has_archive;
        if (!archive && !starred && !*(bool *)used) join_row(out);
        else *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = archive ? T("Archived") : starred ? T("With a star") : T("Settings"), .mark = UI_MORE };
        return;
    }
    if (!talk_chats(archived, NULL, i, &c)) return;
    readable(c.last);
    chat_first_name(first, sizeof first, c.who);
    if (*c.typing) {
        chat_first_name(first, sizeof first, c.typing);
        snprintf(line, sizeof line, T("%s is writing"), first);
    } else {
        struct talk_message last = { .type = c.type, .state = c.state, .seconds = c.seconds, .video = c.video };
        chat_about(what, sizeof what, c.draft ? TALK_WORDS : c.type, c.type == TALK_CALL && !c.draft ? chat_call(&last) : c.last);
        bool own = c.state != TALK_RECEIVED && c.type != TALK_CALL;
        // The selected row is bold as well, so unread has a sign of its own.
        snprintf(line, sizeof line, "%s%s%s%s", c.unread ? "\u2022 " : "",
                 c.draft ? T("Draft: ") : c.state == TALK_FAILED ? T("Not sent: ") : own ? T("You: ") : *first ? first : "",
                 !c.draft && !own && *first ? ": " : "", what);
    }
    when_short(tag, sizeof tag, c.when, wall_clock(os_now()));
    *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = c.name, .detail = line, .tag = tag, .strong = c.unread,
                            .sign = chat_net_icon(c.net) };
}

static void draw_list(int64_t now)
{
    struct talk_status s;
    char loading[48];
    (void)now;
    talk_status(&s);
    bool used = s.accounts;
    follow();
    snprintf(loading, sizeof loading, T("Loading %d%%"), s.loading);
    ui_title(archived ? T("Archived") : !used ? T("Messages") : s.online == TALK_CONNECTING ? T("Connecting") : s.online == TALK_OFFLINE ? T("Offline") :
             s.loading >= 0 ? loading : T("Messages"));
    if (list.count) ui_list_draw(&list, 2, list_row, &used);
    if (!chats) ui_text(0, (UI_TOP + UI_BOTTOM)/2, UI_W, UI_CENTRE, UI_BODY, UI_MUTED, T("No messages"));
    ui_keys(NULL, list.count ? "Open" : NULL, archived ? NULL : "New");
}

static void person_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static struct talk_chat c;
    static struct contact person;
    i -= before;
    if (i < 0) {
        out->text = T("New group");
        out->detail = T("For several people");
        out->mark = UI_MORE;
    } else if (i < group_count) {
        if (!talk_chats(false, to, groups[i], &c)) return;
        out->sign = chat_net_icon(c.net);
        out->text = c.name;
        out->detail = c.group ? T("Group") : calls_number(c.number);
    } else if (phone_contacts(to, i - group_count, &person, 1)) {
        out->text = person.name;
        out->detail = calls_number(person.number);
        if (purpose == TO_INVITE) out->mark = invited_at(person.number) >= 0 ? UI_CHOSEN : UI_NOT_CHOSEN;
    } else {
        out->text = to;
        out->detail = purpose == TO_INVITE ? T("Add this number") : T("Write to this number");
    }
}

static void draw_find(void)
{
    int y = UI_TOP + 8, h = ui_height(UI_BODY) + 14;
    char title[40];
    if (invited_count) snprintf(title, sizeof title, T("%d chosen"), invited_count);
    else COPY(title, T("New group"));
    ui_title(purpose == TO_FORWARD ? T("Forward to") : purpose == TO_SEND_PERSON ? T("Send a contact") : purpose == TO_INVITE ? title : T("New message"));
    fill_people();
    ui_editor_draw(&editor, y, h);
    y += h + 8;
    if (!*to) y = ui_text(UI_PAD, y, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_MUTED, T("A number or a name")) + 8;
    ui_list_draw_in(&people, 2, y, UI_BOTTOM, person_row, NULL);
    ui_keys(NULL, !people.count ? NULL : purpose == TO_INVITE ? "Choose" : purpose != TO_WRITE ? "Send" : people.selected < before ? "Open" : "Write",
            *to ? "Delete" : purpose == TO_INVITE && invited_count ? "Next" : NULL);
}

static void draw_group_name(void)
{
    int h = ui_height(UI_BODY) + 14;
    ui_title(T("Name of the group"));
    ui_editor_draw(&editor, UI_TOP + 12, h);
    ui_editor_hint(&editor, UI_TOP + 18 + h);
    ui_keys(NULL, blank() ? NULL : "Start", "Delete");
}

static void chat_title(void)
{
    static char line[TALK_NAME + 32];
    if (*now_open.typing) {
        char first[TALK_NAME];
        chat_first_name(first, sizeof first, now_open.typing);
        snprintf(line, sizeof line, T("%s is writing"), first);
    } else COPY(line, now_open.name);
    ui_title(line);
}

static void draw_chat(int64_t now)
{
    static const char *const deeds[] = {
        [WRITES] = N_("Write"), [REPLIES] = N_("Reply"), [FOLLOWS] = N_("Open"), [VIEWS] = N_("View"), [LOADS] = N_("Load"), [PLAYS] = N_("Play"),
        [PAUSES] = N_("Pause"), [VOTES] = N_("Vote"), [MAPS] = N_("Map"), [ADDS] = N_("Contact"), [CALLS] = N_("Call"),
        [RETRIES] = N_("Try again"), [OPENS] = N_("Open"), [NOTHING] = NULL
    };
    struct talk_message m;
    chat_title();
    chat_draw(now, UI_BOTTOM, false);
    char key[TALK_KEY];
    talk_key(chat, key, sizeof key);
    notices_read(key);
    bool message = chat_chosen(&m);
    ui_keys(message ? can_react(&m) ? "React" : NULL : can_write() && !by_text() ? "Voice" : NULL,
            message ? deeds[deed(&m)] : can_write() ? "Write" : NULL, message && m.type == TALK_NEWS ? NULL : "Options");
}

static void draw_photo(int bottom)
{
    int w, h;
    if (view.message != TALK_PICK || view.height != bottom - UI_TOP) {
        view = (struct talk_view){ .message = TALK_PICK, .width = UI_W, .height = bottom - UI_TOP, .zoom = 1, .x = 50, .y = 50 };
        talk_show(&view);
    }
    const uint16_t *pixels = talk_shown(&w, &h);
    if (pixels && h <= bottom - UI_TOP) ui_image((UI_W - w)/2, UI_TOP + (bottom - UI_TOP - h)/2, w, h, pixels);
    else ui_text(0, UI_TOP + (bottom - UI_TOP - ui_height(UI_BODY))/2, UI_W, UI_CENTRE, UI_BODY, UI_MUTED, T("Opening"));
}

// How much of a text is used, once that matters. It takes the place of the hint for
// the symbols, which is known by now.
static void draw_size(int y)
{
    struct sms_size size = sms_size(text);
    char line[24];
    if (editor.error || *editor.keys || (size.parts == 1 && size.room - size.used > NEARLY_FULL)) return;
    snprintf(line, sizeof line, "%d/%d %d", size.used, size.room, size.parts);
    ui_fill(UI_W/2, y, UI_W/2, ui_height(UI_SMALL), UI_BG);
    ui_text(UI_W/2, y, UI_W/2 - UI_PAD, UI_RIGHT, UI_SMALL, UI_MUTED, line);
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
    if (!*text && editor.pending == HS_NONE) ui_text(20, y + 5, ROOM - 20, UI_LEFT, UI_BODY, UI_MUTED, sends_photo ? T("A few words") : chat_hint(now_open.net));
    if (!symbols) {
        ui_editor_hint(&editor, y + h + 4);
        if (by_text()) draw_size(y + h + 4);
    }
    ui_keys(NULL, symbols ? "Insert" : sends_photo ? talk_picked(&(bool){0}) == TALK_PICKED ? "Send" : NULL : blank() ? NULL : editing ? "Save" : "Send", symbols ? NULL : "Delete");
}

static void option_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    char name[PHONE_NAME];
    enum option is = offered[i];
    out->text = is == PERSON && !phone_name(now_open.number, name) ? T("Add to contacts") :
                is == DELETE_ONE && by_text() ? T("Delete message") : T(names[is]);
    if (is == SEND_SOMETHING) out->mark = UI_MORE;
}

static void send_row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->icon = thing(i)->icon;
    out->text = T(thing(i)->text);
}

static void draw_sure(void)
{
    char what[TALK_START + 32];
    enum option is = offered[options.selected];
    chat_about(what, sizeof what, about.type, about.text);
    readable(what);
    ui_confirm(UI_ICON_DELETE, is == CLEAR ? "Delete this chat?" : is == DELETE_ONE ? "Delete this message?" : "Delete for everyone?",
               is == CLEAR ? now_open.group ? T("You stay in the group.") : T("They keep what you wrote.") : is == DELETE_ONE && !by_text() ? T("The others keep it.") : what);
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
    char title[TALK_NAME], time[24];
    const uint16_t *pixels = talk_shown(&w, &h);
    chat_first_name(title, sizeof title, *about.from ? about.from : T("You"));
    when_short(time, sizeof time, about.when, wall_clock(now));
    char line[TALK_NAME + 32];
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
        struct talk_audio a;
        char at[16], all[16];
        if (about.type == TALK_GIF) {
            ui_keys(NULL, NULL, is_wide() ? "Turn" : NULL);
            return;
        }
        talk_audio(&a);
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
    ui_keys(NULL, view.zoom == 4 ? "Whole" : "Zoom", about.once ? NULL : "Save");
}

static void draw_record(void)
{
    struct talk_audio a;
    char time[16];
    talk_audio(&a);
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
    finish();
    if (joining) {
        join_draw(now);
        return;
    }
    settle(now);
    if (chat) talk_chat(chat, &now_open);
    switch (page) {
    case LIST: draw_list(now); break;
    case FIND: draw_find(); break;
    case ASKING:
        ui_empty(UI_ICON_SEARCH, "Starting the group", to);
        ui_keys(NULL, NULL, NULL);
        break;
    case WAYS: draw_ways(); break;
    case GROUP_NAME: draw_group_name(); break;
    case CHAT: draw_chat(now); break;
    case WRITE: draw_write(now); break;
    case OPTIONS: chat_title(); ui_list_draw(&options, 1, option_row, NULL); ui_keys(NULL, "Choose", NULL); break;
    case SEND: chat_title(); ui_list_draw(&sends, 1, send_row, NULL); ui_keys(NULL, "Choose", NULL); break;
    case SHOOT: draw_camera(); break;
    case GIF: draw_gifs(now); break;
    case SURE: chat_title(); draw_sure(); break;
    case REACT: chat_title(); draw_react(now); break;
    case VOTE: chat_title(); draw_vote(); break;
    case VIEW: draw_view(now); break;
    case RECORD: chat_title(); draw_record(); break;
    case PLACE: chat_title(); draw_place(); break;
    case LINKED: chat_title(); ui_list_draw(&which, 2, link_row, NULL); ui_keys(NULL, "Open", NULL); break;
    case STARRED: draw_starred(now); break;
    case INFO: info_draw(now); break;
    default: choices_draw(now);
    }
    saved(now);
    if (noted(now)) ui_note(note);
}

static int64_t next(int64_t now)
{
    int64_t due = noted(now) ? note_until : keeping ? now + SAVING_MS : APP_IDLE;
    if (joining) return join_next(now);
    if (page == PLACE) return now + 1000;
    if (page == GIF) {
        int count;
        talk_gifs(&count);
        ui_editor_tick(&editor, now);
        return count || gif_seek ? now + GIF_MS : due;
    }
    if (page != WRITE && page != GROUP_NAME) return due;
    if (ui_editor_tick(&editor, now)) return now;
    int64_t letter = ui_editor_due(&editor);
    return letter && letter < due ? letter : due;
}

static void close(void)
{
    stop_writing();
    if (page == SHOOT) leave_camera();
    if (page == RECORD) talk_record_drop();
    if (page == VIEW) talk_show(&(struct talk_view){0});
    leave_chat();
    chat_close();
    keeping = false;
    page = LIST;
}

static void open(int64_t now)
{
    (void)now;
    page = LIST;
    list = (struct ui_list){0};
    chat = 0;
    note = NULL;
    fresh = true;
    direct = archived = joining = put_off = false;
}

// After open() if this Tool wasn't open yet. Back then returns to the other one.
static void show(const char *who)
{
    char clean[PHONE_NUMBER];
    close();
    joining = false;
    direct |= fresh;
    if (*who == '#' || *who == '=') enter(talk_by_key(who));
    else if (phone_dialable(who, clean)) write_to(who, TO_WRITE);
    else enter(talk_text_chat(who)); // Such as "INFO"
}

// With these, holding a key gives its digit, or the plus.
static bool typing(void)
{
    bool writes = page == WRITE || page == GROUP_NAME || page == GIF || page == INFO;
    return joining ? join_typing() : page == FIND || page == LIST || page == CHAT || (writes && ui_editor_holds(&editor));
}

bool messages_film(void)
{
    struct talk_audio a;
    talk_audio(&a);
    return page == VIEW && film() && a.message && !a.paused;
}

bool messages_sound(void)
{
    struct talk_audio a;
    struct talk_camera c;
    talk_audio(&a);
    talk_camera(&c);
    return a.recording || c.filming || (a.message && !a.paused && !(page == VIEW && about.type == TALK_GIF));
}

const struct app messages_app = {
    .name = N_("Messages"), .open = open, .close = close, .key = key, .draw = draw, .next = next, .typing = typing, .show = show
};
