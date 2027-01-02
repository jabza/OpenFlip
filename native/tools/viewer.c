#include "viewer.h"
#include "app.h"
#include "lang.h"
#include "text.h"
#include "ui.h"

enum { NOTE_MS = 2500 };
static char saved[MEDIA_PATH];
static int64_t told;                      // When the result was first on the screen

const char *viewer_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

void viewer_problem(enum media_state state, enum media_kind kind)
{
    bool pdf = kind == MEDIA_PDF;
    enum ui_icon icon = pdf ? UI_ICON_TEXT : UI_ICON_GALLERY;
    switch (state) {
    case MEDIA_LARGE: ui_empty(icon, "Too large for the phone", NULL); break;
    case MEDIA_MISSING: ui_empty(icon, "The file is gone", NULL); break;
    case MEDIA_UNAVAILABLE: ui_empty(icon, pdf ? "PDF unavailable" : "Pictures unavailable", T("Restart the phone and try again.")); break;
    default: ui_empty(icon, pdf ? "Can't show this page" : "Can't show this picture", T("It's damaged or of a kind that the phone doesn't know.")); break;
    }
}

static enum media_kept state(const char *path) { return *saved && !strcmp(saved, path) ? media_kept() : MEDIA_IDLE; }

const char *viewer_save_label(const char *path)
{
    enum media_kept s = state(path);
    return media_ours(path) || s == MEDIA_KEEPING || s == MEDIA_KEPT ? NULL : N_("Save");
}

bool viewer_save(const char *path)
{
    if (!viewer_save_label(path) || !media_keep(path)) return false;
    COPY(saved, path);
    told = 0;
    return true;
}

bool viewer_noting(int64_t now) { return *saved && (!told || now < told + NOTE_MS); }

void viewer_note(int64_t now)
{
    static const char *const notes[] = {
        [MEDIA_IDLE] = NULL, [MEDIA_KEEPING] = N_("Saving"), [MEDIA_KEPT] = N_("Saved on the phone"),
        [MEDIA_NO_ROOM] = N_("No room on the phone"), [MEDIA_NOT_KEPT] = N_("Couldn't save it")
    };
    if (!*saved) return;
    enum media_kept s = media_kept();
    if (!told && s != MEDIA_KEEPING) told = now;
    if (viewer_noting(now) && notes[s]) ui_note(notes[s]);
}

int64_t viewer_next(int64_t now) { return *saved && told && viewer_noting(now) ? told + NOTE_MS : APP_IDLE; }

void viewer_forget(void) { *saved = 0; }
