#pragma once

#include <stdbool.h>
#include "../ui/icons.h"

// One row of a web tool's start screen. An address may hold
//   {lang}            the phone's language
//   {text}            what was typed, or the title of the article that was chosen
//   {tolat} {tolon} {to}      the place that was chosen, and its name and address
//   {lat} {lon} {from}        where the phone is, and the address there
//   {feed}            the same for Uber Eats, which packs it into one word
struct web_action {
    enum { WEB_ROW, WEB_FIELD, WEB_WAY } shape; // the field is the first row. A way is on the page of a place
    enum { WEB_OPEN, WEB_WORDS, WEB_ARTICLE, WEB_PLACE, WEB_NEAR } ask; // what it needs first
    const char *label, *url;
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
    bool alike;                 // the style fits all its origins
    bool location;              // may know where the phone is
    bool bar;                   // a map: its keys are at the bottom of the screen
    bool direct;                // open the first action at once. The start screen is behind it
};
