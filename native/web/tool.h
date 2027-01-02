#pragma once

#include <stdbool.h>
#include "../ui/icons.h"

// One row of a web tool's start screen. An address may hold
//   {lang}            the phone's language
//   {text}            the words that were typed, or the title of the article that was chosen
//   {tolat} {tolon} {to}      the place that was chosen, and its name and address
//   {lat} {lon} {from}        where the phone is, and the address there, or another place where a way starts
//   {origin} {destination} {when} {back}      a journey by train, in the codes of stations-gb.h
//   {who}             its travellers and their railcards, as Southern's ticket site has them: 2/1/YNGx1
struct web_action {
    enum { WEB_ROW, WEB_FIELD, WEB_WAY } shape; // the field is the first row. A way is on the page of a place
    enum { WEB_OPEN, WEB_WORDS, WEB_ARTICLE, WEB_PLACE, WEB_NEAR, WEB_TRAIN, WEB_TICKETS } ask; // what it needs first
    const char *label, *url;    // no url for tickets, which are on the phone
    const char *here;           // used instead of url once the phone knows where it is
    const char *back;           // used instead of url for a journey there and back
    bool start;                 // url begins at a place. The phone asks for one if it doesn't know where it is
    const char *go;             // with a screen in between that shows both places, and a button with this on it
    bool account;               // only for somebody who is signed in
    bool once;                  // the start screen doesn't offer these words again
};

// What fits some of a tool's sites to the phone, from native/web/sites
struct web_site {
    const char *const *pages;   // as WebKit matches them
    const char *style, *script; // either may be NULL. The script runs in the page, before its own
};

struct web_tool {
    const char *id, *name, *url, *host;
    enum ui_icon icon;
    const char *const *origins;
    const struct web_action *actions;
    int action_count;
    int zoom;                   // starting page zoom in percent
    bool media;                 // may play sound and video
    const char *ahead;          // a page to open while the owner still chooses, or NULL
    const char *leads;          // how those pages begin that it can then go to without loading everything again
    const char *login;          // how the address begins that signs somebody in, and takes where to go then
    const char *plain;          // how the pages begin that get no "Android" in the browser's name, or NULL
    const struct web_site *sites;
    int site_count;
    bool location;              // may know where the phone is
    bool bar;                   // a map: its keys are at the bottom of the screen
    bool direct;                // open the first action at once. The start screen is behind it
};
