#!/bin/sh
# Starts the video decoder when somebody first opens the browser, or a video in Files. Without it, or
# when something here fails, the processor decodes films as before.
#
# Its firmware is the phone's own. The installer saves it, as KaiOS keeps it where
# OpenFlip goes. Until then it's still there, so take a copy.
#
# The mark is there while the driver starts. Found again later, the phone hung, and
# this system doesn't try any more.
set -eu
umask 077
firmware=${OPENFLIP_VIDEO_FIRMWARE:-/var/lib/openflip/firmware/venus.mbn}
mark=${OPENFLIP_VIDEO_MARK:-/var/lib/openflip/video}
kaios=${OPENFLIP_VIDEO_KAIOS:-/dev/factory/system}
run=${OPENFLIP_VIDEO_RUN:-/run/openflip-video}
release=${OPENFLIP_VIDEO_RELEASE:-/etc/os-release}

system=$(sed -n 's/^BUILD_ID=//p' "$release")
if [ -e "$mark" ]; then
    if [ "$(cat "$mark")" = "${system:=none}" ]; then
        echo "web-video: the decoder stays off, it hung this phone" >&2
        exit 0
    fi
    rm -f "$mark"
fi

if [ ! -s "$firmware" ]; then
    if [ ! -e "$kaios" ]; then exit 0; fi
    mkdir -p "$run" "${firmware%/*}"
    # "noload" writes nothing back from an unfinished journal.
    mount -t ext4 -o ro,noload,nosuid,nodev,noexec "$kaios" "$run" 2>/dev/null || exit 0
    if cp "$run/etc/firmware/venus.mbn" "$firmware.new" 2>/dev/null; then
        sync
        mv "$firmware.new" "$firmware"
    fi
    umount "$run"
    if [ ! -s "$firmware" ]; then exit 0; fi
fi

echo "${system:-none}" > "$mark"
sync
# It brings a device for the decoder, and udev loads that one's driver.
if modprobe venus_core; then udevadm settle -t 5 || :; fi
rm -f "$mark"
