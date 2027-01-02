// The screens and the way between them, on a virtual clock. Runs on the PC,
// in the ARM emulator and on the phone. With a folder name as the prefix it
// also writes each frame for scripts/frame-png.py.
#include "test.h"
#include "words.h"
#include "device/fake.h"
#include "find/fake.h"
#include "guide.h"
#include "hardware.h"
#include "home.h"
#include "hue/hue.h"
#include "lang.h"
#include "lock.h"
#include "mail/mail.h"
#include "media/play.h"
#include "networks.h"
#include "notices.h"
#include "os.h"
#include "phone/fake.h"
#include "platform.h"
#include "settings.h"
#include "spotify/spotify.h"
#include "tools/places.h"
#include "update/fake.h"
#include "web/app.h"
#include "when.h"
#include <lvgl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static bool dump;

bool save_frame(const char *name, bool cover)
{
    char path[80];
    snprintf(path, sizeof path, "%s.rgb565", name);
    FILE *file = fopen(path, "wb");
    if (!file) return false;
    size_t count = UI_W * (cover ? UI_COVER_H : UI_H);
    bool ok = fwrite(ui_frame(), sizeof(uint16_t), count, file) == count;
    return fclose(file) == 0 && ok;
}

static unsigned hash(const struct phone *s, const char *name)
{
    int count = UI_W * (s->closed ? UI_COVER_H : UI_H), lit = 0;
    const uint16_t *pixels = ui_frame();
    int ground = ui_colour(UI_BG) >> 10 & 63;
    unsigned hash = 2166136261u;
    for (int i = 0; i < count; ++i) {
        // Enough to see. The glow around the rain's letters doesn't count.
        lit += abs((pixels[i] >> 5 & 63) - ground) > 12;
        hash = (hash ^ pixels[i]) * 16777619u;
    }
    CHECK(lit > 200 && (lit < count*3/5 || media_listed() || media_view()->state == MEDIA_SHOWN));
    if (dump) CHECK(save_frame(name, s->closed));
    printf("LVGL %s %08x\n", name, hash);
    return hash;
}

// OPENFLIP_LANGUAGE=3 saves the frames in that language, and the texts in them
// for scripts/lang.py --fit. The keys still go to screens in English.
// OPENFLIP_LARGE=1 does it in the large text.
static FILE *texts;
static void watch(const char *text, bool cut) { fprintf(texts, "%c%s%c", cut ? '!' : ' ', text, 0); }

unsigned frame(const struct phone *s, const char *name, int64_t now)
{
    if (os_rains(s)) { // Once it has rained on this display, the time is there at once
        os_draw(s, now);
        os_rain_start(now);
    }
    const char *language = getenv("OPENFLIP_LANGUAGE");
    if (language) {
        if (!texts) CHECK((texts = fopen("texts", "w")));
        fprintf(texts, "#%s%c", name, 0);
        lang_use(atoi(language));
        ui_watch = watch;
    }
    int large = setting(SET_large_text);
    if (getenv("OPENFLIP_LARGE")) setting_set(SET_large_text, 1);
    os_draw(s, now);
    setting_set(SET_large_text, large);
    unsigned drawn = hash(s, name);
    // The left softkey says Back where it has nothing else to do, if there is something to go back to.
    const char *left = ui_left();
    if (left && !*left && !s->call && !s->popup && s->app[0] != &guide_app && s->app[0] != &web_app) {
        fprintf(stderr, "%s has a free left softkey\n", name);
        CHECK(false);
    }
    if (language) {
        fflush(texts);
        ui_watch = NULL;
        lang_use(setting(SET_language));
    }
    return drawn;
}

void press(struct phone *s, const char *keys, int64_t now)
{
    for (const char *all = keys; *keys; ++keys) {
        enum handset_key key = *keys == 'u' ? HS_UP : *keys == 'd' ? HS_DOWN : *keys == 'l' ? HS_LEFT :
            *keys == 'r' ? HS_RIGHT : *keys == 'o' ? HS_OK : *keys == 'b' ? HS_BACK : *keys == 'e' ? HS_END :
            *keys == '<' ? HS_LEFT_SOFT : *keys == '>' ? HS_RIGHT_SOFT : *keys == 'c' ? HS_CALL :
            *keys == 'n' ? HS_MESSAGES : *keys == '*' ? HS_STAR : *keys == '#' ? HS_HASH : HS_DIGIT_0 + *keys - '0';
        fake_device_tick(now);
        bool taken = os_key(s, key, now);
        if (!taken) fprintf(stderr, "Key %d of \"%s\" does nothing in %s\n", (int)(keys - all) + 1, all, s->app[0] ? s->app[0]->name : "-");
        CHECK(taken);
        hardware_tick(now);
        now += 400; // Soon enough for the next letter of a key
    }
}

int64_t wait_ms(struct phone *s, int64_t now, int ms)
{
    for (int64_t end = now + ms; now < end;) {
        now += end - now < 100 ? end - now : 100;
        phone_update(now);
        hue_update(now);
        media_update(now, s->closed);
        play_update(now, s->closed);
        mail_update(now);
        spotify_update(now);
        fake_device_tick(now);
        os_tick(s, now);
    }
    return now;
}
// As the keypad does it: once more after a quarter of a second, then thirty times a second
int64_t hold_ms(struct phone *s, enum handset_key arrow, int ms, int64_t now)
{
    int64_t until = now + ms;
    now = wait_ms(s, now, 1);
    ++os_press;
    os_key(s, arrow, now);
    now = wait_ms(s, now, 250);
    for (; now < until; now = wait_ms(s, now, 33)) {
        os_next(s, now);
        os_again = true;
        os_key(s, arrow, now);
        os_again = false;
    }
    os_next(s, now);
    return wait_ms(s, now, 400);
}

bool ring(struct phone *s, const char *number, int64_t now)
{
    fake_phone_ring(number);
    phone_update(now);
    return os_tick(s, now);
}

void end_calls(struct phone *s, int64_t now)
{
    for (int i = 0; i < 9 && s->call; ++i) {
        phone_update(now + i*1000);
        os_tick(s, now + i*1000);
    }
    CHECK(!s->call);
}

static void splash(void)
{
    struct phone s = { .page = SPLASH };
    int age = 0, next, n = 0;
    while ((next = os_splash(age)) < OS_SPLASH_MS) {
        char name[16];
        snprintf(name, sizeof name, "type-%02d", n++);
        if (dump) hash(&s, name);
        CHECK(next > age);
        age = next;
    }
    unsigned lit = hash(&s, "splash"); // The cursor ends lit, as the bootloader draws it.
    os_splash(1200);
    CHECK(hash(&s, "splash-blink") != lit);
}

// The date finds room between Home's softkeys, in every language and both sizes.
static int cuts;
static void count_cuts(const char *text, bool cut) { (void)text; cuts += cut; }
static void home_dates(void)
{
    int theme = setting(SET_theme), language = setting(SET_language);
    cuts = 0;
    ui_watch = count_cuts;
    for (int i = 0; i < lang_count(); ++i) {
        lang_use(lang_number(i));
        for (int big = 0; big < 2; ++big) {
            ui_theme(UI_MATRIX, big);
            for (int day = 0; day < 84; ++day) {
                struct tm t = { .tm_year = 127, .tm_mon = day % 12, .tm_mday = 28, .tm_wday = day % 7 };
                char date[28];
                when_date_text(date, sizeof date, WHEN_DAY, &t);
                ui_begin(false, NULL);
                ui_keys_around("Tools", date, "Notices");
                ui_end();
                if (cuts) printf("%s, %s: %s\n", lang_name(i), big ? "large" : "normal", date);
                CHECK(!cuts);
            }
        }
    }
    ui_watch = NULL;
    lang_use(language);
    ui_theme((enum ui_theme_id)theme, setting(SET_large_text));
}

