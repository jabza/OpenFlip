// Who is calling, or the number being typed, read at arm's length. The kit's
// largest letters are the bold ones of large text, so use those here whatever
// the owner chose for everything else.
#pragma once
#include "settings.h"
#include "ui.h"

static inline void big_text(bool on) { ui_theme(setting(SET_theme), on || setting(SET_large_text)); }

// Centred, on two lines if it has to be. Returns the y below it.
static inline int big_para(int y, enum ui_tone tone, const char *text)
{
    int w = UI_W - 2*UI_PAD;
    big_text(true);
    bool fits = ui_para_height(w, UI_BOLD, text) <= 2*ui_height(UI_BOLD) + 2;
    y = (fits ? ui_para : ui_text)(UI_PAD, y, w, UI_CENTRE, UI_BOLD, tone, text);
    big_text(false);
    return y;
}
