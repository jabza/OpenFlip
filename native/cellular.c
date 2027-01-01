#include "cellular.h"
#include "phone/phone.h"
#include "platform.h"

static struct { bool known, radio, data; } last; // What the service said before
static bool showing; // A setting follows the service. That's no wish of the owner.

void cellular_setting(enum setting id, int value)
{
    if (settings_loading) last.known = false; // Look again at what is true
    if (showing || !last.known) return;
    struct phone_apn apn;
    if (id == SET_flight || id == SET_cellular) phone_radio(setting(SET_cellular) && !setting(SET_flight));
    else if (id == SET_mobile_data) phone_data(value);
    else if (id == SET_roaming && phone_apn(&apn)) {
        apn.roaming = value;
        phone_apn_save(&apn);
    }
}

static void show(enum setting id, int value)
{
    showing = true;
    setting_set(id, value);
    showing = false;
}

// Only when the service says something new. Its answer to a change in Settings
// takes a moment, and until then the old state must not undo that change.
static bool follow(void)
{
    struct phone_status s;
    struct phone_apn apn;
    phone_status(&s);
    bool first = s.known && !last.known, data = s.data != PHONE_DATA_OFF;
    bool radio_news = s.known && (first || s.radio != last.radio), data_news = s.known && (first || data != last.data);
    last.known = s.known;
    last.radio = s.radio;
    last.data = data;
    if (radio_news && s.radio) {
        show(SET_flight, 0);
        show(SET_cellular, 1);
    } else if (radio_news && !setting(SET_flight)) show(SET_cellular, 0);
    if (data_news) show(SET_mobile_data, data);
    if (first && phone_apn(&apn)) show(SET_roaming, apn.roaming);
    return radio_news || data_news;
}

// The network tells whole seconds, and some of them late. So a clock that's a
// little ahead is never turned back.
static bool set_clock(int64_t now)
{
    enum { BEHIND = 2000, AHEAD = 10000, FRESH = 12*3600*1000 };
    static const int64_t year_2026 = 1767225600000, year_2100 = 4102444800000;
    struct phone_time t;
    if (!setting(SET_time_auto) || !phone_time(&t) || t.age > FRESH || t.wall < year_2026 || t.wall >= year_2100) return false;
    enum clock_state state = clock_state();
    int64_t off = t.wall - wall_clock(now);
    if (state == CLOCK_EXACT || (state == CLOCK_SET && off <= BEHIND && off >= -AHEAD)) return false;
    return clock_set(t.wall);
}

bool cellular_tick(int64_t now)
{
    bool followed = follow();
    return set_clock(now) || followed;
}