// Who owns a site is at the end of its name, so that's what stays of a long one.
static char headed[64];
static void keep_title(const char *text, bool cut) { snprintf(headed, sizeof headed, "%s%s", cut ? "!" : "", text); }
static void site_titles(void)
{
    static const char *const sites[] = { "paypal.com", "paypal.com.something.example" };
    int theme = setting(SET_theme);
    for (int i = 0; i < UI_THEMES * 4; ++i) {
        ui_theme((enum ui_theme_id)(i / 4), i & 1);
        ui_begin(false, "Browser");
        ui_watch = keep_title;
        ui_title_site(sites[i >> 1 & 1]);
        ui_watch = NULL;
        ui_end();
        bool caps = strstr(headed, "COM") || strstr(headed, "EXAMPLE");
        if (!(i & 2)) CHECK(!strcmp(headed, caps ? "PAYPAL.COM" : "paypal.com"));
        else CHECK(!strncmp(headed, "...", 3) && headed[3] != '.' && !strcmp(headed + strlen(headed) - 8, caps ? ".EXAMPLE" : ".example"));
    }
    ui_theme((enum ui_theme_id)theme, setting(SET_large_text));
}

// The lit pixels of a number on Home, from 0 for the first one
static int number_lit(int n)
{
    static const int column[] = {2, 10, 22, 30};
    int lit = 0;
    for (int y = 94; y < 222; ++y)
        for (int x = column[n] * 6; x < column[n] * 6 + 42; ++x) lit += (ui_frame()[y * UI_W + x] >> 5 & 63) > 30;
    return lit;
}

static void home(void)
{
    struct phone s = { .page = HOME };
    unsigned still = frame(&s, "home", 1000), rain = frame(&s, "rain", 3442);
    CHECK(os_rains(&s) && still != rain);
    ui_status.missed = 1;
    ui_status.unread = 2;
    CHECK(frame(&s, "home-waiting", 3442) != rain); // Signs in the status bar
    // The moving streams must never run over the line of what goes on.
    live_show(&(struct live_notice){ .tool = "uber", .title = "Driver coming", .text = "AB12 CDE" }, false);
    frame(&s, "home-live", 3442);
    static uint16_t line[LIVE_H * UI_W];
    const uint16_t *at = ui_frame() + (UI_BOTTOM - LIVE_H) * UI_W;
    memcpy(line, at, sizeof line);
    for (int i = 1; i < 60; ++i) os_rain(&s, 3442 + i*OS_RAIN_MS);
    CHECK(!memcmp(line, at, sizeof line));
    live_end("uber");
    s.closed = true;
    ui_status.missed = ui_status.unread = 0;
    frame(&s, "cover-home", 3442);
    s.closed = false;
    // When the phone opens the clock begins dark, and the rain writes the time. The last number drops off just before the minute
    // changes, and the rain writes the next one.
    const int64_t offset = fake_wall_offset, minute = 120000, at_once = minute - 4*OS_RAIN_MS;
    fake_wall_offset = 1798842600000;
    int64_t at_first = minute - 6000;
    s.closed = true;
    os_draw(&s, at_first);
    s.closed = false;
    os_draw(&s, at_first);
    for (int i = 0; i < 4; ++i) CHECK(!number_lit(i));
    for (; at_first < minute - 3000; at_first += OS_RAIN_MS) os_rain(&s, at_first);
    for (int i = 0; i < 4; ++i) CHECK(number_lit(i) > 150);
    int there = number_lit(3);
    for (int64_t now = at_first; now < at_once; now += OS_RAIN_MS) os_rain(&s, now);
    CHECK(number_lit(3) < there/4 && number_lit(0) > 100);
    os_draw(&s, minute);
    for (int64_t now = minute; now < minute + 2000; now += OS_RAIN_MS) os_rain(&s, now);
    CHECK(number_lit(3) > 150);
    os_rain_start(minute + 300000); // Back from a tool it is there at once
    os_draw(&s, minute + 300000);
    for (int i = 0; i < 4; ++i) CHECK(number_lit(i) > 150);
    fake_wall_offset = offset;
    if (!getenv("OPENFLIP_LANGUAGE")) {
        home_dates();
        site_titles();
    }
    setting_set(SET_rain, 0);
    CHECK(!os_rains(&s) && frame(&s, "home-still", 3442) != rain);
    setting_set(SET_rain, 1);

    // The torch works anywhere and leaves the page as it is.
    CHECK(!os_key(&s, HS_SIDE, 4300) && !fake_device.torch);
    CHECK(os_key(&s, HS_TORCH, 5000) && fake_device.torch == 1 && ui_status.torch && s.page == HOME);
    s.closed = true;
    CHECK(os_key(&s, HS_TORCH, 6000) && !fake_device.torch && s.closed);
    s.closed = false;
    CHECK(tool_find("torch") < 0); // So it needs no tool

    // The envelope opens Notices from Home and Tools. In a tool it would lose what isn't saved.
    CHECK(os_key(&s, HS_MESSAGES, 8100) && s.app[0] == &notices_app && !os_key(&s, HS_MESSAGES, 8200));
    CHECK(os_key(&s, HS_END, 8700) && s.page == HOME && os_key(&s, HS_OK, 8800) && s.page == TOOLS);
    CHECK(os_key(&s, HS_MESSAGES, 8900) && s.app[0] == &notices_app && os_key(&s, HS_END, 9400) && s.page == HOME);

    // The right softkey is for the camera while no music plays.
    CHECK(os_key(&s, HS_RIGHT_SOFT, 9500) && s.page == CAMERA && os_key(&s, HS_BACK, 9600) && s.page == HOME);

    // Every shortcut, and back to Home.
    press(&s, "o", 0);
    CHECK(s.page == TOOLS);
    press(&s, "be", 0);
    CHECK(s.page == HOME);
    press(&s, "u", 0);
    CHECK(s.page == APP && s.app[0] == &settings_app);
    press(&s, "b", 0);
    CHECK(s.page == HOME && !s.app[0]);
    home_key_set(HOME_LEFT, "clock");
    press(&s, "l", 0);
    CHECK(s.app[0] == &clock_app);
    press(&s, "e", 0);
    home_key_set(HOME_LEFT, "gone-from-this-build");
    CHECK(!os_key(&s, HS_LEFT, 0) && s.page == HOME);
    home_key_set(HOME_LEFT, "messages");

    press(&s, "09", 5500);
    CHECK(s.page == APP && s.app[0] == &phone_app);
    press(&s, "bbb", 5700);
    CHECK(s.page == HOME);
    press(&s, "c", 5900);
    CHECK(s.app[0] == &phone_app);
    press(&s, "e", 6000);
    puts("OPENFLIP_HANDSET_UI_OK");
}

static void launcher(void)
{
    struct phone s = { .page = HOME };
    int count = tool_count(), listed[TOOLS_MAX];
    CHECK(count > 6 && !tool_at(count) && !tool_at(-1) && tool_find("clock") >= 0 && tool_find("notes") < 0);
    // By name, in each language
    CHECK(tools_listed(listed) == count && listed[0] == tool_find("browser") && listed[count-1] == tool_find("youtube"));
    lang_use(2); // Spanish, where Settings is Ajustes and the camera, Cámara, comes before Contactos
    int at[TOOLS_MAX];
    tools_listed(listed);
    for (int i = 0; i < count; ++i) at[listed[i]] = i;
    CHECK(listed[0] == tool_find("settings") && at[tool_find("camera")] < at[tool_find("contacts")]);
    lang_use(setting(SET_language));
    tools_listed(listed);
    press(&s, "o", 0);
    unsigned first = frame(&s, "tools", 0);
    press(&s, "d", 0);
    CHECK(s.selection == listed[1]);
    frame(&s, "tools-2", 0);
    press(&s, "uu", 0);
    CHECK(s.selection == listed[count-1] && frame(&s, "tools-end", 0) != first);
    press(&s, "dl", 0);
    CHECK(s.page == HOME && s.selection == listed[0]);
    press(&s, "o", 0);
    CHECK(frame(&s, "tools", 0) == first);
    press(&s, "b", 0);

    // A tool keeps running behind the lid and a call, and returns unchanged.
    s.page = TOOLS;
    s.selection = tool_find("clock");
    press(&s, "odo", 0);
    CHECK(s.page == APP && s.app[0] == &timer_app);
    CHECK(os_key(&s, HS_OK, 1000) && os_next(&s, 1000) == 2000);
    CHECK(os_key(&s, HS_CLOSED, 1200) && s.closed && !os_key(&s, HS_OK, 1300));
    CHECK(os_key(&s, HS_OPENED, 1400) && os_next(&s, 1400) == 2000);
    CHECK(os_key(&s, HS_OK, 6000));
    unsigned paused = frame(&s, "before-call", 6000);
    CHECK(ring(&s, "07700 900142", 6050) && s.call == RINGING && fake_alert == ALERT_RING);
    frame(&s, "call-in", 6100);
    s.closed = true;
    frame(&s, "cover-call", 6100);
    s.closed = false;
    CHECK(os_key(&s, HS_OK, 6600) && s.call == CONNECTED && !fake_alert);
    frame(&s, "call", 6600);
    CHECK(os_key(&s, HS_END, 6700));
    end_calls(&s, 6700);
    CHECK(frame(&s, "restored", 6800) == paused);
    press(&s, ">", 7000);
    CHECK(frame(&s, "timer-reset", 7100) != paused);
    press(&s, "<b", 7200);
    CHECK(s.page == TOOLS && !s.app[0]);
    press(&s, "b", 7300);
    CHECK(s.page == HOME);
}

