#!/usr/bin/env bash
# Validate the offline TA-1168 profile, or guard a future isolated target.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd -P)
work=${WORK:-"$HOME/.cache/openflip"}
br="$work/buildroot-2026.11"
base="$root/configs/openflip_defconfig"
fragment="$root/board/nokia-beatles/connectivity.fragment"
units=(ModemManager.service dbus-org.freedesktop.ModemManager1.service
       wpa_supplicant.service wpa_supplicant@.service wpa_supplicant-nl80211@.service
       wpa_supplicant-wired@.service dbus-fi.w1.wpa_supplicant1.service)
bus=(org.freedesktop.ModemManager1.service fi.w1.wpa_supplicant1.service)

fail() { echo "OpenFlip connectivity: $*" >&2; exit 1; }

check_config() {
    local config=$1 symbol hook
    hook=$(grep '^BR2_ROOTFS_POST_BUILD_SCRIPT=' "$base")
    grep -Fxq "${hook%\"}"' $(BR2_EXTERNAL_OPENFLIP_PATH)/scripts/connectivity-config.sh"' "$config" ||
        fail 'base post-build hook changed'
    python3 "$root/scripts/check-config.py" "$fragment" "$config" || return 1
    for symbol in arm cortex_a7 ARM_EABIHF INIT_SYSTEMD USE_MMU USE_WCHAR TOOLCHAIN_HAS_THREADS \
        TOOLCHAIN_HEADERS_AT_LEAST_4_15 SHARED_LIBS PACKAGE_SYSTEMD PACKAGE_HAS_UDEV \
        PACKAGE_DBUS PACKAGE_LIBGLIB2 PACKAGE_LIBGUDEV PACKAGE_MODEM_MANAGER_LIBQMI \
        PACKAGE_LIBQMI PACKAGE_LIBQRTR_GLIB PACKAGE_LIBNL PACKAGE_WPA_SUPPLICANT_CTRL_IFACE; do
        grep -Fxq "BR2_$symbol=y" "$config" || fail "missing $symbol"
    done
    if grep -Eq '^BR2_PACKAGE_(SYSTEMD_NETWORKD|SYSTEMD_RESOLVED|LIBMBIM|POLKIT)=y$' "$config"; then
        fail 'unexpected IP manager, MBIM or authorization change'
    fi
}

