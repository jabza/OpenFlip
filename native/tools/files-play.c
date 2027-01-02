// Sounds and films. media/play.h lets them play, and this is what is on the screen and
// on the keys meanwhile.
#include "arrows.h"
#include "files-tool.h"
#include "lang.h"
#include "media/play.h"
#include "os.h"
#include "text.h"
#include "when.h"
#include <stdio.h>

enum { BARS_MS = 2500, JUMP_MS = 10000, AGAIN_MS = 3000, COVER_MOST = 160, LINE_H = 30, ROOM_H = UI_BOTTOM - LINE_H - UI_TOP };

static int64_t bars_until, asked;
static bool full;                         // A film on the whole screen

static void bars(int64_t now) { bars_until = now + BARS_MS; }
static bool over(const struct play_now *p, int64_t now) { return p->state != PLAY_ON || now < bars_until; }

static void fill_screen(bool all)
{
    full = all;
    play_fit(all ? UI_H : ROOM_H, all);
}

// What's left for the cover above the two names, the bar and the times
static int cover_side(void)
{
    int side = UI_BOTTOM - UI_TOP - 48 - 2 * ui_height(UI_SMALL) - ui_height(UI_BODY);
    return side > COVER_MOST ? COVER_MOST : side;
}

void files_play_open(const char *path, bool others, int64_t now)
{
    const struct play_now *p = play_now();
    // What plays already goes on.
    bool same = (p->state == PLAY_ON || p->state == PLAY_PAUSED) && !strcmp(p->path, path);
    fill_screen(false);
    if (!same) play_open(path, others, cover_side());
    asked = now;
}

const char *files_playing(void)
{
    const struct play_now *p = play_now();
    return p->state == PLAY_ON || p->state == PLAY_PAUSED ? p->path : NULL;
}

// Left first goes to the beginning.
static struct arrows arrows;
static void skip(int64_t now)
{
    int way = arrows_skip(&arrows, now);
    if (way > 0) play_next(1);
    else if (way && (play_position() > AGAIN_MS || !play_next(-1))) play_go(0);
}

// Only a sound of the phone's own goes on in the background.
void files_play_left(void)
{
    skip(INT64_MAX);
    const struct play_now *p = play_now();
    if (p->film || !files_playing() || !media_ours(p->path)) play_close();
}

static void toggle(const struct play_now *p) { play_pause(p->state == PLAY_ON); }

enum app_action files_play_key(enum handset_key key, int64_t now)
{
    const struct play_now *p = play_now();
    if (!os_again) skip(INT64_MAX);
    bars(now);
    if (full && (key == HS_BACK || key == HS_LEFT_SOFT)) fill_screen(false);
    else if (key == HS_LEFT_SOFT && p->film && p->state != PLAY_FAILED) fill_screen(true);
    else if (key == HS_BACK || key == HS_LEFT_SOFT) return APP_BACK;
    else if (key == HS_LEFT || key == HS_RIGHT) {
        bool others = p->count > 1 && (p->song || p->state == PLAY_FAILED);
        int64_t to = arrows_to(&arrows, key, others ? 0 : JUMP_MS, play_position(), p->length, now);
        if (to < 0) return os_again ? APP_IGNORED : APP_DRAW;
        play_go(to);
    } else if (key == HS_OK) toggle(p);
    else if (key >= HS_DIGIT_0 && key <= HS_DIGIT_9 && p->length) play_go(p->length * (key - HS_DIGIT_0) / 10);
    else if (key == HS_RIGHT_SOFT && !full && p->state != PLAY_FAILED) files_right_key(p->path);
    else if (!full) return APP_IGNORED;
    return APP_DRAW;
}

// --- Drawing ---

static void times(const struct play_now *p, char at[16], char length[16])
{
    when_length(at, 16, (int)(play_position() / 1000));
    *length = 0;
    if (p->length) when_length(length, 16, (int)(p->length / 1000));
}

static void draw_bar(const struct play_now *p, int x, int y, int w, int h)
{
    if (p->length) ui_bar(x, y, w, h, (int)(play_position() / 100), (int)(p->length / 100) + 1);
}

