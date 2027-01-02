// Which page the host opens, and when the shell hears of it. Three things aren't as simple as an address:
//  - A page may open before the owner asks for it, while they still choose on a screen of the shell. It can
//    go on to the next one out of sight too, once they have chosen more.
//  - A site that changes its pages by itself can go to the next one without loading everything again.
//  - Some sites let a service check the browser before they let anybody in, which keeps this phone busy for
//    minutes. It starts over with every page, so where the owner wants to go meanwhile waits for its end.
// The shell hears and sees nothing of the first two until the page is there. tool-host.c has WebKit's side of
// this, and tests/web/tool-host.c another one.
#pragma once
#include <glib.h>
#include <stdbool.h>
#include <string.h>

enum { AHEAD_WAIT_S = 20 };
static struct {
    bool quiet, early, going, still;    // still: nobody asked for the next one yet
    char *asked, *next;     // what was opened early, and where to go from here
    guint timer;
} ahead;
static struct { bool on; char *next; } check;

static void page_load(const char *uri);
static void page_show(void);                // tells the shell all about the page that is open
static void page_go(const char *uri, bool over); // inside the page, over the one before. ahead_gone() hears of it
static bool page_leads(const char *uri);    // whether the open page can go there by itself
static bool page_loading(void), page_empty(void);

static void ahead_end(void)
{
    g_clear_handle_id(&ahead.timer, g_source_remove);
    g_clear_pointer(&ahead.asked, g_free);
    g_clear_pointer(&ahead.next, g_free);
    g_clear_pointer(&check.next, g_free);
    ahead.quiet = ahead.early = ahead.still = false;
}

static void ahead_open(const char *uri)
{
    g_autofree char *to = g_strdup(uri);    // may be one of those that go now
    bool still = ahead.still;
    ahead_end();
    if (still) {
        ahead.quiet = ahead.early = true;
        ahead.asked = g_strdup(to);
    }
    page_load(to);
}

// The page is the one that the owner asked for. From here on it's like any other.
static void ahead_show(void)
{
    ahead_end();
    page_show();
}

// It didn't open. True if the shell should say so. Nobody asked for an early one yet, and the next one
// gets a try of its own. A check that fails is over, so that another try loads it again.
static bool ahead_failed(void)
{
    check.on = false;
    if (!ahead.quiet) return true;
    g_clear_pointer(&ahead.asked, g_free);
    if (ahead.next) ahead_open(ahead.next);
    return false;
}

// It opened, but without what it's for. It's only worth a new try, once somebody asks.
static void ahead_useless(void)
{
    if (ahead.early) g_clear_pointer(&ahead.asked, g_free);
}

// The page went on to the next one.
static void ahead_arrived(void)
{
    if (!ahead.still) { ahead_show(); return; }
    g_clear_handle_id(&ahead.timer, g_source_remove);
    g_free(ahead.asked);
    ahead.asked = g_steal_pointer(&ahead.next);
    ahead.still = false;
}

// One that nobody has seen is nothing to go back to.
static void ahead_go(void)
{
    if (ahead.going) return;
    ahead.going = true;
    page_go(ahead.next, ahead.early);
}

static void ahead_gone(const char *uri, bool went)
{
    ahead.going = false;
    if (!ahead.next) return;
    if (strcmp(uri, ahead.next)) ahead_go();        // the owner changed their mind
    else if (went) ahead_arrived();
    else ahead_open(ahead.next);
}

static gboolean ahead_late(gpointer unused)
{
    (void)unused;
    ahead.timer = 0;
    ahead_open(ahead.next);
    return G_SOURCE_REMOVE;
}

static void ahead_lead(const char *uri)
{
    g_free(ahead.next);
    ahead.next = g_strdup(uri);
    ahead.quiet = true;
    // What the page still needs, the next one needs too.
    g_clear_handle_id(&ahead.timer, g_source_remove);
    ahead.timer = g_timeout_add_seconds(AHEAD_WAIT_S, ahead_late, NULL);
    if (!page_loading()) ahead_go();
}

static void open_asked(const char *uri, bool login)
{
    ahead.still = false;
    if (ahead.early && !ahead.next && !g_strcmp0(uri, ahead.asked)) ahead_show();
    else if (check.on && login) {
        ahead_show();
        check.next = g_strdup(uri);
    } else if (page_leads(uri)) ahead_lead(uri);
    else ahead_open(uri);
}

// Never in place of a page that the owner has open, or asked for.
static void open_early(const char *uri)
{
    if ((!page_empty() && !ahead.early) || (ahead.next && !ahead.still) || !g_strcmp0(uri, ahead.next ? ahead.next : ahead.asked)) return;
    bool leads = ahead.early && page_leads(uri);
    ahead.still = true;
    if (leads) ahead_lead(uri);
    else ahead_open(uri);
}

// A page begins. True if it is the one after a check, where the owner wants to go on.
static bool ahead_checked(void)
{
    if (!check.next || check.on) return false;
    ahead_open(check.next);
    return true;
}
