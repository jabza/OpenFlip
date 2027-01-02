// What the page of a ride says about it, and the phone's own words for that. The site's script puts it on <html>
// as data-openflip-live, and the host passes it on as message l of link.h:
//   STAGE MINUTES
//   the car, or where it goes
// Nothing at all means that there is no ride.
#pragma once
#include "../lang.h"
#include "../notices.h"
#include "../text.h"
#include <stdio.h>
#include <string.h>

enum ride { RIDE_UNCLEAR, RIDE_ON, RIDE_OVER, RIDE_CANCELLED };

// n has the tool and gets the rest.
static inline enum ride ride_read(const char *said, struct live_notice *n)
{
    static const struct { const char *word, *title; bool waits; } stages[] = {
        { "search", N_("Finding a driver"), true }, { "coming", N_("Driver coming"), true },
        { "here", N_("Driver is here"), true }, { "riding", N_("On your way"), false }
    };
    char word[12] = "";
    int minutes = -1;
    sscanf(said, "%11s %d", word, &minutes);
    // A ride that is gone before it began was called off, whoever did it.
    const struct live_notice *last = live_now(n->tool);
    bool waited = false;
    for (size_t i = 0; i < sizeof stages / sizeof *stages; ++i) {
        if (last && !live_old(n->tool) && !strcmp(last->title, T(stages[i].title))) waited = stages[i].waits;
        if (strcmp(word, stages[i].word)) continue;
        snprintf(n->title, sizeof n->title, "%s", T(stages[i].title));
        const char *line = strchr(said, '\n');
        COPY(n->text, line ? line + 1 : "");
        n->text[strcspn(n->text, "\n")] = 0;
        if (minutes >= 0) snprintf(n->tag, sizeof n->tag, T("%d min"), minutes > 999 ? 999 : minutes ? minutes : 1);
        return RIDE_ON;
    }
    if (!strcmp(word, "cancelled") || (!*word && waited)) return RIDE_CANCELLED;
    return !*word || !strcmp(word, "done") ? RIDE_OVER : RIDE_UNCLEAR;
}