// The owner picks which tools are in the list.
static void own_tools(void)
{
    struct phone s = { .page = HOME };
    int all = tool_count(), listed[TOOLS_MAX], gone = tool_find("calculator");
    CHECK(tools_listed(listed) == all);
    press(&s, "udddodo", 0);
    frame(&s, "settings-tools", 0);
    CHECK(!tool_listed(gone) && tools_listed(listed) == all - 1);
    press(&s, "eo", 1000);
    frame(&s, "tools-fewer", 1000);
    press(&s, "do", 1000);
    CHECK(s.app[0] == &calendar_app);
    // It still opens when something asks for it. From Home, Tools starts at the top.
    CHECK(os_open(&s, gone, 2000) && s.selection == gone);
    press(&s, "eo", 2000);
    CHECK(s.page == TOOLS && s.selection < 0);
    // A digit goes to the next name with one of its letters.
    press(&s, "eo", 3000);
    press(&s, "6", 3000);
    CHECK(s.selection == tool_find("mail"));
    press(&s, "6", 3000);
    CHECK(s.selection == tool_find("maps"));
    press(&s, "66", 3000); // Messages, and around
    CHECK(s.selection == tool_find("mail"));
    CHECK(!os_key(&s, HS_DIGIT_0, 3000));
    char saved[TOOLS_MAX][16];
    CHECK(store_load("tools", saved, sizeof saved) == (int)sizeof saved && !strcmp(saved[0], "calculator"));
    for (int i = 0; i < all; ++i) tool_list(i, false);
    CHECK(tools_listed(listed) == 3 && listed[0] == tool_find("messages") && listed[2] == tool_find("settings"));
    for (int i = 0; i < all; ++i) tool_list(i, true);
    CHECK(tools_listed(listed) == all);
    press(&s, "e", 4000);
}

// Web tools start with a screen of their own, and only claim the host while
// they are open.
static void web(void)
{
    static const char *const ids[] = { "maps", "uber", "wikipedia", "youtube", "claude", "browser" };
    struct phone s = { .page = TOOLS };
    for (int i = 0; i < (int)(sizeof ids / sizeof *ids); ++i) {
        s.selection = tool_find(ids[i]);
        CHECK(s.selection >= 0 && !web_intent(&s).open);
        press(&s, "o", 0);
        CHECK(web_intent(&s).open && web_intent(&s).shown == !i && web_intent(&s).tool == tool_at(s.selection)->web);
        char name[24];
        snprintf(name, sizeof name, "web-%s", ids[i]);
        frame(&s, name, 0);
        press(&s, "b", 0);
        CHECK(s.page == TOOLS && !web_intent(&s).open);
    }
    press(&s, "o5", 0);
    frame(&s, "web-entry", 0);
    // Signs for the softkeys, as a map has them
    ui_begin(false, "Maps");
    ui_icon((UI_W - 36)/2, 130, UI_L, UI_ICON_MAP, UI_ACCENT);
    ui_keys("-", "Places", "+");
    ui_end();
    hash(&s, "web-keys");
    press(&s, "o", 0);
    CHECK(web_intent(&s).shown);
    frame(&s, "web-opening", 0);
    CHECK(web_app_message("qp", 2, 0));
    frame(&s, "web-location", 0);   // a site asks where the phone is
    press(&s, "b", 0);
    static const char file[] = "qd412000 application/pdf\nBoarding pass\nhttps://www.example.org/", part[] = "g180 412";
    CHECK(web_app_message(file, sizeof file - 1, 0));
    frame(&s, "web-file-question", 0);
    press(&s, "o", 0);
    CHECK(web_app_message(part, sizeof part - 1, 0) && web_intent(&s).stays);
    frame(&s, "web-file", 0);
    CHECK(web_app_message("g-1", 3, 0) && !web_intent(&s).stays);
    frame(&s, "web-file-full", 0);
    CHECK(web_app_message("g-2", 3, 0));
    frame(&s, "web-file-failed", 0);
    press(&s, "b5o", 0);            // It was the page itself, so that is gone. Opened again:
    CHECK(web_intent(&s).shown);
    s.closed = true;
    CHECK(web_intent(&s).open && !web_intent(&s).shown);
    s.closed = false;
    ring(&s, "", 0);
    CHECK(!web_intent(&s).shown);
    os_key(&s, HS_END, 10000);
    end_calls(&s, 10000);
    s.locked = true;
    CHECK(!web_intent(&s).shown);
    s.locked = false;
    CHECK(web_intent(&s).shown);
    press(&s, "bb", 0);
    CHECK(s.page == TOOLS && !web_intent(&s).open);
    // End, still held after it ended a call over the page, asks about the power. The page never covers that.
    press(&s, "o5o", 11000);
    CHECK(web_intent(&s).shown && os_key(&s, HS_POWER, 13000) && s.leaving && !web_intent(&s).open);
    press(&s, "b", 13100);
    CHECK(s.page == HOME && !s.leaving);
    puts("OPENFLIP_WEB_TOOLS_OK");
}

// An answer comes at the second look.
static void look_up(struct phone *s, int64_t now)
{
    CHECK(os_next(s, now) == now + 200 && os_next(s, now + 200) == now + 200);
}

