#pragma once

#include <stdbool.h>
#include "../ui/icons.h"

// One choice on the front screen of a web tool. A field asks for text first
// and appends it to the address. Two tiles share a row.
struct web_action {
    enum { WEB_ROW, WEB_TILE, WEB_FIELD } shape;
    enum ui_icon icon;
    const char *label, *url, *parameter;
    const char *prompt;         // asked before text, or said before it opens
    bool phone;                 // the text is a telephone number
    const char *from;           // parameter for a second, optional text: where to start
    const char *here;           // used instead of url once the phone knows where it is
};

struct web_tool {
    const char *id, *name, *url, *host;
    enum ui_icon icon;
    const char *const *origins;
    const struct web_action *actions;
    int action_count;
    int zoom;                   // starting page zoom in percent
    bool media;                 // may play sound and video
    const char *style;          // CSS that fits its first origin to the phone, or NULL
    bool escape;                // Back closes what is open inside the page
    bool compatible;            // needs the identity that WebKit itself has for this site
    bool location;              // may know where the phone is
    bool slow;                  // takes a minute to start, so the screen waits longer
    bool lean;                  // so large that its scripts run slower to need less memory
    bool bar;                   // a map: keep zoom, the menu and the place at the bottom of the screen
    bool direct;                // open the first action at once. The rest is in the menu
};
