// Pictures and PDF files: what the phone has of them, and how they look. Gallery
// and PDF show them. Other tools open one with app_show("gallery", path) or
// app_show("pdf", path), keep one with media_keep() and ask for one with
// media_pick(). No Linux calls in here, so that a tool builds anywhere.
//
// Nothing here waits. media/view.c asks openflip-media, a process without files or
// network, to draw. media/files.c looks through folders and copies on a thread of
// its own. media/fake.c pretends to do both on the PC and in the browser.
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { MEDIA_PATH = 512 };                // Bytes with the terminator. Longer ones are left out
enum media_kind { MEDIA_NONE, MEDIA_PICTURE, MEDIA_PDF };
// By the name's ending, or by the type that a mail or a message gives. Either may be
// NULL. What the file really is only shows when it's opened.
enum media_kind media_kind(const char *name, const char *mime);

// --- Files ---

struct media_file {
    const char *path, *name;              // The name is the end of the path
    int64_t when, size;                   // Wall clock in ms, and bytes
};
// Looks through the phone and the memory card for one kind, newest first. The last
// list stays until the new one is there.
void media_list(enum media_kind kind);
enum media_kind media_listed(void);       // Which kind was asked for last. Others may have
bool media_listing(void);
int media_count(void);
const struct media_file *media_file(int i);
void media_delete(const char *path);      // Also takes it from the list

// Copies a file to the phone's Pictures or Documents under a free name. The path may
// go away once it's done. False if it couldn't begin.
bool media_keep(const char *path);
enum media_kept { MEDIA_IDLE, MEDIA_KEEPING, MEDIA_KEPT, MEDIA_NO_ROOM, MEDIA_NOT_KEPT };
enum media_kept media_kept(void);         // How the last one went
bool media_ours(const char *path);        // In those folders or on the card

// Opens Gallery to choose a picture, from key() as with app_go(). It calls `chosen`
// with the path, which is only valid during the call, and then it's the caller's
// turn again. Back calls nothing.
void media_pick(void (*chosen)(const char *path));

// --- How they look ---

// A part of a page. Pictures have one page, and fit as a whole at zoom 1. The page of
// a document is as wide as the part then.
struct media_part {
    char path[MEDIA_PATH];
    int page, zoom, turn;                 // From 0. 1, 2, 4 or 8. Quarter turns to the right
    int x, y, w, h;                       // In pixels at that zoom. At most 240 x 320
    bool words;                           // The page's text instead
    bool code;                            // The square code on it instead, as of a ticket, alone on white
    char password[64];
};
enum media_state {
    MEDIA_WAITING,                        // Nothing of this file yet
    MEDIA_SHOWN,
    MEDIA_PASSWORD_NEEDED,                // Or the one in the part is wrong
    MEDIA_UNREADABLE, MEDIA_LARGE,        // Damaged or of another kind, and too much for the phone
    MEDIA_MISSING,                        // The file is gone
    MEDIA_UNAVAILABLE                     // This build can't show any
};
struct media_view {
    enum media_state state;
    bool busy;                            // What was asked for last isn't there yet
    struct media_part part;               // What it shows. x and y are moved inside the page
    int pages, width, height;             // Of the document, and of the page at this zoom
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
// Forgets what was shown, and the process ends.
void media_close(void);

// --- For the shell's loop ---

struct pollfd;
enum { MEDIA_PEERS = 2 };
// True if there's something new to show. In the dark the process ends after a while.
bool media_update(int64_t now, bool dark);
int media_wait(struct pollfd *peers, int timeout, int64_t now); // Room for MEDIA_PEERS