static void draw_sound(const struct play_now *p)
{
    int small = ui_height(UI_SMALL), body = ui_height(UI_BODY), w = UI_W - 2*UI_PAD, y = UI_BOTTOM - 6 - small;
    char at[16], length[16], title[24];
    snprintf(title, sizeof title, T("%d of %d"), p->place + 1, p->count);
    ui_title(p->song ? title : files_name(p->path));
    times(p, at, length);
    ui_text(UI_PAD, y, w / 2, UI_LEFT, UI_SMALL, UI_MUTED, at);
    ui_text(UI_PAD + w / 2, y, w - w / 2, UI_RIGHT, UI_SMALL, UI_MUTED, length);
    draw_bar(p, UI_PAD, y -= 16, w, 12);
    ui_text(UI_PAD, y -= small + 8, w, UI_CENTRE, UI_SMALL, UI_MUTED, p->silent ? T("No sound right now") : p->by);
    ui_text(UI_PAD, y -= body + 2, w, UI_CENTRE, UI_BOLD, UI_INK, p->title);
    int room = y - UI_TOP, side = cover_side();
    if (p->w && p->h <= room) ui_image((UI_W - p->w) / 2, UI_TOP + (room - p->h) / 2, p->w, p->h, p->pixels);
    else {
        ui_fill((UI_W - side) / 2, UI_TOP + (room - side) / 2, side, side, UI_FIELD);
        ui_icon((UI_W - 36) / 2, UI_TOP + (room - 36) / 2, UI_L, UI_ICON_MUSIC, UI_MUTED);
    }
}

static void draw_full(const struct play_now *p, int64_t now)
{
    char at[16], length[16], text[40];
    ui_full(p->w, p->h, p->pixels, false);
    if (!over(p, now)) return;
    times(p, at, length);
    snprintf(text, sizeof text, *length ? "%s / %s" : "%s", at, length);
    ui_over(text, p->state == PLAY_PAUSED, (int)(play_position() / 100), (int)(p->length / 100), p->wide);
}

static void draw_film(const struct play_now *p)
{
    char at[16], length[16];
    ui_title(files_name(p->path));
    // Just after the whole screen it still has that size.
    if (p->w && p->h <= ROOM_H) ui_image((UI_W - p->w) / 2, UI_TOP + (ROOM_H - p->h) / 2, p->w, p->h, p->pixels);
    int y = UI_BOTTOM - LINE_H, small = ui_height(UI_SMALL), text = y + (LINE_H - small) / 2;
    times(p, at, length);
    ui_fill(0, y, UI_W, LINE_H, UI_BG);
    int left = UI_PAD + ui_width(UI_SMALL, *length ? length : at) + 8;
    ui_text(UI_PAD, text, UI_W - 2*UI_PAD, UI_LEFT, UI_SMALL, UI_MUTED, at);
    ui_text(UI_PAD, text, UI_W - 2*UI_PAD, UI_RIGHT, UI_SMALL, UI_MUTED, length);
    draw_bar(p, left, y + (LINE_H - 12) / 2, UI_W - 2*left, 12);
}

void files_play_draw(int64_t now)
{
    const struct play_now *p = play_now();
    bool failed = p->state == PLAY_FAILED;
    media_show(NULL);
    if (full) {
        draw_full(p, now);
        return;
    }
    if (failed || p->state == PLAY_OPENING || p->state == PLAY_NOTHING) {
        ui_title(files_name(p->path));
        if (failed) files_problem(p->trouble, false);
        else if (now >= asked + FILES_PATIENCE) ui_empty(UI_ICON_MUSIC, "Opening", NULL);
    } else if (p->film) draw_film(p);
    else draw_sound(p);
    ui_keys(p->film && !failed ? "Enlarge" : "Back", failed || p->state == PLAY_OPENING ? NULL : p->state == PLAY_ON ? "Pause" : "Play",
            failed ? NULL : files_right(p->path));
    files_note(now);
}

int64_t files_play_next(int64_t now)
{
    const struct play_now *p = play_now();
    int64_t due = files_note_next(now);
    skip(now);
    if (arrows.skips && arrows.skips < due) due = arrows.skips;
    // A name can say what it likes.
    if (p->state == PLAY_FAILED && p->trouble == MEDIA_SHOWN) {
        files_to_page(p->path, now);
        return now;
    }
    // A film that's over is at its beginning again, on its page.
    if (p->film && p->state == PLAY_OVER) {
        fill_screen(false);
        play_pause(true);
        play_go(0);
        return now;
    }
    if (full && p->state == PLAY_FAILED) {
        fill_screen(false);
        return now;
    }
    if (full && now < bars_until && bars_until < due) due = bars_until;
    if (p->state == PLAY_OPENING && now < asked + FILES_PATIENCE && asked + FILES_PATIENCE < due) due = asked + FILES_PATIENCE;
    if (p->state == PLAY_ON && (!full || over(p, now))) {
        int64_t second = now + 1000 - play_position() % 1000;
        if (second < due) due = second;
    }
    return due;
}
