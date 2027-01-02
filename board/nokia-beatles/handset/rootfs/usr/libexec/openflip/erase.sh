#!/bin/sh
# "Erase everything" in Settings. openflip-device leaves a mark and restarts, and
# this runs before any program that keeps something. The mark goes last. So if the
# power fails, the next start erases the rest.
set -eu
var=${1:-/var}
mark=$var/lib/openflip/factory-reset
[ -f "$mark" ] && [ ! -L "$mark" ] || exit 0

# Everything in this folder but these names, hidden files too.
empty() {
    folder=$1
    shift
    [ -d "$folder" ] && [ ! -L "$folder" ] || return 0
    for entry in "$folder"/* "$folder"/.[!.]* "$folder"/..?*; do
        [ -e "$entry" ] || [ -L "$entry" ] || continue
        for name; do [ "${entry##*/}" != "$name" ] || continue 2; done
        rm -rf -- "$entry"
    done
}

# Which system starts, and a release that was fetched, aren't the owner's.
empty "$var/lib" openflip rauc openflip-update
for folder in cache log spool tmp; do empty "$var/$folder"; done
# The video chip's firmware came from the phone itself and exists only once. The
# early start has just drawn a new machine-id.
empty "$var/lib/openflip" factory-reset firmware machine-id
sync
# What was there can no longer be read from the chip, if the kernel and the
# chip can do that.
fstrim "$var" 2>/dev/null || true
rm -- "$mark"
sync
