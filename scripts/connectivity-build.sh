#!/usr/bin/env bash
# Only Buildroot package targets. Never run target programs or create an image.
set -euo pipefail
fail() { echo "Connectivity build: $*" >&2; exit 1; }
export PATH=/usr/local/bin:/usr/bin:/bin LC_ALL=C PYTHONDONTWRITEBYTECODE=1
repo=$(cd "$(dirname "$0")/.." && pwd -P)
volume=/mnt/wsl/openflip-build
bash "$repo/scripts/check-build-volume.sh"
export WORK="$volume/work"
br="$WORK/buildroot-2026.11"
[[ $(realpath -e "$br") == "$br" ]] || fail 'wrong source tree'
grep -Fxq 'export BR2_VERSION := 2026.11' "$br/Makefile" || fail 'wrong Buildroot version'
case "${1:-}" in
    --build)
        [[ $# == 1 ]] || fail 'build takes no extra arguments'
        stage=$(mktemp -d "$volume/connectivity.XXXXXXXX")
        echo "CONNECTIVITY_OUT $stage" ;;
    --check|--resume)
        [[ $# == 2 && $2 =~ ^$volume/connectivity\.[a-zA-Z0-9_]{8}$ &&
           -d $2 && $(realpath -e "$2") == "$2" && $(stat -c %u:%a "$2") == "$(id -u):700" &&
           $(stat -c %d "$2") == "$(stat -c %d "$volume")" ]] || fail 'invalid output path'
        stage=$2 ;;
    *) fail 'use --build, --resume DIR or --check DIR' ;;
esac
cd "$stage"
exec 9<.
flock -n 9 || fail 'build already active'
inputs=(Config.in external.desc external.mk configs/openflip_defconfig
        board/nokia-beatles/connectivity.fragment scripts/check-config.py scripts/connectivity-config.sh)
unset "${!BR2_@}" MAKEFLAGS MAKEOVERRIDES MAKEFILES KCONFIG_CONFIG KBUILD_OUTPUT HOST_DIR TARGET_DIR
export BR2_DL_DIR="$stage/dl" TMPDIR="$stage/tmp" XDG_CACHE_HOME="$stage/cache"
out="$stage/output"
ext="$stage/openflip"
if [[ $1 == --build ]]; then
    mkdir "$TMPDIR" "$ext" "$out" "$BR2_DL_DIR"
    for input in "${inputs[@]}"; do
        [[ -f $repo/$input && $(realpath -e "$repo/$input") == "$repo/$input" ]] || fail 'unexpected input'
        install -D -m 0644 "$repo/$input" "$ext/$input"
    done
    (cd "$ext"; sha256sum "${inputs[@]}") > inputs.sha256
    chmod 0755 "$ext/scripts/connectivity-config.sh"
    # Independent archive copies, never hardlink a shared download.
    rsync -rt --exclude='*.lock' --exclude='.*' "$WORK/dl/" "$BR2_DL_DIR/"
fi
for path in "$TMPDIR" "$ext" "$out" "$BR2_DL_DIR"; do
    [[ -d $path && $(realpath -e "$path") == "$path" ]] || fail 'unexpected build path'
done
(cd "$ext"; sha256sum "${inputs[@]}") | cmp - inputs.sha256
(cd "$repo"; sha256sum "${inputs[@]}") | cmp - inputs.sha256
prefix="$WORK/tools/usr"
if [[ -x $prefix/bin/m4 ]]; then
    triplet=$(gcc -dumpmachine)
    export PATH="$prefix/bin:$PATH" M4="$prefix/bin/m4" BISON_PKGDATADIR="$prefix/share/bison"
    export LD_LIBRARY_PATH="$prefix/lib/$triplet"
    export HOSTCFLAGS="-I$prefix/include -I$prefix/include/$triplet"
    export HOSTLDFLAGS="-L$prefix/lib/$triplet"
fi
build=(make -s -C "$br" O="$out" BR2_EXTERNAL="$ext" BR2_JLEVEL=3)
if [[ $1 == --build ]]; then
    bash "$ext/scripts/connectivity-config.sh" --defconfig > profile.defconfig
    "${build[@]}" BR2_DEFCONFIG="$stage/profile.defconfig" defconfig
    sha256sum profile.defconfig output/.config > profile.sha256
