// The parts of Files. files.c holds them together, files-list.c has the files side by
// side, files-page.c shows a document or what is in an archive, files-picture.c a
// picture, and files-play.c plays sounds and films.
#pragma once
#include "app.h"
#include "media.h"
#include "ui.h"

enum { FILES_PATIENCE = 400 };            // ms before a screen says that it's still at work

// --- The list, newest first ---

// Pictures and films that follow each other lie three in a row, and everything else has a row
// with its name. What is chosen stays so while the list behind it changes.
struct files_list {
    enum media_kind kind;
    char chosen[MEDIA_PATH];
    int at, first, column;                // First is in the top row. Column is where Up and Down go on
    int64_t since;
    bool fixed;                           // Only this kind will do
    bool choosing;                        // Which kind to show
    struct ui_list kinds;
};
enum files_done { FILES_NOTHING, FILES_MOVED, FILES_TAKEN, FILES_LEFT };
void files_list_start(struct files_list *l, enum media_kind kind, int64_t now);
int files_list_follow(struct files_list *l); // How many there are. Before a key and before drawing
enum files_done files_list_key(struct files_list *l, enum handset_key key, int64_t now);
void files_list_draw(struct files_list *l, int64_t now, const char *centre, const char *right);
int64_t files_list_next(const struct files_list *l, int64_t now);
// To the next picture that way, past all others. 0 stays if this is one.
bool files_list_picture(struct files_list *l, int way);
void files_list_place(const struct files_list *l, int *number, int *of); // Among the pictures

// --- One file ---

// With `among` there are neighbours, otherwise the picture is alone.
void files_picture_open(const char *path, struct files_list *among, int64_t now);
enum app_action files_picture_key(enum handset_key key, int64_t now);
void files_picture_draw(int64_t now);
int64_t files_picture_next(int64_t now);

// With `others` the sounds of its folder follow.
void files_play_open(const char *path, bool others, int64_t now);
enum app_action files_play_key(enum handset_key key, int64_t now);
void files_play_draw(int64_t now);
int64_t files_play_next(int64_t now);
void files_play_left(void);               // Its page closes. A film ends then
const char *files_playing(void);          // Or NULL

void files_page_start(void);              // Nothing is open yet
void files_page_open(const char *path, int64_t now);
void files_page_turn(int page);             // From 0, before it's drawn
enum app_action files_page_key(enum handset_key key, int64_t now); // Back closes what is open last
void files_page_draw(int64_t now);
int64_t files_page_next(int64_t now);
bool files_page_typing(void);
void files_page_end(void);

// From a page to the picture that it turned out to be, or that came out of its
// archive, and from a picture to the document that it is. `under` says whether the
// archive is still open below it.
void files_to_picture(const char *path, bool under, int64_t now);
void files_to_player(const char *path, bool under, int64_t now);
void files_to_page(const char *path, int64_t now);
bool files_opens(const char *path, int64_t now); // One out of an archive, unless it's another page

// --- What they share ---

const char *files_name(const char *path);
static inline int files_within(int at, int end) { return at > end ? end : at < 0 ? 0 : at; }
// A row for a file: its name, and below that its ending and what else there is to say.
// Names are long, and a row that ends in dots would hide the ending.
struct ui_row files_row(const char *name, const char *more);
void files_problem(enum media_state state, bool picture); // Why it can't be shown
// For the right softkey: Options if the file is the phone's own, Save if it belongs to
// another tool, or NULL while that goes on.
const char *files_right(const char *path);
bool files_right_key(const char *path);
bool files_noting(int64_t now);           // Whether the note below is there
void files_note(int64_t now);             // How saving went, for a moment. After the softkeys
int64_t files_note_next(int64_t now);
void files_note_end(void);