// Uber's start screen goes to places that the owner has been to, and keeps them
// for Maps as well.
static void places(void)
{
    struct device_position here = { .latitude = 51.508, .longitude = -0.1276, .accuracy = 20, .time = wall_clock(0) / 1000 };
    struct phone s = { .page = TOOLS, .selection = tool_find("uber") };
    press(&s, "o", 0);
    frame(&s, "web-uber-in", 0);    // nobody is signed in yet
    press(&s, "o", 0);
    CHECK(web_intent(&s).shown && web_app_message("c1", 2, 0));
    frame(&s, "web-check", 95000);
    web_app_message("c0", 2, 0);
    press(&s, "b", 0);
    CHECK(web_app_message("i1", 2, 0));
    press(&s, "do", 0);             // Home, which isn't set yet
    press(&s, "43", 1000);
    frame(&s, "lookup-words", 1000);
    press(&s, "o", 3000);
    frame(&s, "lookup-wait", 3000);
    look_up(&s, 3000);
    fake_device_place(&here);
    frame(&s, "lookup-places", 4000);
    press(&s, "do", 4000);
    CHECK(s.app[0] == &web_app && !web_intent(&s).shown && spot_at(SPOT_HOME) && !strcmp(spot_at(SPOT_HOME)->name, "National Gallery"));
    press(&s, "u8o", 5000);         // a letter starts the search at once
    look_up(&s, 7000);
    press(&s, "o", 8000);
    // Where from and where to, with rides one press away. Back from those is here again.
    CHECK(!web_intent(&s).shown && !strcmp(spot_at(SPOT_LAST)->name, "Trafalgar Square"));
    frame(&s, "web-uber-trip", 8000);
    press(&s, "o", 8000);
    CHECK(web_intent(&s).shown);
    press(&s, "b", 9000);
    CHECK(s.app[0] == &web_app && !web_intent(&s).shown);
    // Another start: the first row is a name, and after where the phone is come the owner's places.
    press(&s, "do", 9000);
    frame(&s, "lookup-start", 9000);
    press(&s, "do", 9000);
    frame(&s, "web-uber-trip-home", 9000);
    press(&s, "b", 9000);
    CHECK(s.app[0] == &web_app && !web_intent(&s).shown);
    frame(&s, "web-uber-own", 9000);
    press(&s, "oo", 10000);         // Home is the first row that is set
    CHECK(web_intent(&s).shown && !spot_at(SPOT_LAST + 1));
    press(&s, "bb>", 11000);
    frame(&s, "web-uber-options", 11000);
    press(&s, "do", 12000);         // Remove
    CHECK(!spot_at(SPOT_HOME) && spot_at(SPOT_LAST));
    press(&s, "b", 13000);
    CHECK(s.page == TOOLS);

    // Maps: what is near, and what to do there. None of it waits for the map.
    s.selection = tool_find("maps");
    press(&s, "oo", 14000);
    CHECK(s.app[0] == &web_app && !web_intent(&s).shown);
    frame(&s, "web-maps-places", 14000);
    press(&s, "do", 15000);
    frame(&s, "lookup-near", 15000);
    press(&s, "do", 16000);
    look_up(&s, 16500);
    press(&s, "o", 17000);
    frame(&s, "spot", 17000);
    press(&s, "<", 17000);
    frame(&s, "lookup-near-found", 17000);
    press(&s, "bbb", 17000);
    CHECK(web_intent(&s).shown);
    press(&s, "b", 18000);
    CHECK(s.page == TOOLS);

    // Wikipedia keeps the articles that were opened.
    s.selection = tool_find("wikipedia");
    press(&s, "o5o", 16000);
    look_up(&s, 18000);
    frame(&s, "lookup-articles", 18000);
    press(&s, "dob", 19000);
    frame(&s, "web-wikipedia-own", 20000);
    press(&s, "udo", 21000);
    CHECK(web_intent(&s).shown);
    press(&s, "bb", 22000);

    // No connection, and then one.
    s.selection = tool_find("uber");
    press(&s, "o2o", 30000);
    fake_find(false);
    look_up(&s, 32000);
    frame(&s, "lookup-failed", 32000);
    fake_find(true);
    press(&s, "o", 33000);
    look_up(&s, 33000);
    press(&s, "b<b", 34000);
    here.time -= 3600;              // too old to say what is near
    fake_device_place(&here);
    s.selection = tool_find("maps");
    spots_forget();
    press(&s, "oodddo", 40000);
    press(&s, "o", 42000);
    CHECK(os_next(&s, 42000) == 42200);
    frame(&s, "lookup-where", 42000);
    CHECK(os_next(&s, 90000) == 90000);
    frame(&s, "lookup-lost", 90000);
    // So look near another place. That one is found without it, and its region is the clock's.
    press(&s, "oo8o", 90000);
    look_up(&s, 92000);
    press(&s, "o", 93000);
    look_up(&s, 93000);
    frame(&s, "lookup-near-place", 93400);
    // The way there needs a start as well.
    press(&s, "odo", 94000);
    CHECK(!web_intent(&s).shown);
    frame(&s, "lookup-start-lost", 94000);
    press(&s, "o8o", 94000);
    look_up(&s, 96000);
    press(&s, "do", 97000);
    CHECK(web_intent(&s).shown);
    press(&s, "bb", 98000);
    fake_device_place(NULL);
    spots_forget();
    CHECK(s.page == TOOLS);
    puts("OPENFLIP_PLACES_OK");
}

static void power(void)
{
    struct phone s = { .page = HOME };
    press(&s, "oee", 0); // Pressed, it only goes Home.
    CHECK(s.page == HOME && !s.leaving);
    press(&s, "o", 1000);
    CHECK(s.page == TOOLS && os_key(&s, HS_END, 1100) && os_key(&s, HS_POWER, 4100) && s.leaving);
    frame(&s, "power", 4200);
    CHECK(!os_rains(&s) && !os_typing(&s) && !os_key(&s, HS_RIGHT_SOFT, 4300) && !os_key(&s, HS_DIGIT_1, 4300) && s.leaving);
    press(&s, "b", 4400);
    CHECK(!s.leaving && !os_power && s.page == HOME);
    // The key itself and the lid cancel too.
    CHECK(os_key(&s, HS_POWER, 6000) && os_key(&s, HS_END, 6100) && !s.leaving);
    CHECK(os_key(&s, HS_POWER, 7000) && os_key(&s, HS_CLOSED, 7100) && !s.leaving && os_key(&s, HS_OPENED, 7200));
    // In front of the lock, and not during a call
    s.locked = true;
    CHECK(os_key(&s, HS_POWER, 8000) && s.leaving && s.locked);
    press(&s, "b", 8100);
    CHECK(!s.leaving && s.locked);
    s.locked = false;
    // OK must never be for the camera below, when End only ended a call over it.
    s.page = CAMERA;
    CHECK(os_key(&s, HS_POWER, 8500) && s.leaving && s.page == HOME);
    press(&s, "b", 8600);
    CHECK(os_key(&s, HS_POWER, 9000));
    press(&s, "do", 9100);
    CHECK(os_power == OS_POWER_OFF);
    os_power = OS_STAY_ON;
    CHECK(os_key(&s, HS_POWER, 10000));
    press(&s, "o", 10100);
    CHECK(os_power == OS_RESTART && !s.leaving);
    os_power = OS_STAY_ON;
    puts("OPENFLIP_POWER_OK");
}

static void lock(void)
{
    struct phone s = { .page = HOME };
    setting_set(SET_guided, 1);
    os_wake(&s);
    CHECK(!s.locked && s.page == HOME);
    CHECK(!lock_set("123") && !lock_enabled() && lock_set("2468") && lock_enabled());
    s.page = TOOLS;
    s.selection = tool_find("clock");
    press(&s, "odo", 0);
    CHECK(os_key(&s, HS_CLOSED, 100) && !s.locked && os_key(&s, HS_OPENED, 200) && s.locked);
    frame(&s, "lock", 200);
    press(&s, "13", 300);
    frame(&s, "lock-pin", 300);
    // The app behind the lock neither draws, types nor gets a key.
    CHECK(s.app[0] == &timer_app && !os_typing(&s) && !os_rains(&s));
    press(&s, "57", 400);
    CHECK(s.locked);
    frame(&s, "lock-wrong", 1000);
    press(&s, "2468", 1000);
    CHECK(!s.locked && s.page == APP);
    // Five wrong PINs start a wait, also for the right one.
    CHECK(os_key(&s, HS_CLOSED, 4000) && os_key(&s, HS_OPENED, 4001) && s.locked);
    for (int i = 0; i < 5; ++i) press(&s, "1111", 5000 + i*2000);
    frame(&s, "lock-wait", 15000);
    CHECK(!os_key(&s, HS_DIGIT_2, 15000) && s.locked && lock_next(15000) != APP_IDLE);
    press(&s, "2468", 45000);
    CHECK(!s.locked);
    setting_set(SET_lock_after, 1);
    CHECK(os_key(&s, HS_CLOSED, 50000) && os_key(&s, HS_OPENED, 109000) && !s.locked);
    CHECK(os_key(&s, HS_CLOSED, 110000) && os_key(&s, HS_OPENED, 170000) && s.locked);
    setting_set(SET_lock_after, 0);
    lock_clear();
    CHECK(!lock_enabled());
    puts("OPENFLIP_LOCK_OK");
}

