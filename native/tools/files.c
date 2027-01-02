// Files: everything on the phone and the memory card, newest first, and what is in it.
// Other tools show one of theirs with it, or borrow its list to choose one.
#include "files-tool.h"
#include "lang.h"
#include "media/play.h"
#include "text.h"
#include <stdio.h>
#include <stdlib.h>

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
enum { NOTE_MS = 2500 };

static struct files_list list;
static enum { LIST, PICTURE, PAGE, PLAYER, OPTIONS, REMOVE } page, before; // Before the options is where they lead back to
static bool single;                       // Another tool's. Back from it is back there
static bool under;                        // An archive is open below the picture or the player
static char target[MEDIA_PATH];           // What the options are for
static struct ui_list options;
static const char *const offers[] = { N_("Send by mail"), N_("Delete") };

// --- One file ---

static void open_file(const char *path, bool archive, int64_t now)
{
    enum media_kind kind = media_kind(path, NULL);
    if (kind == MEDIA_PICTURE) files_to_picture(path, archive, now);
    else if (kind == MEDIA_FILM || kind == MEDIA_SOUND) files_to_player(path, archive, now);
    else files_to_page(path, now);
}

bool files_opens(const char *path, int64_t now)
{
    enum media_kind kind = media_kind(path, NULL);
    if (kind == MEDIA_NONE || kind >= MEDIA_DOCUMENT) return false;
    open_file(path, true, now);
    return true;
}

void files_to_picture(const char *path, bool archive, int64_t now)
{
    page = PICTURE;
    under = archive;
    files_picture_open(path, !single && !under ? &list : NULL, now);
}

void files_to_page(const char *path, int64_t now)
{
    char own[MEDIA_PATH];                 // It may be the one that is being closed
    COPY(own, path);
    page = PAGE;
    files_page_open(own, now);
}

void files_to_player(const char *path, bool archive, int64_t now)
{
    char own[MEDIA_PATH];
    COPY(own, path);
    under = archive || (under && page == PICTURE);
    page = PLAYER;
    files_play_open(own, !single && !under, now);
}

static enum app_action left(void)
{
    if (page == PLAYER) {
        if (!single && !under && *play_now()->path) COPY(list.chosen, play_now()->path);
        files_play_left();
    }
    if (page != PAGE && under) page = PAGE;
    else if (single) return APP_BACK;
    else page = LIST;
    return APP_DRAW;
}

// --- What can be done with it ---

static void ask(const char *path)
{
    COPY(target, path);
    if (play_now()->film) play_pause(true);
    before = page;
    page = OPTIONS;
    options = (struct ui_list){ .count = COUNT(offers) };
}

static enum app_action options_key(enum handset_key k)
{
    char arg[MEDIA_PATH + 8];
    if (ui_list_key(&options, k)) return APP_DRAW;
    if (k != HS_OK && k != HS_RIGHT) {
        if (k != HS_BACK && k != HS_LEFT && k != HS_LEFT_SOFT) return APP_IGNORED;
        page = before;
    } else if (options.selected) page = REMOVE;
    else {
        snprintf(arg, sizeof arg, "attach:%s", target);
        app_show("mail", arg);
        page = before;
    }
    return APP_DRAW;
}

static enum app_action remove_key(enum handset_key k, int64_t now)
{
    if (k == HS_BACK || k == HS_LEFT_SOFT) page = before;
    else if (k != HS_OK) return APP_IGNORED;
    else {
        if (files_playing() && !strcmp(files_playing(), target)) play_close();
        media_delete(target);
        if (single) return APP_BACK;
        // The next one takes its place, and in the list of pictures also on the screen.
        *list.chosen = 0;
        bool next = before == PICTURE && files_list_picture(&list, 0);
        page = LIST;
        if (next) files_to_picture(list.chosen, false, now);
    }
    return APP_DRAW;
}

// --- Keeping what belongs to another tool ---

static char saved[MEDIA_PATH];
static int64_t told;                      // When the result was first on the screen

static enum media_kept state(const char *path) { return *saved && !strcmp(saved, path) ? media_kept() : MEDIA_IDLE; }

const char *files_right(const char *path)
{
    enum media_kept s = state(path);
    return media_ours(path) ? "Options" : s == MEDIA_KEEPING || s == MEDIA_KEPT ? NULL : "Save";
}

bool files_right_key(const char *path)
{
    if (media_ours(path)) {
        ask(path);
        return true;
    }
    if (!files_right(path) || !media_keep(path)) return false;
    COPY(saved, path);
    told = 0;
    return true;
}

bool files_noting(int64_t now) { return *saved && (!told || now < told + NOTE_MS); }

void files_note(int64_t now)
{
    static const char *const notes[] = {
        [MEDIA_IDLE] = NULL, [MEDIA_KEEPING] = N_("Saving"), [MEDIA_KEPT] = N_("Saved on the phone"),
        [MEDIA_NO_ROOM] = N_("No room on the phone"), [MEDIA_NOT_KEPT] = N_("Couldn't save it")
    };
    if (!*saved) return;
    enum media_kept s = media_kept();
    if (!told && s != MEDIA_KEEPING) told = now;
    if (files_noting(now) && notes[s]) ui_note(notes[s]);
}

int64_t files_note_next(int64_t now) { return *saved && told && files_noting(now) ? told + NOTE_MS : APP_IDLE; }

