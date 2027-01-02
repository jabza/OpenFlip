#!/bin/sh
# Succeeds if the kernel refuses writes to the phone's own storage. The modem's
# storage service asks before it starts in a RAM test.
locked=1
for disk in "${OPENFLIP_BLOCK:-/sys/block}"/mmcblk[0-9]; do
    [ "$(cat "$disk/device/type" 2>/dev/null)" = MMC ] || continue
    [ "$(cat "$disk/ro")" = 1 ] || { echo "$disk can be written"; exit 1; }
    locked=0
done
exit $locked