static void preferences(void)
{
    struct phone s = { .page = HOME };
    // A theme shows while the owner moves over it. Back and End return to the old one.
    press(&s, "uddoo", 0);
    press(&s, "d", 3000);
    CHECK(setting(SET_theme) == 1);
    press(&s, "b", 3500);
    CHECK(setting(SET_theme) == 0);
    press(&s, "oude", 4000);
    CHECK(setting(SET_theme) == 0 && s.page == HOME);
    // Right away in the list, and kept after a restart.
    press(&s, "uddodo", 7000);
    CHECK(setting(SET_large_text) == 1);
    frame(&s, "settings-display", 9500);
    settings_load();
    CHECK(setting(SET_large_text) == 1);
    press(&s, "oe", 10000);
    // The hotspot makes its own password before it is first used.
    press(&s, "uodddo", 12000);
    frame(&s, "settings-hotspot", 15000);
    CHECK(strlen(setting_text(TEXT_hotspot_password)) == 10);
    press(&s, "uo", 16000);
    frame(&s, "settings-join", 17000);
    press(&s, "e", 18000);
    // The phone service keeps the radio, mobile data and data abroad.
    struct phone_status cell;
    struct phone_apn apn;
    press(&s, "uodo", 18500);
    phone_status(&cell);
    CHECK(cell.data == PHONE_DATA_OFF);
    press(&s, "do", 18600); // Needs mobile data
    phone_apn(&apn);
    CHECK(!apn.roaming);
    press(&s, "uodo", 18700);
    phone_status(&cell);
    phone_apn(&apn);
    CHECK(cell.data == PHONE_DATA_ON && apn.roaming);
    // The hotspot takes the Wi-Fi radio, with the name and password from its page.
    press(&s, "doo", 18750);
    wait_ms(&s, 19600, 2000);
    char name[33], password[64];
    CHECK(device_hotspot_read(os_device, name, password) && !strcmp(name, "OpenFlip") &&
          !strcmp(password, setting_text(TEXT_hotspot_password)));
    CHECK(os_hardware.hotspot == DEVICE_ON && os_hardware.wifi == DEVICE_OFF);
    frame(&s, "settings-sharing", 21600);
    press(&s, "ob", 21600);
    CHECK(os_hardware.hotspot == DEVICE_OFF);
    press(&s, "dddo", 22500);
    phone_status(&cell);
    frame(&s, "settings-flight", 23800);
    CHECK(!cell.radio && ui_status.flight);
    press(&s, "oe", 24000);
    phone_status(&cell);
    CHECK(cell.radio);
    frame(&s, "home-radio", 25000);
    CHECK(!ui_status.flight);
    // Set a PIN, mistype the repeat once, then remove it again.
    press(&s, "udddddoo1234o1235o", 20000);
    CHECK(!lock_enabled());
    press(&s, "1234o1234o", 30000);
    CHECK(lock_enabled());
    frame(&s, "settings-lock", 36000);
    press(&s, "uo1234o", 40000);
    CHECK(!lock_enabled());
    press(&s, "e", 45000);
    CHECK(wall_clock(0) != 0 && setting_find("theme") == SET_theme && setting_find("none") < 0);
    settings_reset();
    puts("OPENFLIP_SETTINGS_OK");
}

// Time and date in the owner's city, with its summer time.
static void local_times(void)
{
    static const struct { int64_t utc; const char *city, *clock, *date; } at[] = {
        { 1798842600, "London", "22:30", "Fri 01 Jan" }, { 1798842600, "Berlin", "23:30", "Fri 01 Jan" },
        { 1798842600, "Auckland", "11:30", "Sat 02 Jan" }, { 1798842600, "New York", "17:30", "Fri 01 Jan" },
        { 1806195540, "London", "00:59", "Sun 28 Mar" }, { 1806195600, "London", "02:00", "Sun 28 Mar" },
        { 1814398200, "London", "00:30", "Thu 01 Jul" }, { 1824944400, "London", "01:00", "Sun 31 Oct" },
        { 1824940800, "London", "01:00", "Sun 31 Oct" },
    };
    int64_t offset = fake_wall_offset;
    char text[28];
    // A new phone is in London, in summer too.
    zone_set("UTC0", "UTC");
    os_init();
    fake_wall_offset = 1814398200000;
    clock_text(text, sizeof text, 0);
    CHECK(!strcmp(text, "00:30"));
    for (size_t i = 0; i < sizeof at / sizeof *at; ++i) {
        int id = 0;
        while (id < 511 && strcmp(home_zone_city(id), at[i].city)) ++id;
        setting_set(SET_time_zone, id);
        fake_wall_offset = at[i].utc * 1000;
        clock_text(text, sizeof text, 0);
        CHECK(!strcmp(text, at[i].clock));
        date_text(text, sizeof text, 0);
        CHECK(!strcmp(text, at[i].date));
    }
    fake_wall_offset = offset;
    settings_reset();
    puts("OPENFLIP_LOCAL_TIME_OK");
}

static void writing(void)
{
    char text[16] = "";
    struct ui_editor e;
    ui_editor_open(&e, text, sizeof text);
    // One capital, then # switches between small letters and capitals only.
    static const struct { enum handset_key key; enum ui_mode mode; } steps[] = {
        { HS_DIGIT_2, UI_ABC_ONCE }, { HS_DIGIT_3, UI_LOWER }, { HS_HASH, UI_UPPER }, { HS_DIGIT_4, UI_UPPER },
        { HS_HASH, UI_LOWER }, { HS_DIGIT_5, UI_LOWER }, { HS_HASH, UI_UPPER }, { HS_HASH, UI_LOWER }, { HS_HOLD_6, UI_LOWER },
    };
    for (size_t i = 0; i < sizeof steps / sizeof *steps; ++i) {
        CHECK(ui_editor_key(&e, steps[i].key, (int64_t)i * 1000) == UI_EDIT_CHANGED && e.mode == steps[i].mode);
    }
    CHECK(!strcmp(text, "AdGj6") && ui_editor_holds(&e));
    // A press within half a second gives the next letter, and a later one a new letter.
    ui_editor_open(&e, text, sizeof text);
    *text = e.cursor = 0;
    ui_editor_key(&e, HS_DIGIT_2, 0);
    ui_editor_key(&e, HS_DIGIT_2, KEY_TAP_MS - 1);
    ui_editor_key(&e, HS_DIGIT_2, 2*KEY_TAP_MS - 1);
    CHECK(!strcmp(text, "b") && e.pending == HS_DIGIT_2 && ui_editor_due(&e) == 3*KEY_TAP_MS - 1);
    // Another key doesn't wait, and a space is there at once.
    ui_editor_key(&e, HS_DIGIT_0, 1000);
    ui_editor_key(&e, HS_DIGIT_0, 1100);
    CHECK(!strcmp(text, "ba  ") && !e.pending);
    // A held key gives its digit instead of the letter that its press wrote.
    ui_editor_key(&e, HS_HOLD_0, 1550);
    ui_editor_key(&e, HS_DIGIT_3, 2000);
    ui_editor_key(&e, HS_HOLD_3, 2450);
    CHECK(!strcmp(text, "ba 03") && !e.pending);
    ui_editor_key(&e, HS_DIGIT_3, 3000);
    ui_editor_key(&e, HS_DIGIT_3, 3200);
    ui_editor_key(&e, HS_HOLD_3, 3650); // The first press was a letter of its own
    CHECK(!strcmp(text, "ba 03d3"));
    ui_editor_key(&e, HS_DIGIT_4, 4000);
    ui_editor_tick(&e, 4500);
    ui_editor_key(&e, HS_HOLD_4, 4500); // A slow redraw settled it before the hold arrived
    CHECK(!strcmp(text, "ba 03d34"));
    e.digits = true;
    ui_editor_key(&e, HS_DIGIT_5, 5000);
    CHECK(ui_editor_key(&e, HS_HOLD_5, 5450) == UI_EDIT_IGNORED && !strcmp(text, "ba 03d345"));
    // The letters of a language come before those of others, and before the digit.
    static const struct { const char *language, *letters; } own[] = {
        { "de", "abc\u00e42" }, { "pl", "abc\u0105\u01072" }, { "fr", "abc\u00e0\u00e2" }, { "en", "abc2" }
    };
    for (size_t i = 0; i < sizeof own / sizeof *own; ++i) {
        for (int k = 0; k < lang_count(); ++k) {
            lang_use(lang_number(k));
            if (!strcmp(lang_code(), own[i].language)) break;
        }
        for (const char *c = own[i].letters, *end; *c; c = end) {
            end = c + 1;
            while ((*end & 0xc0) == 0x80) ++end;
            *text = 0;
            ui_editor_open(&e, text, sizeof text);
            e.mode = UI_LOWER;
            int64_t now = 10000;
            for (const char *d = own[i].letters; d <= c; ++d) if ((*d & 0xc0) != 0x80) ui_editor_key(&e, HS_DIGIT_2, now += 100);
            ui_editor_tick(&e, now + KEY_TAP_MS);
            CHECK(strlen(text) == (size_t)(end - c) && !memcmp(text, c, (size_t)(end - c)));
        }
    }
    lang_use(setting(SET_language));
    puts("OPENFLIP_WRITING_OK");
}