fi
sha256sum profile.defconfig output/.config | cmp - profile.sha256
python3 "$ext/scripts/check-config.py" profile.defconfig "$out/.config"
if [[ $1 != --check ]]; then
    packages=(wireless-regdb iw wpa_supplicant qrtr modem-manager)
    "${build[@]}" -k "${packages[@]/%/-source}" libnl-source libgudev-source libqmi-source libqrtr-glib-source \
        2>&1 | tee -a source.log
    "${build[@]}" "${packages[@]}" 2>&1 | tee -a build.log
fi
sha256sum profile.defconfig output/.config | cmp - profile.sha256
target="$out/target"
[[ -d $target && $(realpath -e "$target") == "$target" ]] || fail 'wrong package target'
guard() {
    BASE_DIR="$out" TARGET_DIR="$target" BR2_CONFIG="$out/.config" BR2_VERSION=2026.11 \
        bash "$ext/scripts/connectivity-config.sh" "$target"
}
if [[ $1 != --check ]]; then guard; fi
units=(ModemManager.service dbus-org.freedesktop.ModemManager1.service \
        wpa_supplicant.service wpa_supplicant@.service wpa_supplicant-nl80211@.service \
        wpa_supplicant-wired@.service dbus-fi.w1.wpa_supplicant1.service)
preset="$target/etc/systemd/system-preset/00-openflip-connectivity.preset"
cmp -s "$preset" <(printf 'disable %s\n' "${units[@]}") || fail 'missing disable preset'
for unit in "${units[@]}"; do
    [[ $(readlink "$target/etc/systemd/system/$unit") == /dev/null ]] || fail "missing mask for $unit"
done
for path in "$target/etc/wpa_supplicant.conf" "$target/usr/bin/"{rmtfs,qrtr-ns} \
        "$target/usr/share/dbus-1/system-services/"{org.freedesktop.ModemManager1,fi.w1.wpa_supplicant1}.service \
        "$out/images/"*; do
    [[ ! -e $path && ! -L $path ]] || fail "unexpected output $path"
done
# All files the hook could create or remove have just been checked. Its
# idempotent second pass also rejects extra firmware, units and launchers.
if [[ $1 == --check ]]; then guard; fi
python3 -B - "$target" "$out/host/bin/arm-linux-readelf" <<'PY'
import os, re, subprocess, sys
from pathlib import Path

target = Path(sys.argv[1])
lib = target/'usr/lib'
for file in (lib/'udev/rules.d/77-mm-qcom-soc.rules', target/'etc/dbus-1/system.d/org.freedesktop.ModemManager1.conf'):
    if not file.is_file() or not file.stat().st_size or file.resolve() != file:
        sys.exit('missing package data ' + file.name)
bins = 'ModemManager mmcli qmicli qrtr-lookup qrtr-cfg iw wpa_supplicant wpa_cli'.split()
tools = [target/'usr/bin'/name for name in bins]
plugin = lib/'ModemManager/libmm-plugin-qcom-soc.so'
for path in tools + [plugin]:
    if not path.is_file() or path.resolve() != path or (path in tools and not os.access(path, os.X_OK)):
        sys.exit('missing ARM artifact ' + path.name)
    elf = subprocess.check_output([sys.argv[2], '-hWd', path], text=True)
    if not ('ELF32' in elf and re.search(r'Machine:\s+ARM', elf) and 'hard-float ABI' in elf):
        sys.exit('wrong ARM ABI ' + path.name)
    needed = re.findall(r'Shared library: \[([^]]+)\]', elf)
    if not needed or any(not (lib/name).is_file() or not (lib/name).resolve().is_relative_to(lib) for name in needed):
        sys.exit('missing shared library for ' + path.name)
    if path.name == 'ModemManager' and not ('libqmi-glib.so' in elf and 'libqrtr-glib.so' in elf):
        sys.exit('missing cellular backends')
print('ARM hard float', len(tools), 'executables, bytes', sum(path.stat().st_size for path in tools))
PY
echo "OPENFLIP_CONNECTIVITY_BUILD_OK $stage"
