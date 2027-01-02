// The screens around every web page: the start screen of a tool, the status
// bar and softkeys, the page menu, questions, errors and typing. Only the
// picture between the bars comes from the browser host.
#pragma once
#include "../app.h"
#include "frame.h"
#include "link.h"
#include "tool.h"

extern const struct app web_app;
// Choose the tool, then open web_app. NULL is Browser.
void web_app_choose(const struct web_tool *tool);
// Skip the start screen. For shortcuts and the boot trials.
void web_app_start(const char *url);
// Opens a page for the app in front. Back at its start returns there. Some pages end with
// an address that only the app understands. It gets that, and then asks for the screen.
void web_app_visit(const char *url, void (*answered)(const char *address));

// What the tool needs from the host. Derived each time and never queued.
struct web_want { bool open, shown, stays; const struct web_tool *tool; };   // stays: also out of sight
struct web_want web_app_want(void);

// The transport calls these. A true result asks for a full redraw.
uint16_t *web_app_room(void);                            // for WEB_PIXELS
bool web_app_picture(int rows, int64_t now);             // a new one is in there
const uint16_t *web_app_page(void);                      // the last one
bool web_app_glide(bool shown, int64_t now);             // a page that a key moves is a step further
int64_t web_app_glide_due(void);
bool web_app_message(const char *text, size_t size, int64_t now);
bool web_app_file(int file);                             // one that it downloaded, open. The caller closes it
bool web_app_lost(bool expected);                        // the host ended
// Copy just the page into a frame that is already on the screen. False if
// something lies over it, or nothing was drawn yet.
bool web_app_blit(uint16_t *frame);
// The top line over a page. Site gets room for its host name.
const char *web_app_heading(char site[static 40]);
bool web_app_tall(void);
bool web_app_awake(void);                                // sound or full screen
bool web_app_ended(void);                                // once, if its host has to go
bool web_app_opening(void);                              // no picture of the page yet