// Keys as in press(), with no wait between them
static void fast(struct ui_editor *e, const char *keys)
{
    static const char names[] = "udlrb#*<>";
    static const enum handset_key codes[] = { HS_UP, HS_DOWN, HS_LEFT, HS_RIGHT, HS_BACK, HS_HASH, HS_STAR, HS_LEFT_SOFT, HS_RIGHT_SOFT };
    static int64_t at;
    for (at += 1000; *keys; ++keys, at += 50) {
        const char *name = strchr(names, *keys);
        ui_editor_key(e, name ? codes[name - names] : (enum handset_key)(HS_DIGIT_0 + *keys - '0'), at);
    }
}

// One press for each letter. This runs after words_test(), which learns "home".
static void predict(void)
{
    static const struct { const char *keys, *text; } cases[] = {
        { "435560967531", "Hello world." },       // A capital starts it, and nothing waits
        { "43556102255011", "Hello. Call ," },    // So does the next sentence
        { "843#0843#0843", "The THE the" },       // # is for the letters that follow
        { "435#56", "HelLO" },
        { "4663d0", "Gone " },                    // Down is the next word, and it comes first from then on
        { "4663r843", "Gonethe" },                // Right ends a word without a space
        { "4663l1", "Gon.e" },
        { "4817", "It's" }, { "366180", "Don't " },
        { "4355bb5560", "Hello " },               // Delete takes one letter off
        { "4663u22r666r0", "Bo " },               // Up spells it
        { "26", "Bo" },                          // and that was kept
    };
    char text[96];
    struct ui_editor e;
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        *text = 0;
        ui_editor_open(&e, text, sizeof text);
        e.multiline = e.predict = true;
        fast(&e, cases[i].keys);
        ui_editor_tick(&e, INT64_MAX);
        CHECK(!strcmp(text, cases[i].text));
    }
    // A full text takes no more words.
    ui_editor_open(&e, strcpy(text, "abc"), 6);
    e.multiline = e.predict = true;
    fast(&e, "46630");
    CHECK(e.error);
    ui_editor_tick(&e, INT64_MAX);
    CHECK(!strcmp(text, "abc ") && !*e.keys);

    // In a message, Up and Down change the word and not the line.
    struct phone s = { .page = HOME };
    int64_t now = wait_ms(&s, 1000, 100);
    setting_set(SET_predict, 1);
    os_open(&s, tool_find("messages"), now);
    press(&s, ">", now);
    press(&s, "07700900555", now);
    press(&s, "o", now += 1000);
    press(&s, "633802808430227", now += 1000);
    frame(&s, "predict", now);
    press(&s, "d", now);
    frame(&s, "predict-next", now);
    press(&s, "09244", now);
    frame(&s, "predict-unknown", now);
    press(&s, "u", now);
    frame(&s, "predict-spell", now);
    press(&s, "9999r22r444", now);
    frame(&s, "predict-spelling", now);
    press(&s, "<", now);
    char saved[PHONE_TEXT];
    phone_draft("07700900555", saved);
    CHECK(!strncmp(saved, "Meet at the bar zbi", 19) && words_match("924", 0, saved, sizeof saved) && !strcmp(saved, "zbi"));
    press(&s, "e", now);
    setting_set(SET_predict, 0);
    puts("OPENFLIP_PREDICT_OK");
}

// The first start, from the language to Home
static void first_start(void)
{
    struct phone s = { .page = HOME };
    settings_reset();
    os_device = fake_device_start();
    device_wifi_forget(os_device, "Home");
    phone_radio(false);
    int64_t now = wait_ms(&s, 1000, 100);
    os_wake(&s);
    frame(&s, "guide-language", now);
    press(&s, "d", now);
    frame(&s, "guide-german", now);
    CHECK(!strcmp(T("Back"), "Zur\u00fcck"));
    press(&s, "u>", now);
    frame(&s, "guide-mobile", now);
    press(&s, "c1", now); // A call is possible all the time. It comes back here.
    os_key(&s, HS_END, now);
    press(&s, "o", now + 3000);
    frame(&s, "guide-wifi", now);
    press(&s, "oddd", now);
    frame(&s, "guide-networks", now);
    press(&s, "o12345678o", now);
    now = wait_ms(&s, now + 5000, 2000); // Joined, it goes back by itself
    frame(&s, "guide-wifi-on", now);
    press(&s, ">", now);
    frame(&s, "guide-city", now);
    press(&s, "o", now);
    frame(&s, "guide-cities", now);
    press(&s, "dob>", now);
    frame(&s, "guide-city-chosen", now);
    press(&s, ">", now);
    frame(&s, "guide-pin", now);
    press(&s, "o", now);
    frame(&s, "guide-new-pin", now);
    press(&s, "1234", now);
    frame(&s, "guide-pin-typed", now);
    press(&s, "o1234o", now);
    frame(&s, "guide-ready", now);
    os_key(&s, HS_END, now); // Not over yet
    CHECK(lock_enabled() && !setting(SET_guided));
    press(&s, ">", now);
    CHECK(setting(SET_guided) && s.page == HOME);
    lock_clear();
    settings_reset();
    // The right softkey alone leads through it, and changes nothing.
    phone_radio(false);
    os_wake(&s);
    press(&s, ">>>>>", now);
    CHECK(!setting(SET_guided) && s.page != HOME);
    press(&s, ">", now);
    struct phone_status line;
    phone_status(&line);
    CHECK(setting(SET_guided) && s.page == HOME && !line.radio && !lock_enabled());
    phone_radio(true);
    settings_reset();
    puts("OPENFLIP_GUIDE_OK");
}

// The second row of Wi-Fi reads a QR code. It asks before it joins.
static void scan_wifi(struct phone *s, int64_t now)
{
    static const struct { const char *code, *name; bool secured; } codes[] = {
        { "WIFI:T:WPA;S:Upstairs;P:synthetic1;;", "Upstairs", true },
        { "WIFI:T:nopass;S:Library guest;P:;;", "Library guest", false },
        { "WIFI:S:Caf\u00e9;P:synthetic1;H:true;;", "Caf\u00e9", true }, // A hidden one
        { "WIFI:T:WPA2-EAP;S:Office;P:synthetic1;;", NULL, false },
        { "WIFI:T:WPA;S:Caf\xe9;P:synthetic1;;", NULL, false },
        { "WIFI:T:WPA;S:Upstairs;P:short;;", NULL, false },
        { "https://example.invalid/", NULL, false },
    };
    press(s, "uuo", now);
    CHECK(wifi_scanning() && frame(s, "wifi-scan", now));
    press(s, "b", now);
    CHECK(!wifi_scanning() && s->page == APP);
    wifi_scanned(codes[0].code, strlen(codes[0].code)); // Too late
    for (size_t i = 0; i < sizeof codes / sizeof *codes; ++i) {
        char was[33];
        press(s, "o", now);
        CHECK(wifi_scanning());
        snprintf(was, sizeof was, "%s", fake_device.wifi_name);
        wifi_scanned(codes[i].code, strlen(codes[i].code));
        CHECK(!wifi_scanning() && !strcmp(fake_device.wifi_name, was)); // Not before the owner says so
        frame(s, i == 0 ? "wifi-code" : i == 3 ? "wifi-code-login" : i == 4 ? "wifi-code-name" : i == 5 ? "wifi-code-password" : "wifi-code-other", now);
        if (!codes[i].name) {
            press(s, "o", now);
            CHECK(wifi_scanning());
            press(s, "b", now);
            continue;
        }
        press(s, "<", now);
        CHECK(wifi_scanning());
        wifi_scanned(codes[i].code, strlen(codes[i].code));
        press(s, "o", now);
        CHECK(fake_device.wifi == DEVICE_JOINING && !strcmp(fake_device.wifi_name, codes[i].name));
        now = wait_ms(s, now, 2000);
        CHECK(os_hardware.wifi == (i < 2 ? DEVICE_ONLINE : DEVICE_FAILED)); // The third isn't there
        os_draw(s, now);
        press(s, i < 2 ? "u" : "", now);
    }
    press(s, "o", now);
    wifi_scanned(NULL, 0);
    frame(s, "wifi-no-camera", now);
    press(s, "b", now);
    device_wifi_forget(os_device, "Library guest");
    device_wifi_forget(os_device, "Upstairs");
}

