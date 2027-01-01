/* Compile on a host without a phone, kernel headers or the panel firmware. */
#include "../board/nokia-beatles/cover-driver/openflip-cover.h"

_Static_assert(sizeof(struct openflip_cover_caps) == 20, "fixed-size ABI");
_Static_assert(_IOC_SIZE(OPENFLIP_COVER_GET_CAPS) == 20, "no pointers in caps");
_Static_assert(_IOC_DIR(OPENFLIP_COVER_GET_CAPS) == _IOC_READ, "read only");
_Static_assert(_IOC_SIZE(OPENFLIP_COVER_SLEEP) == 0, "sleep is parameterless");
_Static_assert(OPENFLIP_COVER_BYTES == 115200, "one packed frame");
_Static_assert(OPENFLIP_COVER_RGB565 ==
               ('R' | ('G' << 8) | ('1' << 16) | ('6' << 24)), "DRM fourcc");

int main(void) { return 0; }
