#include "app.h"
#include "settings.h"
#include "ui.h"

static struct ui_list list = { .count = UI_THEMES };
static enum app_action key(enum handset_key k, int64_t now)
{
    (void)now;
    if (ui_list_key(&list, k)) return APP_DRAW;
    if (k == HS_OK) { setting_set(SET_theme, list.selected); return APP_DRAW; }
    return k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT ? APP_BACK : APP_IGNORED;
}
static void row(int i, struct ui_row *out, void *ctx)
{
    (void)ctx;
    out->text = ui_theme_name(i);
    out->mark = setting(SET_theme) == i ? UI_CHOSEN : UI_NOT_CHOSEN;
}
static void draw(int64_t now)
{
    (void)now;
    ui_list_draw(&list, 1, row, 0);
    ui_keys("Back", "Choose", 0);
}
const struct app settings_app = { .name = "Settings", .key = key, .draw = draw };