// Camera reads codes too. A line says what one is, and the right softkey opens it.
// A network asks the same as above, and turns Wi-Fi on for it.
static void camera_codes(void)
{
    static const char code[] = "WIFI:T:WPA;S:Upstairs;P:synthetic1;;", link[] = "https://example.invalid/menu?table=12",
                      login[] = "WIFI:T:WPA2-EAP;S:Office;P:synthetic1;;";
    struct phone s = { .page = TOOLS };
    int64_t now = wait_ms(&s, 1000, 100);
    CHECK(tool_find("qr") < 0 && os_open(&s, tool_find("camera"), now) && s.page == CAMERA);
    s.camera = VIEW_LIVE;
    unsigned plain = frame(&s, "camera", now);
    CHECK(os_note_top() == UI_BOTTOM && !os_key(&s, HS_RIGHT_SOFT, now)); // Nothing to open

    // The line stays while the code is in view and a moment longer, so that a hand may move.
    CHECK(os_camera_code(&s, link, sizeof link - 1, now) && frame(&s, "camera-code", now) != plain && os_note_top() < UI_BOTTOM);
    CHECK(!os_camera_code(&s, link, sizeof link - 1, now + 2000) && os_due(now + 2000) == now + 4500);
    now = wait_ms(&s, now + 2000, 2400);
    CHECK(frame(&s, "camera", now) != plain);
    now = wait_ms(&s, now, 200);
    CHECK(frame(&s, "camera", now) == plain && !os_key(&s, HS_RIGHT_SOFT, now));

    // Its text has a page, which stays. Back goes to the camera and from there to Tools.
    CHECK(os_camera_code(&s, link, sizeof link - 1, now));
    press(&s, ">", now);
    now = wait_ms(&s, now, 10000);
    CHECK(s.page == QR_TEXT && !os_camera_code(&s, code, sizeof code - 1, now));
    frame(&s, "camera-code-text", now);
    press(&s, "b", now);
    now = wait_ms(&s, now, 100);
    CHECK(s.page == CAMERA && frame(&s, "camera", now) == plain);

    // So does the code in a picture that was kept, until the next one.
    CHECK(os_camera_code(&s, link, sizeof link - 1, now));
    s.camera = VIEW_REVIEW;
    now = wait_ms(&s, now, 10000);
    frame(&s, "camera-kept-code", now);
    CHECK(os_note_top() < UI_BOTTOM);
    s.camera = VIEW_LIVE;
    now = wait_ms(&s, now, 100);
    CHECK(frame(&s, "camera", now) == plain);

    // What isn't plain text only says so. The longest text has room, in large letters too.
    char most[225];
    memset(most, 'W', sizeof most);
    CHECK(os_camera_code(&s, most, sizeof most, now) && !os_key(&s, HS_RIGHT_SOFT, now));
    frame(&s, "camera-code-other", now);
    CHECK(os_camera_code(&s, "a\0b", 3, now) && !os_key(&s, HS_RIGHT_SOFT, now));
    CHECK(os_camera_code(&s, most, sizeof most - 1, now));
    press(&s, ">", now);
    frame(&s, "camera-code-long", now);
    setting_set(SET_large_text, 1);
    frame(&s, "camera-code-long-large", now);
    setting_set(SET_large_text, 0);
    press(&s, "b", now);

    // The volume lies over the line and goes again by itself.
    now = wait_ms(&s, now, 3000);
    CHECK(os_key(&s, HS_VOLUME_UP, now) && frame(&s, "camera", now) != plain);
    now = wait_ms(&s, now, 2000);
    CHECK(frame(&s, "camera", now) == plain);

    CHECK(os_camera_code(&s, login, sizeof login - 1, now));
    frame(&s, "camera-code-login", now);
    press(&s, ">", now);
    CHECK(s.page == APP && !wifi_scanning());
    press(&s, "o", now); // Scan again
    CHECK(s.page == CAMERA);
    CHECK(os_camera_code(&s, code, sizeof code - 1, now));
    frame(&s, "camera-code-wifi", now);
    press(&s, ">b", now);
    CHECK(s.page == CAMERA && fake_device.wifi != DEVICE_JOINING);
    now = wait_ms(&s, now, 3000);
    // Flight mode and the hotspot come first.
    static const enum device_radio first[] = { DEVICE_FLIGHT, DEVICE_HOTSPOT };
    CHECK(os_camera_code(&s, code, sizeof code - 1, now));
    press(&s, ">", now);
    for (int i = 0; i < 2; ++i) {
        radio_set(first[i], true);
        now = wait_ms(&s, now, 2000);
        press(&s, "o", now);
        CHECK(fake_device.wifi == DEVICE_OFF);
        frame(&s, i ? "wifi-code-hotspot" : "wifi-code-flight", now);
        radio_set(first[i], false);
        now = wait_ms(&s, now, 5000);
    }
    radio_set(DEVICE_WIFI, false);
    now = wait_ms(&s, now, 2000);
    CHECK(os_hardware.wifi == DEVICE_OFF);
    press(&s, "o", now);
    CHECK(fake_device.radio[DEVICE_WIFI] == 1);
    frame(&s, "wifi-starting", now);
    for (int i = 0; i < 50; ++i) {
        now = wait_ms(&s, now, 100);
        os_next(&s, now);
    }
    CHECK(os_hardware.wifi == DEVICE_ONLINE && !strcmp(os_hardware.wifi_name, "Upstairs"));
    press(&s, "bb", now); // The camera, then Tools
    CHECK(s.page == TOOLS);
    device_wifi_forget(os_device, "Upstairs");
    device_wifi_join(os_device, "Home", NULL);
    wait_ms(&s, now, 2000);
}

