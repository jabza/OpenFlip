// Notes, and lists to tick off. A line that begins with "- " is an open item
// and one with "x " is done, so the text stays plain.
#include "app.h"
#include "lang.h"
#include "os.h"
#include "pack.h"
#include "platform.h"
#include "ui.h"
#include "when.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum { NOTES = 50, LONGEST = 2000, NOTE_MS = 3000 };
// All notes are in one file. An index beside a file for each could disagree
// with them after a power cut, and nothing here is large: the whole file is
// written in one go, as often as the owner leaves a note. It stays below 64 KB,
// so there is room for 30 of the longest. The editor stops before it's full.
enum { NOTE = 'N', FULL = 60000, LITTLE = 100 };

static uint8_t file[PACK_FILE]; // As it is saved, with the newest note first
static int used;
static struct note { int64_t when; int at, size; const char *text; } notes[NOTES];
static int count;
static bool unsaved;            // The file here is ahead of the saved one.

static enum { LIST, READ, EDIT, DELETE } page;
static struct ui_list list;
static int current;             // The note that is open, or -1 for a new one
static struct open { int64_t when; char text[LONGEST + 1]; } open_note; // Saved as it is
enum { BEFORE = offsetof(struct open, text) };
static char *const text = open_note.text;
static int line, top;           // Selected line as an offset, first row on the screen
static struct ui_editor editor;
static const char *note;
static int64_t note_until;

static void say(const char *what, int64_t now)
{
    note = what;
    note_until = now + NOTE_MS;
}

// --- the file ---
static void find_notes(void)
{
    struct pack r;
    count = 0;
    for (int at = 0, next = 0; count < NOTES && pack_next(file, used, &next, &r); at = next) {
        struct note *n = &notes[count++];
        *n = (struct note){ .at = at, .size = next - at, .text = (const char *)r.body + BEFORE };
        memcpy(&n->when, r.body, sizeof n->when);
    }
    list.count = count;
    if (list.selected >= count) list.selected = count ? count - 1 : 0;
}

static void load(void)
{
    int size = store_load("notes", file, sizeof file), at = 0;
    struct pack r;
    used = 0;
    // Close the gaps that damaged ones leave.
    while (pack_next(file, size, &at, &r))
        if (r.kind == NOTE && r.size > BEFORE && r.size <= BEFORE + LONGEST + 1 && !r.body[r.size-1])
            used = pack_put(file, used, NOTE, r.body, r.size);
    find_notes();
}

// Empty lines and an item without a text don't stay at the end.
static void trim(void)
{
    size_t n = strlen(text);
    while (n && (strchr(" \n", text[n-1]) || (text[n-1] == '-' && (n == 1 || text[n-2] == '\n')))) --n;
    text[n] = 0;
}

// Puts the open note back as the newest. An empty one disappears. False if it
// couldn't be written. It is still here then, and the next time tries again.
static bool keep(int64_t now)
{
    trim();
    if (strcmp(text, current < 0 ? "" : notes[current].text)) {
        if (current >= 0) {
            const struct note *n = &notes[current];
            used -= n->size;
            memmove(file + n->at, file + n->at + n->size, (size_t)(used - n->at));
        }
        current = -1;
        if (*text) {
            int size = BEFORE + (int)strlen(text) + 1;
            open_note.when = wall_clock(now);
            memmove(file + PACK_HEAD + size, file, (size_t)used);
            used += pack_put(file, 0, NOTE, &open_note, size);
            current = 0;
        }
        find_notes();
        unsaved = true;
    }
    if (unsaved) unsaved = !store_save("notes", file, used);
    return !unsaved;
}

// --- lines and rows ---
enum { INDENT = 26, ROW_W = UI_W - 2*UI_PAD - 6, ROW_BYTES = 160 };

static bool is_item(const char *l) { return (*l == '-' || *l == 'x') && l[1] == ' '; }
static int next_line(int at) { return at + (int)strcspn(text + at, "\n") + 1; }

// The first item that is still open, else the first one, or -1 without any.
static int first_item(void)
{
    int first = -1;
    for (int at = 0, end = (int)strlen(text); at < end; at = next_line(at)) {
        if (!is_item(text + at)) continue;
        if (text[at] == '-') return at;
        if (first < 0) first = at;
    }
    return first;
}

