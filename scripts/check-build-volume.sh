#!/usr/bin/env bash
# Keep the absolute SDK paths stable on both storage layouts.
set -euo pipefail
volume=/mnt/wsl/openflip-build
local_dir=/srv/openflip-build
check_mount() {
    [[ $(id -u) != 0 && $(realpath -e "$volume") == "$volume" &&
       $(stat -c %u "$volume") == "$(id -u)" ]] || return 1
    [[ $(findmnt -nr -M "$volume" -o FSTYPE | sort -u) == ext4 ]] || return 1
    if [[ -e $local_dir || -L $local_dir ]]; then
        # A stale legacy disk must never win over the migrated tree.
        [[ $(realpath -e "$local_dir") == "$local_dir" && $volume -ef $local_dir &&
           $(stat -c %d "$local_dir") == "$(stat -c %d /)" &&
           $(findmnt -nr -M "$volume" -o FSROOT | sort -u) == "$local_dir" ]]
    else
        [[ $(findmnt -nr -M "$volume" -o LABEL) == OPENFLIP_BUILD ]]
    fi
}
check_mount || { echo 'Expected the verified OpenFlip ext4 build mount. Run dev-volume.ps1 prepare.' >&2; exit 1; }
