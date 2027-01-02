// What Gallery and PDF do alike: say why a file can't be shown, and keep one that
// belongs to another tool, such as a mail's attachment.
#pragma once
#include "media.h"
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