// Bytes that fit on one row, with the space or line break at its end. It breaks
// as LVGL does, so that the rows are those of the editor.
static int fit(const char *from, enum ui_font font, int width)
{
    int i = 0, word = 0;
    for (int n, x = 0; from[i]; i += n) {
        if (from[i] == '\n') return i + 1;
        char letter[5] = {0};
        for (n = 1; n < 4 && (from[i+n] & 0xC0) == 0x80; ++n) {}
        memcpy(letter, from + i, (size_t)n);
        x += ui_width(font, letter);
        if (x > width || i + n >= ROW_BYTES) return word ? word : i ? i : n;
        if (strchr(" ,.;:-_)]}", from[i])) word = i + 1;
    }
    return i;
}

// The first line is one if it's short enough for a row.
static bool has_title(void) { return fit(text, UI_BOLD, ROW_W) >= (int)strcspn(text, "\n"); }

// A row of the page. A line that is too long for one takes several.
struct row { int line, from, to; enum ui_font font; };
static bool next_row(struct row *r)    // Starts with {0}
{
    bool begins = !r->to || text[r->to - 1] == '\n';
    r->from = r->to;
    if (!text[r->from]) return false;
    if (begins) r->line = r->from;
    bool item = is_item(text + r->line);
    if (begins && item) r->from += 2;
    r->font = r->line || item || !has_title() ? UI_BODY : UI_BOLD;
    r->to = r->from + fit(text + r->from, r->font, ROW_W - (item ? INDENT : 0));
    return true;
}

// --- reading ---
// A plain note scrolls. In one with items the selection goes from line to line:
// OK ticks an item and edits anything else. "Edit note" comes after the last,
// so a list without a title can be changed too.
static int row_height(void) { return ui_height(UI_BODY) + 4; }
static int rows_shown(void) { return (UI_BOTTOM - UI_TOP - 12) / row_height(); }

// The rows of the selected line, and of the whole page.
static struct span { int from, to, all; } selected_rows(void)
{
    struct span s = { .from = -1 };
    for (struct row r = {0}; next_row(&r); ++s.all)
        if (line < 0 || r.line == line) {
            if (s.from < 0) s.from = s.all;
            s.to = s.all + 1;
        }
    if (line < 0) return s;
    s.all += 2;
    if (!text[line]) s.from = s.all - 1, s.to = s.all;
    return s;
}

static void clamp_top(int all)
{
    int last = all - rows_shown();
    if (top > last) top = last;
    if (top < 0) top = 0;
}

static void show_line(void)
{
    struct span s = selected_rows();
    // With a row more on either side, so that one sees where it goes on.
    if (top < s.to + 1 - rows_shown()) top = s.to + 1 - rows_shown();
    if (top > s.from - 1) top = s.from - 1;
    clamp_top(s.all);
}

// The next line with something in it. The end stands for "Edit note".
static int step_line(int way)
{
    int end = (int)strlen(text), first = -1, before = -1, after = -1;
    for (int at = 0; at < end; at = next_line(at)) {
        if (text[at] == '\n') continue;
        if (first < 0) first = at;
        if (at < line) before = at;
        if (at > line && after < 0) after = at;
    }
    if (way < 0) return before < 0 ? end : before;
    return line == end ? first : after < 0 ? end : after;
}

static bool move(int way)
{
    struct span s = selected_rows();
    // All of a line that is longer than the screen comes before the next one.
    if (way > 0 ? s.to > top + rows_shown() : s.from < top) {
        top += way * rows_shown() / 2;
        clamp_top(s.all);
    } else if (line < 0) return false;
    else {
        line = step_line(way);
        show_line();
    }
    return true;
}

static void read_note(void)
{
    page = READ;
    line = first_item();
    top = 0;
    if (line >= 0) show_line();
}

static void copy_line(char *out, int size, const char *from, int n)
{
    while (n && strchr(" \n", from[n-1])) --n;
    if (n >= size) for (n = size - 1; n && (from[n] & 0xC0) == 0x80; --n) {}
    memcpy(out, from, (size_t)n);
    out[n] = 0;
}