guard() {
    local target=$1 dir name file masks preset sample dbus vendor
    [[ ${BR2_VERSION:-} == 2026.11 && -n ${BASE_DIR:-} && $BASE_DIR != / &&
       $target == "$BASE_DIR/target" && $target == "${TARGET_DIR:-}" &&
       ${BR2_CONFIG:-} == "$BASE_DIR/.config" && -d $target &&
       $(realpath -e "$target") == "$target" ]] || fail 'expected an isolated Buildroot target'
    check_config "$BR2_CONFIG"
    masks="$target/etc/systemd/system"
    preset="$target/etc/systemd/system-preset/00-openflip-connectivity.preset"
    sample="$target/etc/wpa_supplicant.conf"
    dbus="$target/usr/share/dbus-1/system-services"
    vendor="$target/usr/lib/systemd/system"
    for dir in "$masks" "${preset%/*}" "$dbus" "$vendor" "$target/usr/bin" \
        "$target/usr/lib/firmware" "$target/usr/lib/modules"; do
        [[ $(realpath -m "$dir") == "$dir" ]] || fail 'unexpected symlink in target'
    done
    # This profile stages only regulatory data, never a radio module or payload.
    [[ $(readlink "$target/lib") == usr/lib ]] || fail 'expected merged /usr'
    for file in "$target"/usr/lib/firmware/regulatory.db{,.p7s}; do
        [[ -f $file && -s $file && ! -L $file ]] || fail 'missing regulatory data'
    done
    for file in "$target"/usr/lib/{modules,firmware}/*; do
        case "$file" in
            "$target"/usr/lib/firmware/regulatory.db|"$target"/usr/lib/firmware/regulatory.db.p7s) continue ;;
        esac
        [[ ! -e $file && ! -L $file ]] || fail 'unexpected module or firmware'
    done
    # This systemd profile merges /usr/sbin into /usr/bin.
    if [[ -L $target/usr/sbin && $(readlink "$target/usr/sbin") != bin ]]; then
        fail 'unexpected sbin link'
    fi
    for file in "$target"/usr/{bin,sbin}/rmtfs "$vendor"/{rmtfs,qrtr-ns}.service \
        "$masks"/{rmtfs,qrtr-ns}.service "$vendor"/wpa_supplicant*@?*.service \
        "$masks"/wpa_supplicant*@?*.service \
        "$target"/etc/network/if-{up,down}.d/wpasupplicant; do
        [[ ! -e $file && ! -L $file ]] || fail 'stale connectivity package or network hook'
    done
    for name in "${units[@]}"; do
        file="$masks/$name"
        [[ ( ! -e $file && ! -L $file ) || $(readlink "$file") == /dev/null ]] ||
            fail "unexpected unit override: $name"
    done
    [[ ! -L $sample && ! -L $preset ]] || fail 'unsafe configuration symlink'
    if [[ -e $preset ]]; then
        [[ -f $preset ]] && cmp -s "$preset" <(printf 'disable %s\n' "${units[@]}") ||
            fail 'unexpected preset overrides'
    fi
    for file in "$dbus"/*.service; do
        [[ -f $file && ! -L $file ]] || continue
        case "${file##*/}" in
            org.freedesktop.ModemManager1.service|fi.w1.wpa_supplicant1.service) continue ;;
        esac
        if grep -Eq '^Exec=.*(ModemManager|wpa_supplicant|rmtfs)' "$file"; then
            fail 'unexpected D-Bus launcher'
        fi
    done
    if [[ -e $sample ]]; then
        # Only discard the exact Buildroot example, never a local configuration.
        [[ -f $sample ]] && cmp -s "$sample" <(printf '%s\n' 'ctrl_interface=/var/run/wpa_supplicant' \
           'ap_scan=1' '' 'network={' '  key_mgmt=NONE' '}') || fail 'unexpected WPA configuration'
        unlink "$sample"
    fi
    # A direct D-Bus Exec= launcher could otherwise bypass a unit mask.
    for name in "${bus[@]}"; do
        file="$dbus/$name"
        if [[ -e $file || -L $file ]]; then unlink "$file"; fi
    done
    mkdir -p "$masks" "${preset%/*}"
    for name in "${units[@]}"; do
        if [[ ! -L $masks/$name ]]; then ln -s /dev/null "$masks/$name"; fi
    done
    # Buildroot calls systemctl preset-all on its filesystem copy afterwards.
    if [[ ! -e $preset ]]; then printf 'disable %s\n' "${units[@]}" > "$preset"; fi
}

