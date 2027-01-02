// Files: what the phone has of them, and how they look. Other tools open any kind of
// file with app_show("files", path), keep one with media_keep() and ask for one with
// media_pick(). No Linux calls in here, so that a tool builds anywhere.
//
// Nothing here waits. media/view.c asks openflip-media, a process without files or
// network, to draw. media/files.c looks through folders and copies on a thread of
// its own. media/fake.c pretends to do both on the PC and in the browser.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { MEDIA_PATH = 512 };                // Bytes with the terminator. Longer ones are left out
enum media_kind { MEDIA_NONE, MEDIA_PICTURE, MEDIA_FILM, MEDIA_SOUND, MEDIA_DOCUMENT, MEDIA_ARCHIVE, MEDIA_ALL };
// By the name's ending, or by the type that a mail or a message gives. Either may be
// NULL. What the file really is only shows when it's opened.
enum media_kind media_kind(const char *name, const char *mime);
int media_stem(const char *name);         // Bytes of a name without its ending
// The name of a file from outside, without folders and letters that nobody sees. One
// without an ending that says what it is gets that of its type, which may be NULL.
void media_name(char *out, size_t size, const char *name, const char *mime);
void media_size(char *out, size_t size, int64_t bytes);      // "340 KB" or "1.2 MB"

// --- Files ---

struct media_file {
    const char *path, *name;              // The name is the end of the path
    enum media_kind kind;
    int64_t when, size;                   // Wall clock in ms, and bytes
};
// Looks through the phone and the memory card for one kind, or for all files, newest
// first. MEDIA_NONE forgets the list.
void media_list(enum media_kind kind);
enum media_kind media_listed(void);       // Which kind was asked for last. Others may have
bool media_listing(void);
int media_count(void);
const struct media_file *media_file(int i);
void media_delete(const char *path);      // Also takes it from the list

// Copies a file to the phone's Pictures, Videos, Music or Documents under a free name. The path may
// go away once it's done. False if it couldn't begin.
bool media_keep(const char *path);
enum media_kept { MEDIA_IDLE, MEDIA_KEEPING, MEDIA_KEPT, MEDIA_NO_ROOM, MEDIA_NOT_KEPT };
enum media_kept media_kept(void);         // How the last one went
bool media_ours(const char *path);        // In those folders or on the card

// Opens the list of Files to choose a picture, from key() as with app_go(). It calls `chosen`
// with the path, which is only valid during the call, and then it's the caller's
// turn again. Back calls nothing.
void media_pick(void (*chosen)(const char *path));
// The same for a file of any kind
void media_pick_file(void (*chosen)(const char *path));

// --- How they look ---

// What a file turned out to be, whatever its name says
enum media_form {
    MEDIA_AS_PICTURE,                     // One page, which fits as a whole at zoom 1
    MEDIA_AS_PAGES,                       // As on paper, as wide as the part at zoom 1
    MEDIA_AS_BOOK,                        // Each page is as large as the part. Zoom makes the letters larger
    MEDIA_AS_TABLE,                       // As wide as it is, even at zoom 1. Each of its pages is one table
    MEDIA_AS_TEXT,                        // In `text`. A long one comes in pages
    MEDIA_AS_LIST,                        // The files in an archive, in `text`: number, tab, name and line end
    MEDIA_AS_SOUND, MEDIA_AS_FILM         // media/play.h plays them. This is the cover, if there is one, or the first picture
};

// A part of a page
struct media_part {
    char path[MEDIA_PATH];
    int page, zoom, turn;                 // From 0. 1, 2, 4, 8 or 16. Quarter turns to the right
    int x, y, w, h;                       // In pixels at that zoom. At most 240 x 320
    bool words;                           // Only the text of a page as on paper
    bool lines;                           // Each line of it instead, with its place: x, y and height in thousandths of
                                          // the page's width, a tab after each, and the words
    bool code;                            // The square code on it instead, as of a ticket, alone on white
    char password[64];
};
enum media_state {
    MEDIA_WAITING,                        // Nothing of this file yet
    MEDIA_SHOWN,
    MEDIA_PASSWORD_NEEDED,                // Or the one in the part is wrong
    MEDIA_UNREADABLE, MEDIA_LARGE,        // Damaged, and too much for the phone
    MEDIA_UNKNOWN,                        // Of a kind that the phone can't open
    MEDIA_MISSING,                        // The file is gone
    MEDIA_UNAVAILABLE                     // This build can't show any
};
struct media_view {
    enum media_state state;
    bool busy;                            // What was asked for last isn't there yet
    enum media_form form;
    struct media_part part;               // What it shows. x and y are moved inside the page
    int asked;                            // The page that was asked for. With larger letters it's another one
    int pages, width, height;             // Of the file, and of the page at this zoom
    const char *title;                    // Of a table, or empty
    bool closer;                          // More zoom shows more
    bool coded;                           // The code was asked for, and there is one. Else no pixels are new
    const uint16_t *pixels;               // part.w x part.h. Stays until the next draw
    const char *text;
};
// The newest wins, and the last view stays until it's there. NULL if none is in view.
void media_show(const struct media_part *part);
const struct media_view *media_view(void);
// The middle of a picture, or NULL if it isn't there yet. Ask for those in view each
// time they are drawn. `bad` says that it never will be.
enum { MEDIA_THUMB = 76 };
const uint16_t *media_thumb(const char *path, bool *bad);
// Takes a file out of the archive in view. Its place is temporary: media_untake()
// removes all of them, and keeping one makes it the phone's own.
void media_take(int number, const char *name);
enum media_state media_taken(const char **path); // Shown says that it's there
void media_untake(void);
// Copies a file that another program opened to such a place too. The caller closes it.
// Large says that there's no room for it.
void media_adopt(int file, const char *name);
enum media_state media_adopted(const char **path);
// Forgets what was shown, and the process ends. The list stays.
void media_close(void);

// --- For the shell's loop ---

struct pollfd;
enum { MEDIA_PEERS = 2 };
// True if there's something new to show. In the dark the process ends after a while.
bool media_update(int64_t now, bool dark);
int media_wait(struct pollfd *peers, int timeout, int64_t now); // Room for MEDIA_PEERS