static void draw_row(const struct row *r, int y)
{
    char out[ROW_BYTES + 1];
    const char *l = text + r->line;
    bool item = is_item(l), done = item && *l == 'x', on = r->line == line;
    int x = UI_PAD + (item ? INDENT : 0);
    enum ui_tone ink = on ? UI_ON_SELECT : done ? UI_MUTED : UI_INK;
    bool gap = text[r->from] == ' ' && r->from > r->line; // A space that didn't fit before
    copy_line(out, sizeof out, text + r->from + gap, r->to - r->from - gap);
    ui_text(x, y, UI_W - UI_PAD - x, UI_LEFT, r->font, ink, out);
    if (!item || r->from != r->line + 2) return;
    int size = 16, by = y + (ui_height(UI_BODY) - size)/2;
    if (done) ui_icon(UI_PAD + 1, by + 1, UI_S, UI_ICON_CHECK, ink);
    else ui_box(UI_PAD, by, size, size, ink);
}

static void draw_note(void)
{
    int h = row_height(), shown = rows_shown(), y = UI_TOP + 6, i = 0;
    struct span s = selected_rows();
    if (line >= 0) {
        int from = s.from > top ? s.from : top, to = s.to < top + shown ? s.to : top + shown;
        if (to > from) ui_select(4, y + (from - top)*h - 2, UI_W - 12, (to - from)*h);
    }
    for (struct row r = {0}; i < top + shown && next_row(&r); ++i)
        if (i >= top) draw_row(&r, y + (i - top)*h);
    if (line >= 0 && s.all <= top + shown)
        ui_text(UI_PAD, y + (s.all - 1 - top)*h, ROW_W, UI_LEFT, UI_BODY, text[line] ? UI_MUTED : UI_ON_SELECT, T("Edit note"));
    if (s.all > shown) {
        int room = UI_BOTTOM - UI_TOP, size = room * shown / s.all;
        ui_fill(UI_W - 4, UI_TOP, 1, room, UI_LINE);
        ui_fill(UI_W - 5, UI_TOP + (room - size) * top / (s.all - shown), 3, size, UI_ACCENT);
    }
    bool item = line >= 0 && is_item(text + line);
    ui_keys(line < 0 ? "Back" : item ? "Edit" : NULL, !item ? "Edit" : text[line] == 'x' ? "Untick" : "Tick", "Delete");
}

// --- editing ---
enum { EDIT_WIDTH = UI_W - 32, ABOVE = 12 }; // As in the kit's field, and more rows than it shows

// Where the row begins that holds the cursor, or one that is some rows above.
static int cursor_row(int above)
{
    int from[ABOVE + 1], row = 0;
    for (int at = 0;; ++row) {
        int n = fit(text + at, UI_BODY, EDIT_WIDTH);
        from[row % (ABOVE + 1)] = at;
        at += n;
        if (editor.cursor < at || !n || (!text[at] && text[at-1] != '\n')) break;
    }
    return from[(row < above ? 0 : row - above) % (ABOVE + 1)];
}

// The kit's editor moves along the text. Up and Down are made here. Beyond the
// first and the last row they go to the ends of the text.
static void move_cursor(int way)
{
    int row = cursor_row(0), column = editor.cursor - row, end = (int)strlen(text);
    int to = way < 0 ? cursor_row(1) : row + fit(text + row, UI_BODY, EDIT_WIDTH);
    bool open_end = !end || text[end-1] != '\n';
    if (way < 0 ? to == row : to == end && open_end) {
        editor.cursor = way < 0 ? 0 : end;
        return;
    }
    // The place behind a row's last letter is already on the next one.
    int n = fit(text + to, UI_BODY, EDIT_WIDTH), last = to + n == end && (open_end || !n) ? n : n - 1;
    if (column > last) column = last;
    while (column && (text[to + column] & 0xC0) == 0x80) --column;
    editor.cursor = to + column;
}

// A new line after an item begins the next item.
static void continue_list(int length)
{
    int at = editor.cursor, begin = at - 1;
    if ((int)strlen(text) <= length || at < 1 || text[at-1] != '\n') return;
    while (begin && text[begin-1] != '\n') --begin;
    if (!is_item(text + begin) || (int)strlen(text) + 2 >= editor.size) return;
    memmove(text + at + 2, text + at, strlen(text + at) + 1);
    memcpy(text + at, "- ", 2);
    editor.cursor += 2;
}

