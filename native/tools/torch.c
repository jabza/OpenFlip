// The light without the key. It stays on after Back, and a sign shows that.
#include "lang.h"
#include "os.h"
#include <stddef.h>

static void open_torch(int64_t now)
{
    (void)now;
    os_torch(true);
}

static enum app_action key(enum handset_key k, int64_t now)
{
    (void)now;
    if (k == HS_OK) {
        os_torch(!ui_status.torch);
        return APP_DRAW;
    }
    return k == HS_BACK || k == HS_LEFT || k == HS_LEFT_SOFT ? APP_BACK : APP_IGNORED;
}

static void draw(int64_t now)
{
    (void)now;
    if (os_hardware.torch < 0) {
        ui_empty(UI_ICON_TORCH, "Not available yet", NULL);
        ui_keys("Back", NULL, NULL);
        return;
    }
    ui_empty(UI_ICON_TORCH, ui_status.torch ? "On|light" : "Off|light", T("Hold the side button to switch it from anywhere, even with the phone closed."));
    ui_keys("Back", ui_status.torch ? "Turn off" : "Turn on", NULL);
}

const struct app torch_app = { .name = N_("Torch"), .open = open_torch, .key = key, .draw = draw };
