// What Gallery and Files do alike: say why a file can't be shown, and keep one that
// belongs to another tool, such as a mail's attachment.
#pragma once
#include "app.h"
#include "media.h"
#include "ui.h"
#include <stddef.h>

enum { VIEWER_PATIENCE = 400 };           // ms before a screen says that it's still at work

const char *viewer_name(const char *path);
static inline int viewer_within(int at, int end) { return at > end ? end : at < 0 ? 0 : at; }
void viewer_problem(enum media_state state, enum media_kind kind);
// Save, or NULL if the file is the phone's own by now.
const char *viewer_save_label(const char *path);
bool viewer_save(const char *path);
bool viewer_noting(int64_t now);          // Whether the note below is there
void viewer_note(int64_t now);            // How saving went, for a moment. After the softkeys
int64_t viewer_next(int64_t now);
void viewer_forget(void);

// Files by name, of one kind or all, newest first. What is chosen stays so while
// the list behind it changes.
struct viewer_list {
    struct ui_list list;
    enum media_kind kind;
    char chosen[MEDIA_PATH];
    int64_t since;
};
void viewer_list_start(struct viewer_list *l, enum media_kind kind, int64_t now);
void viewer_list_follow(struct viewer_list *l); // Before a key and before drawing
bool viewer_list_key(struct viewer_list *l, enum handset_key key);
void viewer_list_draw(struct viewer_list *l, int64_t now);
int64_t viewer_list_next(const struct viewer_list *l, int64_t now);
