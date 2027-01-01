#ifndef OPENFLIP_COVER_H
#define OPENFLIP_COVER_H

#include <stdint.h>

/* Optional Beatles single-panel DT only. After blanking the main frame, stop
 * all other fb0 access until cover_close(). Open verifies a closed lid and
 * leaves both screens dark. The caller owns the wake timeout and lid events.
 * A failed draw calls for immediate cover_close(), then repaint the main UI
 * on reopening the lid. Pass a full 240 x 240 RGB565 frame, or NULL to sleep. */
int cover_open(void);
int cover_draw(const uint16_t *pixels);
void cover_close(void);

#endif
