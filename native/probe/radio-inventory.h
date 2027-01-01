#ifndef OPENFLIP_RADIO_INVENTORY_H
#define OPENFLIP_RADIO_INVENTORY_H

#include <stddef.h>

enum radio_fs {
    RADIO_OK, RADIO_DEVICE, RADIO_UNCLEAN, RADIO_MOUNT, RADIO_METADATA,
    RADIO_CLEANUP, RADIO_ISOLATION
};
enum radio_mdt {
    MDT_COVERED, MDT_ABSENT, MDT_INVALID, MDT_INCOMPLETE, MDT_SKIPPED
};

/* Call only in early init after the TA-1168 storage scan reports MATCH.
 * disk is the validated base name, e.g. mmcblk0. */
#ifdef OPENFLIP_WIFI
#if defined(OPENFLIP_RADIO_INVENTORY) || defined(OPENFLIP_FIRMWARE_COPY)
#error "Use a separate RAM profile for Wi-Fi firmware"
#endif
/* Stage only the device's WCNSS image and calibration in the initramfs.
 * The caller must leave WCNSS unloaded unless this function returns zero.
 * No data or names from factory filesystems are returned or printed. */
struct wifi_stage { unsigned image_fs, calibration_fs, metadata, nv_present; };
int wifi_prepare_firmware(const char *disk, struct wifi_stage *stage);
#else
/* Supply a 128-byte buffer. Returns bytes excluding NUL, or -1 on an
 * unusable output buffer.
 *
 * OPENFLIP_RADIO modem_fs persist_fs mba modem_status need found
 *                wcnss_status need found nv
 * One line of ten unsigned decimal values and a trailing LF.
 * mba bits: 1 = mba.mbn, 2 = mba.b00. nv: 1 = nonempty WLAN NV file.
 * Counts cover file-backed, loadable segments only. Presence is not a
 * firmware authentication result. Ignore data from a failed filesystem.
 */
int radio_inventory(const char *disk, char *out, size_t size);
#endif

#endif