static void edit(int cursor)
{
    int room = FULL - used - PACK_HEAD - BEFORE - 1;
    if (current >= 0) room += notes[current].size;
    ui_editor_open(&editor, text, (room < LONGEST ? room : LONGEST) + 1);
    editor.multiline = true;
    editor.predict = setting(SET_predict);
    editor.cursor = cursor;
    page = EDIT;
}

// Writing at the end of a list. The centre key then goes to the next item, and
// it's done if that stays empty.
static bool adds_item(void)
{
    int end = (int)strlen(text), at = end;
    if (editor.pending == HS_DIGIT_0 && editor.choice) return false; // A line break in hand
    while (at && text[at-1] != '\n') --at;
    return editor.symbol < 0 && editor.cursor == end && is_item(text + at) && end + 3 < editor.size &&
           (text[at+2] || editor.pending || *editor.keys);
}

static void add_item(void)
{
    ui_editor_tick(&editor, INT64_MAX);
    if (editor.cursor + 3 >= editor.size) return;
    strcpy(text + editor.cursor, "\n- ");
    editor.cursor += 3;
    editor.mode = UI_ABC_ONCE;
}

// Leaving is enough to keep the text, with the letter that is still in hand.
static bool keep_edited(int64_t now)
{
    ui_editor_tick(&editor, INT64_MAX);
    return keep(now);
}

static enum app_action edit_key(enum handset_key k, int64_t now)
{
    bool signs = editor.symbol >= 0 || *editor.keys; // Or Up and Down change the word
    int length = (int)strlen(text);
    if (k == HS_OK && adds_item()) {
        add_item();
        return APP_DRAW;
    }
    enum ui_edit did = ui_editor_key(&editor, k, now);
    if (did == UI_EDIT_DONE || did == UI_EDIT_CANCEL) {
        bool kept = keep_edited(now);
        if (editor.cursor > (int)strlen(text)) editor.cursor = (int)strlen(text);
        if (!kept) editor.error = N_("Not saved. Try again.");
        else if (*text) read_note();
        else page = LIST;
        return APP_DRAW;
    }
    continue_list(length);
    if (!signs && (k == HS_UP || k == HS_DOWN)) {
        move_cursor(k == HS_UP ? -1 : 1);
        return APP_DRAW;
    }
    return did == UI_EDIT_IGNORED ? APP_IGNORED : APP_DRAW;
}

static void draw_edit(void)
{
    // The signs cover the lower part.
    int step = ui_height(UI_BODY) + 2, rows = ((editor.symbol < 0 ? UI_BOTTOM - UI_TOP - 44 : 132) - 10) / step;
    // The kit shows at most 1000 bytes. Give it only what is on the screen.
    struct ui_editor view = editor;
    int skip = cursor_row(rows - 1);
    view.text += skip;
    view.cursor -= skip;
    ui_title(current >= 0 ? T("Edit note") : is_item(text) ? T("New list") : T("New note"));
    ui_editor_draw(&view, UI_TOP + 8, rows*step + 10);
    ui_editor_hint(&editor, UI_BOTTOM - 8 - ui_height(UI_SMALL));
    ui_keys("Back", adds_item() ? "Next" : "Done", UI_ERASE);
}

// --- the list ---
static enum app_action list_key(enum handset_key k, int64_t now)
{
    bool fresh = k == HS_RIGHT_SOFT || k == HS_LEFT_SOFT;
    if (k == HS_BACK || k == HS_LEFT) return APP_BACK;
    if (ui_list_key(&list, k)) return APP_DRAW;
    if ((k == HS_OK || k == HS_RIGHT) && count) {
        current = list.selected;
        strcpy(text, notes[current].text);
        read_note();
    } else if (fresh && (count == NOTES || FULL - used < LITTLE)) say("Notes are full. Delete one first.", now);
    else if (fresh) {
        current = -1;
        strcpy(text, k == HS_LEFT_SOFT ? "- " : ""); // One that can be ticked off
        edit((int)strlen(text));
        editor.mode = UI_ABC_ONCE;
    } else return APP_IGNORED;
    return APP_DRAW;
}

