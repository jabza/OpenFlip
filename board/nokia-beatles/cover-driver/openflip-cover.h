/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef OPENFLIP_COVER_ABI_H
#define OPENFLIP_COVER_ABI_H

#include <linux/ioctl.h>
#include <linux/types.h>

/* Experimental local ABI. One write is one tightly packed RGB565 LE frame. */
#define OPENFLIP_COVER_ABI 1
#define OPENFLIP_COVER_SIDE 240
#define OPENFLIP_COVER_BYTES (OPENFLIP_COVER_SIDE * OPENFLIP_COVER_SIDE * 2)
#define OPENFLIP_COVER_RGB565 0x36314752U /* DRM_FORMAT_RGB565 */

struct openflip_cover_caps {
	__u32 version, width, height, fourcc, frame_bytes;
};

#define OPENFLIP_COVER_GET_CAPS _IOR('O', 0x71, struct openflip_cover_caps)
#define OPENFLIP_COVER_SLEEP _IO('O', 0x72)

#endif
