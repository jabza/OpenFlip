#ifndef OPENFLIP_COVER_H
#define OPENFLIP_COVER_H

#include <stdint.h>

/* Single-threaded Nokia Beatles cover. Build cover.c with
 * -DOPENFLIP_COVER_DRIVER=1 for the exclusive kernel endpoint. Omitting
 * the flag keeps the diagnostic backend. Neither build can switch at runtime.
 *
 * Draw the main framebuffer black before the first draw here, and leave it alone
 * until cover_close(). Call cover_open() before that with the driver, so that the
 * shared light stays off until the cover has its picture, and after it without.
 * The driver checks the lid on the first draw and while lit. The shell still
 * owns lid events and the six-second wake interval. Pass one complete 240x240
 * RGB565 frame or NULL to sleep. A draw after sleep starts a fresh wake.
 * On any error close immediately. Repaint the main UI on lid-open. */
int cover_open(void);
int cover_draw(const uint16_t *pixels);
void cover_close(void);

#endif
