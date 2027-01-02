// What the shell and the browser host say to each other. Every packet on the
// socket is one message. Neither side trusts the length or the text it gets.
//
// Shell to host. The first packet is the tool's id, and what the host can't know by
// itself. Each of that has a line of its own, which starts with a letter:
//   z ZONE         the phone's time zone, as Europe/London
//   l CODE         the owner's language, as de
//   p              plain: leave the sites their own layout
// After that one byte is a handset key, WEB_HIDE or WEB_SHOW, and anything longer
// starts with a letter:
//   o URL          open it, if the tool may go there
//   w URL          open it out of sight, because it will probably be next. Nothing
//                  comes back until it is asked for with o
//   v WxH          size of the page on the screen. Across it, 320x240, the host turns
//                  the picture and sends 240 x 320 as ever
//   z PERCENT      page zoom
//   t TEXT         type into the focused field. \b deletes, \n is Return,
//                  \x1c and \x1d move the caret left and right
//   i DO X Y       the finger that the owner moves by keys, in dots of the page. Do is m to
//                  move it, p to hold on, r to let go and l when it goes away
//   a N            answer to the last question, -1 for none
//   g LAT LON M    where the phone is, give or take M metres. Only for a tool
//                  that may know, or after a yes to question p
//   j N            block ads on this page's site (1) or not (0), and reload it
//   d WORD         back, forward, reload, stop, clear, window (leave full
//                  screen), film (make the page's film full screen), subtitles (on
//                  or off), nofile (stop the file that is coming)
//
// * and # only reach a page that has something to zoom, such as a map.
//
// Host to shell. A picture of the page comes in parts from top to bottom, each a
// struct web_part with its rows after it, as RGB565. The last one completes it. If
// a newer picture is ready sooner, that starts again at the top. One packet with
// the whole page would need 128 KiB of memory in one piece, and a full phone has
// none. All other packets are text:
//   r              ready for an address
//   p N            loaded percent, 100 when it is done
//   u BF\nURL\nTITLE   the page. B and F are 1 if it can go back or forward
//   e              no field has the focus
//   e KIND TOP BOTTOM CARET MORE\nTEXT   a field, with the line around the caret. Kind
//                  m is for an address by email
//   k KEY AGE      a key for the shell after all, and how many ms ago it came: a
//                  letter for a field that wasn't known yet, * or # without
//                  anything to zoom, or the left softkey without a button to go to
//   q KIND ...     a question, and q alone withdraws it. Kind p is for a site
//                  that wants to know where the phone is, and kind d for a file that
//                  it gives: d BYTES TYPE\nNAME\nADDRESS. BYTES is 0 if it doesn't say
//   g GOT ALL      that file comes, in KB, and ALL is 0 if nobody knows. g-1 if there
//                  is no room for it, and g-2 if it didn't come
//   y              it is there, and open. The only packet with a descriptor beside it
//   x CODE\nURL    the page can't be shown
//   f N, m N       full screen (1, or 2 for a film that is larger across the screen),
//                  and sound playing. A QR code of the page also asks for the whole screen
//   v N            0 without a film on the page, 1 with one, 2 if its subtitles are
//                  off and 3 if they are on
//   j N            whether ads are blocked on the page's site. Not sent without a
//                  table of them
//   d X Y          the highlight got to something that wants to be dragged, there
//   b N            1 while a map fills the page, for a tool with a bar
//   s DX DY T B    a key made the page scroll by this many dots of the screen, under
//                  bars that stay, T dots high above and B below. The picture of it follows
//   h N            1 if the page doesn't react to keys, 0 if it does again
//   l ADDRESS      what the page answers to the app that opened it
//   c N            1 while the site checks the browser before it lets anybody in
//   n 1TEXT, n 0   the page has come without what it's for, such as rides, and no longer
//                  so. The site's own words on it are a title and then lines, or nothing
//   i N            1 if somebody is signed in to the tool's site, 0 if nobody is
//   l STAGE MINUTES\nTEXT   a ride that goes on, and l alone if there is none. It comes again
//                  each time the site has looked. ride.h has the stages
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// No text starts with a zero.
struct web_part { uint8_t zero, last; uint16_t top; };
enum { WEB_PART_ROWS = 160 };
enum { WEB_HELLO_MAX = 96, WEB_TEXT_MAX = 16384, WEB_URL_MAX = 2048, WEB_PAGE_H = 292, WEB_SHORT_H = 260 };
#define WEB_PAGE_SIZE "240x292"            // below the title, down to the end of the screen
#define WEB_TURNED_SIZE "320x240"          // for a film across the screen. Its pictures come turned
#define WEB_SHORT_SIZE "240x260"           // or down to the softkeys, for a tool with a bar

// Sends to the host that belongs to the open tool. False if there is none.
// shell.c has the socket. Builds without one link fake.c.
bool web_link_send(const void *data, size_t size);
