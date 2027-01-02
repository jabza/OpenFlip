#include "viewer.h"
#include "lang.h"
#include "platform.h"
#include "text.h"
#include "when.h"
#include <stdio.h>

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
    bool picture = kind == MEDIA_PICTURE;
    enum ui_icon icon = picture ? UI_ICON_GALLERY : UI_ICON_FILES;
    switch (state) {
    case MEDIA_LARGE: ui_empty(icon, "Too large for the phone", NULL); break;
    case MEDIA_MISSING: ui_empty(icon, "The file is gone", NULL); break;
    case MEDIA_UNKNOWN: ui_empty(icon, picture ? "Can't show this picture" : "Can't open this file", T("The phone doesn't know this kind of file.")); break;
    case MEDIA_UNAVAILABLE: ui_empty(icon, picture ? "Pictures unavailable" : "Files unavailable", T("Restart the phone and try again.")); break;
    default: ui_empty(icon, picture ? "Can't show this picture" : "Can't open this file", T("It's damaged or locked.")); break;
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

// --- By name ---

static int64_t today;

void viewer_list_start(struct viewer_list *l, enum media_kind kind, int64_t now)
{
    *l = (struct viewer_list){ .kind = kind, .since = now };
}

void viewer_list_follow(struct viewer_list *l)
{
    if (media_listed() != l->kind) media_list(l->kind);
    int count = l->list.count = media_count();
    if (!count) return;
    if (*l->chosen && (l->list.selected >= count || strcmp(media_file(l->list.selected)->path, l->chosen)))
        for (int i = 0; i < count; ++i) if (!strcmp(media_file(i)->path, l->chosen)) { l->list.selected = i; break; }
    if (l->list.selected >= count) l->list.selected = count - 1;
    COPY(l->chosen, media_file(l->list.selected)->path);
}

static const char *name_of(int i) { return media_file(i)->name; }

bool viewer_list_key(struct viewer_list *l, enum handset_key key)
{
    if (!ui_list_key(&l->list, key) && !ui_list_jump(&l->list, key, name_of)) return false;
    COPY(l->chosen, media_file(l->list.selected)->path);
    return true;
}

static void row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    static char detail[48];
    char when[24];
    const struct media_file *f = media_file(i);
    bool large = f->size >= 1000000;
    when_short(when, sizeof when, f->when, today);
    snprintf(detail, sizeof detail, "%s%s%d %s", when, *when ? ", " : "",
             (int)((f->size + (large ? 500000 : 999)) / (large ? 1000000 : 1000)), large ? "MB" : "KB");
    out->text = f->name;
    out->detail = detail;
}

void viewer_list_draw(struct viewer_list *l, int64_t now)
{
    today = wall_clock(now);
    if (l->list.count) ui_list_draw(&l->list, 2, row, NULL);
    else if (!media_listing()) ui_empty(UI_ICON_FILES, "No files", NULL);
    else if (now >= l->since + VIEWER_PATIENCE) ui_empty(UI_ICON_FILES, "Searching", NULL);
}

int64_t viewer_list_next(const struct viewer_list *l, int64_t now)
{
    return !l->list.count && media_listing() && now < l->since + VIEWER_PATIENCE ? l->since + VIEWER_PATIENCE : APP_IDLE;
}
