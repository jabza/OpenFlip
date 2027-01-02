#include "test.h"
#include "pack.h"
#include "platform.h"
#include <string.h>

static uint8_t file[PACK_FILE];
static int size;

// The text of a saved note by its place, or NULL.
static const char *saved(int place)
{
    struct pack r;
    size = store_load("notes", file, sizeof file);
    for (int at = 0; pack_next(file, size, &at, &r); --place) if (!place) return (const char *)r.body + 8;
    return NULL;
}

static int add(int at, const char *text)
{
    struct { int64_t when; char text[2001]; } body = { .when = 1798761600000 };
    strcpy(body.text, text);
    return pack_put(file, at, 'N', &body, 8 + (int)strlen(text) + 1);
}

static void open_notes(struct phone *s, int64_t now)
{
    if (s->page != HOME) press(s, "e", now);
    os_open(s, tool_find("notes"), now);
}

void notes_test(void)
{
    struct phone s = { .page = HOME };
    int64_t now = 1000, offset = fake_wall_offset;
    fake_wall_offset = 1798797600000;
    store_save("notes", "", 0);
    open_notes(&s, now);
    frame(&s, "notes-empty", now);
    press(&s, ">", now);
    CHECK(os_typing(&s));
    press(&s, "<", now); // Nothing typed, nothing kept
    CHECK(!saved(0));

    // "- a", then a new line, which begins the next item by itself.
    press(&s, ">111111102", now += 1000);
    press(&s, "00", now += 9000);
    press(&s, "3", now += 2000);
    frame(&s, "notes-edit", now);
    press(&s, "00o", now += 2000); // The empty item at the end goes.
    CHECK(!strcmp(saved(0), "- a\n- d") && !saved(1));
    frame(&s, "notes-list", now);
    // One key for each item. It's saved at once.
    press(&s, "odo", now += 5000);
    CHECK(!strcmp(saved(0), "x a\nx d"));
    frame(&s, "notes-ticked", now);
    press(&s, "o", now += 5000);
    CHECK(!strcmp(saved(0), "x a\n- d"));
    // The left softkey writes on at an item, too.
    press(&s, "<", now += 5000);
    CHECK(os_typing(&s));
    press(&s, "oo", now += 5000);
    // Behind the last item is "Edit note". End keeps the text as well.
    press(&s, "do", now += 5000);
    CHECK(os_typing(&s));
    press(&s, "4e", now += 5000);
    CHECK(s.page == HOME && !strcmp(saved(0), "x a\n- dg"));

    // The left softkey makes a list. The centre key goes to the next item, and
    // it's done when there is none.
    open_notes(&s, now += 5000);
    press(&s, "<", now);
    frame(&s, "notes-new-list", now);
    press(&s, "b", now += 1000);
    press(&s, "bb", now); // Nothing in it, nothing kept
    CHECK(!strcmp(saved(0), "x a\n- dg") && !saved(1));
    if (s.page == HOME) open_notes(&s, now += 1000);
    press(&s, "<", now);
    press(&s, "6o", now += 1000);
    press(&s, "3", now += 1000);
    frame(&s, "notes-next-item", now);
    press(&s, "o", now += 1000);
    press(&s, "o", now += 1000);
    CHECK(!strcmp(saved(0), "- M\n- D") && !os_typing(&s));
    press(&s, "e", now);

    // Looking at one doesn't move it. A changed one comes first.
    int at = add(0, "Gate code 4417\n\nRing twice.");
    at = add(at, "x marks the spot");
    at = add(at, "Wi\xC3\xA9n\nBrown hotel");
    store_save("notes", file, at);
    open_notes(&s, now += 5000);
    frame(&s, "notes", now);
    press(&s, "ddob", now);
    CHECK(!strcmp(saved(0), "Gate code 4417\n\nRing twice."));
    // Up from the end to the first row, then before the n, and the accent goes as one.
    press(&s, "oo", now += 5000);
    press(&s, "u", now += 1000);
    press(&s, "l", now += 1000);
    press(&s, "bo", now += 1000);
    CHECK(!strcmp(saved(0), "Win\nBrown hotel"));
    CHECK(!strcmp(saved(1), "Gate code 4417\n\nRing twice.") && saved(2) && !saved(3));
    // Delete asks first.
    press(&s, ">", now += 5000);
    frame(&s, "notes-delete", now);
    press(&s, "b>o", now);
    CHECK(!strcmp(saved(0), "Gate code 4417\n\nRing twice.") && !saved(2));

    // Damage in the middle one leaves its neighbours.
    at = add(add(add(0, "One"), "Two"), "Three");
    file[22] ^= 1;
    store_save("notes", file, at);
    open_notes(&s, now += 5000);
    press(&s, "o>o", now);
    CHECK(!strcmp(saved(0), "Three") && !saved(1));
    memset(file, 0xA5, sizeof file);
    store_save("notes", file, sizeof file);
    open_notes(&s, now += 5000);
    frame(&s, "notes-damaged", now);

    // The longest one is shown, scrolled and edited to its end.
    char text[2001];
    for (int i = 0; i < 2000; ++i) text[i] = i % 7 == 6 ? ' ' : i % 211 == 50 ? '\n' : (char)('a' + i % 20);
    text[2000] = 0;
    text[1999] = 'z';
    store_save("notes", file, add(0, text));
    open_notes(&s, now += 5000);
    press(&s, "o", now);
    unsigned top = frame(&s, "notes-long", now);
    for (int i = 0; i < 60; ++i) os_key(&s, HS_DOWN, now);
    CHECK(frame(&s, "notes-long-end", now) != top);
    for (int i = 0; i < 60; ++i) os_key(&s, HS_UP, now);
    CHECK(frame(&s, "notes-long", now) == top);
    press(&s, "o", now);
    unsigned before = frame(&s, "notes-long-edit", now);
    CHECK(os_key(&s, HS_HOLD_5, now)); // No more room
    CHECK(frame(&s, "notes-long-full", now) != before);
    for (int i = 0; i < 300; ++i) os_key(&s, HS_UP, now);
    press(&s, "r>", now);
    CHECK(os_key(&s, HS_HOLD_5, now));
    for (int i = 0; i < 300; ++i) os_key(&s, HS_DOWN, now);
    press(&s, "b", now);
    CHECK(os_key(&s, HS_HOLD_6, now));
    press(&s, "o", now);
    CHECK(strlen(saved(0)) == 2000 && saved(0)[1999] == '6' && *saved(0) == '5');

    // Full in number, and full in bytes.
    at = 0;
    for (int i = 0; i < 50; ++i) at = add(at, "Short");
    store_save("notes", file, at);
    open_notes(&s, now += 5000);
    press(&s, ">", now);
    CHECK(!os_typing(&s));
    frame(&s, "notes-full", now);
    at = 0;
    for (int i = 0; i < 29; ++i) at = add(at, text);
    at = add(at, "Short");
    store_save("notes", file, at);
    open_notes(&s, now += 5000);
    press(&s, "uo", now);
    press(&s, "o", now);
    for (int i = 0; i < 2100; ++i) os_key(&s, HS_HOLD_7, now);
    press(&s, "o", now);
    CHECK(saved(29) && strlen(saved(0)) > 1000 && strlen(saved(0)) < 2000 && size <= 60000);
    press(&s, "e", now);
    store_save("notes", "", 0);
    fake_wall_offset = offset;
    puts("OPENFLIP_NOTES_OK");
}