// A line with something in it, without the mark of an item. Returns what follows.
static const char *line_text(const char *from, char *out, int size)
{
    from += strspn(from, " \n");
    int n = (int)strcspn(from, "\n"), mark = is_item(from) ? 2 : 0;
    copy_line(out, size, from + mark, n - mark);
    return from + n;
}

static void list_row(int i, struct ui_row *out, void *ctx)
{
    static char title[64], detail[64], tag[20];
    line_text(line_text(notes[i].text, title, sizeof title), detail, sizeof detail);
    when_short(tag, sizeof tag, notes[i].when, *(const int64_t *)ctx);
    *out = (struct ui_row){ .icon = UI_ICON_NONE, .text = title, .detail = *detail ? detail : NULL, .tag = tag };
}

static void draw_list(int64_t now)
{
    int64_t wall = wall_clock(now);
    if (count) ui_list_draw(&list, 2, list_row, &wall);
    else ui_empty(UI_ICON_NOTES, "No notes", NULL);
    ui_keys("New list", count ? "Open" : NULL, "New");
}

// --- the app ---
static enum app_action read_key(enum handset_key k, int64_t now)
{
    bool item = line >= 0 && is_item(text + line);
    if (k == HS_UP || k == HS_DOWN) return move(k == HS_UP ? -1 : 1) ? APP_DRAW : APP_IGNORED;
    if (k == HS_BACK || k == HS_LEFT || (k == HS_LEFT_SOFT && line < 0)) {
        page = LIST;
        list.selected = current;
    } else if (k == HS_RIGHT_SOFT) page = DELETE;
    else if (k == HS_OK && item) {
        text[line] = text[line] == 'x' ? '-' : 'x';
        if (!keep(now)) say("Not saved. Try again.", now);
    } else if (k == HS_OK || (k == HS_LEFT_SOFT && item) || (k == HS_RIGHT && !item))
        edit(line >= 0 && text[line] ? next_line(line) - 1 : (int)strlen(text));
    else return APP_IGNORED;
    return APP_DRAW;
}

static enum app_action delete_key(enum handset_key k, int64_t now)
{
    if (k == HS_OK) {
        *text = 0;
        if (!keep(now)) say("Not saved. Try again.", now);
        page = LIST;
    } else if (k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT) page = READ;
    else return APP_IGNORED;
    return APP_DRAW;
}

static enum app_action key(enum handset_key k, int64_t now)
{
    bool said = note != NULL;
    note = NULL;
    enum app_action did = page == LIST ? list_key(k, now) : page == READ ? read_key(k, now) :
                          page == EDIT ? edit_key(k, now) : delete_key(k, now);
    return did == APP_IGNORED && said ? APP_DRAW : did;
}

static void draw(int64_t now)
{
    if (page == LIST) draw_list(now);
    else if (page == READ) draw_note();
    else if (page == EDIT) draw_edit();
    else {
        char title[68];
        line_text(text, title, 64);
        int n = fit(title, UI_SMALL, UI_W - 6*UI_PAD);
        if (title[n]) strcpy(title + n - (title[n-1] == ' '), "...");
        ui_confirm(UI_ICON_DELETE, "Delete this note?", title);
        ui_keys("Back", "Delete", NULL);
    }
    if (note && now < note_until) ui_note(note);
}

static int64_t next(int64_t now)
{
    int64_t due = note && now < note_until ? note_until : APP_IDLE;
    if (page != EDIT) return due;
    int length = (int)strlen(text);
    if (ui_editor_tick(&editor, now)) {
        continue_list(length);
        return now;
    }
    int64_t letter = ui_editor_due(&editor);
    return letter && letter < due ? letter : due;
}

static void open(int64_t now)
{
    (void)now;
    page = LIST;
    list = (struct ui_list){0};
    note = NULL;
    // What couldn't be written last time is still here.
    if (unsaved) unsaved = !store_save("notes", file, used);
    else load();
}
static void close(void) { if (page == EDIT) keep_edited(os_now()); }
static bool typing(void) { return page == EDIT && ui_editor_holds(&editor); }

const struct app notes_app = {
    .name = N_("Notes"), .open = open, .close = close, .key = key, .draw = draw, .next = next, .typing = typing
};