static void networks(void)
{
    struct phone s = { .page = HOME };
    // Without the service there is no radio, and nothing to change.
    os_device = NULL;
    int64_t now = wait_ms(&s, 1000, 100);
    press(&s, "uooo", now);
    CHECK(s.app[0] == &wifi_app && !radio_on(DEVICE_WIFI) && !strcmp(wifi_tag(), "Off"));
    frame(&s, "wifi-missing", now + 1300);
    os_device = fake_device_start();
    now = wait_ms(&s, now + 5000, 100);
    CHECK(!strcmp(wifi_tag(), "Home"));
    press(&s, "ddd", now);
    frame(&s, "wifi", now);
    // A wrong password can be corrected. The right one connects.
    press(&s, "o", now);
    for (int i = 0; i < 8; ++i) CHECK(os_key(&s, HS_HOLD_0, now));
    frame(&s, "wifi-password", now);
    press(&s, "o", now);
    CHECK(fake_device.wifi == DEVICE_JOINING && !strcmp(fake_device.wifi_name, "Upstairs"));
    now = wait_ms(&s, now, 2000);
    CHECK(os_hardware.wifi == DEVICE_WRONG_PASSWORD);
    frame(&s, "wifi-wrong", now);
    press(&s, "o", now);
    CHECK(os_key(&s, HS_HOLD_1, now + 500));
    press(&s, "o", now + 600);
    now = wait_ms(&s, now + 600, 2000);
    CHECK(os_hardware.wifi == DEVICE_ONLINE && !strcmp(wifi_tag(), "Upstairs"));
    // The selection went up with it. Forget asks first.
    os_draw(&s, now);
    press(&s, ">", now);
    frame(&s, "wifi-forget", now);
    press(&s, "b>o", now);
    now = wait_ms(&s, now + 2000, 100);
    struct device_wifi list[8];
    CHECK(device_wifi_list(os_device, list, 8) == 5 && !list[0].joined && !strcmp(list[0].name, "Home"));
    scan_wifi(&s, now);
    press(&s, "uo", now);
    now = wait_ms(&s, now + 2000, 100);
    CHECK(!radio_on(DEVICE_WIFI) && !strcmp(wifi_tag(), "Off"));
    frame(&s, "wifi-off", now);
    press(&s, "o", now);

    // Bluetooth finds a speaker while its page is open, pairs and forgets it.
    press(&s, "bddddo", now);
    CHECK(s.app[0] == &bluetooth_app && !strcmp(bluetooth_tag(), "On"));
    os_draw(&s, now + 3000);
    now = wait_ms(&s, now + 3000, 2000);
    press(&s, "do", now);
    now = wait_ms(&s, now, 2000);
    CHECK(!strcmp(bluetooth_tag(), "Headphones"));
    press(&s, "ddo", now);
    frame(&s, "bluetooth", now + 1200);
    now = wait_ms(&s, now + 1200, 2000);
    struct device_bluetooth peers[8];
    CHECK(device_bluetooth_list(os_device, peers, 8) == 4 && peers[2].paired && peers[2].connected);
    press(&s, ">", now);
    frame(&s, "bluetooth-forget", now);
    press(&s, "o", now);
    CHECK(device_bluetooth_list(os_device, peers, 8) == 4 && !peers[2].paired);

    // One tunnel. Forgotten, there is only the way to add one from the card.
    press(&s, "bdo", now + 1000);
    CHECK(s.app[0] == &vpn_app && !strcmp(vpn_tag(), "Off"));
    press(&s, "o", now + 3000);
    now = wait_ms(&s, now + 3000, 100);
    CHECK(!strcmp(vpn_tag(), "Connecting"));
    now = wait_ms(&s, now, 2000);
    CHECK(!strcmp(vpn_tag(), "Home"));
    frame(&s, "vpn", now);
    press(&s, ">", now);
    frame(&s, "vpn-forget", now);
    press(&s, "o", now);
    now = wait_ms(&s, now + 1000, 100);
    CHECK(!strcmp(vpn_tag(), "Off"));
    frame(&s, "vpn-none", now);
    fake_card = false;
    press(&s, "o", now);
    frame(&s, "vpn-no-files", now);
    fake_card = true;
    press(&s, "bo", now);
    frame(&s, "vpn-files", now); // The printer's file isn't among them
    press(&s, "do", now);
    now = wait_ms(&s, now + 1000, 100);
    struct device_vpn vpn[4];
    CHECK(device_vpn_list(os_device, vpn, 4) == 1 && !strcmp(vpn[0].name, "wg-UK-3") && !vpn[0].on);
    frame(&s, "vpn-added", now);

    // Flight mode stops all radios, and the switch says so.
    press(&s, "bdo", now + 1000);
    now = wait_ms(&s, now + 3000, 100);
    CHECK(radio_on(DEVICE_FLIGHT) && !strcmp(wifi_tag(), "Off") && !strcmp(bluetooth_tag(), "Off"));
    frame(&s, "flight", now);
    press(&s, "uuuuuuoo", now);
    frame(&s, "wifi-flight", now + 2900);
    CHECK(radio_on(DEVICE_WIFI));
    press(&s, "bddddddo", now + 8000);
    now = wait_ms(&s, now + 12000, 2000);
    CHECK(!radio_on(DEVICE_FLIGHT) && !strcmp(wifi_tag(), "Home"));
    press(&s, "e", now);
    CHECK(ui_status.wifi > 0);

    camera_codes();
    now += 30000;

    // Before the device service answers, the battery is unknown, not empty.
    struct device_state known = fake_device;
    fake_device = DEVICE_STATE_UNKNOWN;
    now = wait_ms(&s, now, 100);
    CHECK(frame(&s, "status-unknown", now) && ui_status.battery < 0 && ui_status.wifi < 0 && !ui_status.flight);
    phone_radio(false);
    now = wait_ms(&s, now, 100);
    os_draw(&s, now);
    CHECK(ui_status.flight);
    // The service knows better. Joined Wi-Fi shows whatever the modem does.
    fake_device = known;
    now = wait_ms(&s, now, 100);
    os_draw(&s, now);
    CHECK(!ui_status.flight && ui_status.wifi > 0);
    phone_radio(true);
    now = wait_ms(&s, now, 100);

    // The phone says when it turns off by itself, and what it's doing.
    fake_device.battery_empty = 1;
    now = wait_ms(&s, now, 100);
    frame(&s, "battery-empty", now);
    fake_device.battery_empty = 0;
    now = wait_ms(&s, now, 100);
    os_power = OS_RESTART;
    frame(&s, "restarting", now);
    os_power = OS_STAY_ON;
    puts("OPENFLIP_NETWORKS_OK");
}

static void updates(void)
{
    struct phone s = { .page = HOME };
    // Without the service nothing happens. With it, each OK is the next step.
    press(&s, "uu" "oddo", 0);
    CHECK(!os_update.known);
    fake_update_start("1.0.0");
    press(&s, "o", 3000);
    CHECK(!os_update.automatic);
    press(&s, "ouo", 3200);
    CHECK(os_update.automatic && os_update.state == UPDATE_CHECKING);
    fake_update_tick(6000);
    CHECK(os_update.state == UPDATE_AVAILABLE);
    press(&s, "o", 7000);
    fake_update_tick(10000);
    frame(&s, "settings-update", 10000);
    press(&s, "o", 10100); // Nothing to do meanwhile
    CHECK(os_update.state == UPDATE_DOWNLOADING && os_update.progress == 50);
    fake_update_tick(20000);
    fake_update_tick(30000);
    CHECK(os_update.state == UPDATE_READY && !os_power);
    press(&s, "e", 31000);
    frame(&s, "home-update", 32000);
    // Never without asking first.
    press(&s, "uu" "odo", 33000);
    frame(&s, "settings-restart", 35000);
    CHECK(!os_power);
    press(&s, "b", 36000);
    CHECK(!os_power);
    press(&s, "oo", 37000);
    CHECK(os_power == OS_RESTART);
    os_power = OS_STAY_ON;
    os_update = (struct update_snapshot){0};
    os_update_send = NULL;
    settings_reset();
    puts("OPENFLIP_UPDATE_UI_OK");
}

// Any key at any moment, and every screen that it leads to must draw.
static void monkey(int steps)
{
    struct phone s = { .page = HOME };
    unsigned random = 20270101;
    int64_t now = 200000000;
    for (int i = 0; i < steps; ++i) {
        random = random * 1103515245 + 12345;
        unsigned dice = random >> 16 & 1023;
        enum handset_key key = dice < 220 ? HS_DOWN : dice < 330 ? HS_UP : dice < 620 ? HS_OK : dice < 680 ? HS_RIGHT :
            dice < 720 ? HS_LEFT : dice < 750 ? HS_RIGHT_SOFT : dice < 780 ? HS_LEFT_SOFT : HS_NONE + dice % (HS_HOLD_9 + 1);
        hue_update(now);
        os_key(&s, key, now);
        if (dice == 1023) ring(&s, "07700 900142", now);
        os_power = OS_STAY_ON;
        now += dice * 3;
        if (os_next(&s, now) <= now || i % 4 == 0) os_draw(&s, now);
        CHECK(s.selection >= -1 && s.selection < tool_count());
        if (s.locked) lock_clear(), s.locked = false;
    }
    CHECK(lv_mem_test() == LV_RESULT_OK);
    os_leave_apps(&s);
    settings_reset();
    puts("OPENFLIP_MONKEY_OK");
}

static void themes(void)
{
    static const char *const names[] = { "home", "one-bit", "minimal" };
    struct phone s = { .page = HOME, .selection = tool_find("calendar") };
    unsigned before = 0;
    for (int i = 0; i < UI_THEMES; ++i) {
        char name[32];
        setting_set(SET_theme, i);
        unsigned now = frame(&s, names[i], 1000);
        CHECK(now != before);
        before = now;
        s.page = TOOLS;
        snprintf(name, sizeof name, "%s-tools", names[i]);
        frame(&s, name, 1000);
        s.page = HOME;
        s.closed = true;
        snprintf(name, sizeof name, "cover-%s", names[i]);
        frame(&s, name, 1000);
        s.closed = false;
    }
    setting_set(SET_theme, 0);
}

void os_test(bool frames)
{
    dump = frames;
    fake_phone_start(0);
    os_device = fake_device_start();
    hardware_tick(0);
    splash();
    home();
    launcher();
    own_tools();
    web();
    places();
    power();
    lock();
    preferences();
    local_times();
    writing();
    networks();
    updates();
    notices_test();
    wake_test();
    alarms_test();
    timer_test();
    clock_test();
    calculator_test();
    calendar_test();
    calls_test();
    messages_test();
    hue_test();
    mail_test();
    spotify_test();
    if (media_test) media_test();
    cellular_test();
    trains_test();
    if (track_test && media_test) track_test();
    zone_hint_test();
    words_test();
    predict();
    first_start();
    themes();
    monkey(4000);
    struct phone s = { .page = PROBE };
    frame(&s, "probe", 0);
    CHECK(lv_mem_test() == LV_RESULT_OK);
    puts("OPENFLIP_LVGL_OK");
}