void files_problem(enum media_state state, bool picture)
{
    enum ui_icon icon = picture ? UI_ICON_GALLERY : UI_ICON_FILES;
    switch (state) {
    case MEDIA_LARGE: ui_empty(icon, "Too large for the phone", NULL); break;
    case MEDIA_MISSING: ui_empty(icon, "The file is gone", NULL); break;
    case MEDIA_UNKNOWN: ui_empty(icon, "Can't open this file", T("The phone doesn't know this kind of file.")); break;
    case MEDIA_UNAVAILABLE: ui_empty(icon, "Files unavailable", T("Restart the phone and try again.")); break;
    default: ui_empty(icon, picture ? "Can't show this picture" : "Can't open this file", T("It's damaged or locked.")); break;
    }
}

// --- The tool ---

static int64_t opened;

static void open(int64_t now)
{
    page = LIST;
    single = under = false;
    opened = now;
    files_list_start(&list, MEDIA_ALL, now);
    files_page_start();
    if (play_now()->state == PLAY_ON) files_to_player(files_playing(), false, now);
}

// A path, and after a line end the page to start with
static void show(const char *what)
{
    char path[MEDIA_PATH];
    size_t n = strcspn(what, "\n");
    text_copy(path, n + 1 < sizeof path ? n + 1 : sizeof path, what);
    single = true;
    open_file(path, false, opened);
    if (what[n]) files_page_turn(atoi(what + n + 1));
}

static void close(void)
{
    *saved = 0;
    files_play_left();
    files_page_end();
    media_untake();
    media_close();
    media_list(MEDIA_NONE);
}

static enum app_action key(enum handset_key k, int64_t now)
{
    enum app_action done;
    switch (page) {
    case PICTURE: done = files_picture_key(k, now); return done == APP_BACK ? left() : done;
    case PAGE: done = files_page_key(k, now); return done == APP_BACK ? left() : done;
    case PLAYER: done = files_play_key(k, now); return done == APP_BACK ? left() : done;
    case OPTIONS: return options_key(k);
    case REMOVE: return remove_key(k, now);
    case LIST: break;
    }
    if (k == HS_RIGHT_SOFT && !list.choosing && files_list_follow(&list)) {
        ask(list.chosen);
        return APP_DRAW;
    }
    switch (files_list_key(&list, k, now)) {
    case FILES_LEFT: return APP_BACK;
    case FILES_NOTHING: return APP_IGNORED;
    case FILES_TAKEN: open_file(list.chosen, false, now); break;
    case FILES_MOVED: break;
    }
    return APP_DRAW;
}

static void option_row(int i, struct ui_row *out, void *ctx) { (void)ctx; out->text = T(offers[i]); }

static void draw(int64_t now)
{
    switch (page) {
    case LIST: files_list_draw(&list, now, "Open", "Options"); break;
    case PICTURE: files_picture_draw(now); break;
    case PAGE: files_page_draw(now); break;
    case PLAYER: files_play_draw(now); break;
    case OPTIONS:
        ui_title(files_name(target));
        ui_list_draw(&options, 1, option_row, NULL);
        ui_keys("Back", "Choose", NULL);
        break;
    case REMOVE:
        ui_confirm(UI_ICON_DELETE, "Delete this file?", files_name(target));
        ui_keys("Back", "Delete", NULL);
    }
}

static int64_t next(int64_t now)
{
    switch (page) {
    case LIST: return files_list_next(&list, now);
    case PICTURE: return files_picture_next(now);
    case PAGE: return files_page_next(now);
    case PLAYER: return files_play_next(now);
    case OPTIONS: case REMOVE: break;
    }
    return APP_IDLE;
}

static bool typing(void) { return page == PAGE && files_page_typing(); }

const struct app files_app = {
    .name = N_("Files"), .open = open, .close = close, .key = key, .draw = draw, .next = next, .typing = typing, .show = show
};

// --- Choosing one for another tool ---

static struct files_list borrowed;
static void (*picked)(const char *path);

static void pick_open(int64_t now) { files_list_start(&borrowed, borrowed.kind, now); }
static void pick_close(void) { media_close(); media_list(MEDIA_NONE); }

static enum app_action pick_key(enum handset_key k, int64_t now)
{
    switch (files_list_key(&borrowed, k, now)) {
    case FILES_MOVED: return APP_DRAW;
    case FILES_NOTHING: return APP_IGNORED;
    case FILES_TAKEN: picked(borrowed.chosen); break;
    case FILES_LEFT: break;
    }
    return APP_BACK;
}

static void pick_draw(int64_t now) { files_list_draw(&borrowed, now, "Choose", NULL); }
static int64_t pick_next(int64_t now) { return files_list_next(&borrowed, now); }

// An app of its own, since Files itself may be open further down.
static const struct app pick_app = {
    .name = N_("Choose"), .open = pick_open, .close = pick_close, .key = pick_key, .draw = pick_draw, .next = pick_next
};

static void pick(enum media_kind kind, void (*then)(const char *path))
{
    borrowed = (struct files_list){ .kind = kind, .fixed = kind != MEDIA_ALL };
    picked = then;
    app_go(&pick_app);
}

void media_pick(void (*then)(const char *path)) { pick(MEDIA_PICTURE, then); }
void media_pick_file(void (*then)(const char *path)) { pick(MEDIA_ALL, then); }