if [[ $# == 1 && $1 == /* ]]; then
    guard "$1"
    exit 0
fi
[[ $# -le 1 && ( ${1:---check} == --check || $1 == --defconfig ) ]] ||
    fail 'usage: scripts/connectivity-config.sh [--check|--defconfig]'

scratch=$(mktemp -d /tmp/openflip-connectivity.XXXXXXXX)
trap 'rm -rf -- "$scratch"' EXIT
merged="$scratch/merged"
out="$scratch/output"
# Use only the host Kconfig front end. Do not inherit another output tree.
unset BR2_CONFIG KCONFIG_CONFIG MAKEFLAGS MAKEOVERRIDES
export PATH=/usr/local/bin:/usr/bin:/bin
prefix="$work/tools/usr"
if [[ -x $prefix/bin/m4 ]]; then
    export PATH="$prefix/bin:$PATH" M4="$prefix/bin/m4" BISON_PKGDATADIR="$prefix/share/bison"
    export LD_LIBRARY_PATH="$prefix/lib/$(gcc -dumpmachine)${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
grep -Fxq 'export BR2_VERSION := 2026.11' "$br/Makefile" || fail 'expected Buildroot 2026.11'
CONFIG_=BR2_ KCONFIG_CONFIG="$merged" "$br/support/kconfig/merge_config.sh" -m "$base" "$fragment" >&2
make -s -C "$br" O="$out" BR2_EXTERNAL="$root" BR2_DEFCONFIG="$merged" defconfig >&2
python3 "$root/scripts/check-config.py" "$merged" "$out/.config"
check_config "$out/.config"

# Test the hook on a synthetic target, including the later systemd preset pass.
test_guard() {
    local target="$out/target" service path mask ctl=systemctl
    local vendor="$out/target/usr/lib/systemd/system" dbus="$out/target/usr/share/dbus-1/system-services"
    local -x BASE_DIR="$out" TARGET_DIR="$target" BR2_CONFIG="$out/.config" BR2_VERSION=2026.11
    mkdir -p "$vendor" "$dbus" "$target/etc" "$target/usr/bin" "$target/usr/lib/"{firmware,modules}
    ln -s usr/lib "$target/lib"
    ln -s bin "$target/usr/sbin"
    for path in "$target"/usr/lib/firmware/regulatory.db{,.p7s}; do echo fixture > "$path"; done
    for service in "${units[@]}"; do
        printf '[Service]\nExecStart=/bin/false\n[Install]\nWantedBy=multi-user.target\n' > "$vendor/$service"
    done
    for service in "${bus[@]}"; do printf 'Exec=/bin/false\n' > "$dbus/$service"; done
    sed 's/^#ctrl_interface/ctrl_interface/' "$br/package/wpa_supplicant/wpa_supplicant.conf" > "$target/etc/wpa_supplicant.conf"
    for path in "$target/usr/bin/rmtfs" "$vendor/qrtr-ns.service" "$vendor/rmtfs.service" \
        "$target/usr/lib/modules/probe.ko" "$target/usr/lib/firmware/modem.mdt" \
        "$vendor/wpa_supplicant@wlan0.service"; do
        touch "$path"
        if bash "$0" "$target" 2>/dev/null; then fail 'accepted forbidden activation path'; fi
        unlink "$path"
    done
    echo 'Exec=/usr/bin/ModemManager' > "$dbus/extra.service"
    if bash "$0" "$target" 2>/dev/null; then fail 'accepted extra launcher'; fi
    unlink "$dbus/extra.service"
    if bash "$0" "$scratch" 2>/dev/null; then fail 'accepted wrong target'; fi
    ln -s "$scratch" "$target/etc/systemd"
    if bash "$0" "$target" 2>/dev/null; then fail 'followed symlink outside target'; fi
    unlink "$target/etc/systemd"
    bash "$0" "$target"
    bash "$0" "$target"
    if [[ -x $work/rootfs/host/bin/systemctl ]]; then ctl="$work/rootfs/host/bin/systemctl"; fi
    "$ctl" --root="$target" preset-all >&2
    for service in "${units[@]}"; do
        mask="$target/etc/systemd/system/$service"
        [[ $(readlink "$mask") == /dev/null ]] || fail "missing mask for $service"
        [[ ! -L $target/etc/systemd/system/multi-user.target.wants/$service ]] || fail 'unit enabled'
    done
    for service in "${bus[@]}"; do [[ ! -e $dbus/$service ]] || fail 'D-Bus launcher present'; done
    [[ ! -e $target/etc/wpa_supplicant.conf ]] || fail 'WPA sample present'
    echo 'network={}' > "$target/etc/wpa_supplicant.conf"
    if bash "$0" "$target" 2>/dev/null; then fail 'discarded custom WPA configuration'; fi
    grep -Fxq 'network={}' "$target/etc/wpa_supplicant.conf" || fail 'changed custom configuration'
    sed -i 's/^# BR2_PACKAGE_RMTFS is not set$/BR2_PACKAGE_RMTFS=y/' "$out/.config"
    if check_config "$out/.config" 2>/dev/null; then fail 'accepted enabled RMTFS'; fi
}
test_guard
if [[ ${1:-} == --defconfig ]]; then cat "$merged"; else echo OPENFLIP_CONNECTIVITY_CONFIG_OK; fi
