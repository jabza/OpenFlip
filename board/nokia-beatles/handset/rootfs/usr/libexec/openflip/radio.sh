#!/bin/sh
# The steps of the radio units that one command cannot do. Each unit names
# its own. Prints no network, number, SIM or address.
#   radio.sh firmware | modem-storage | modem-start | modem-stop | modem-ready |
#            modem-quiet | wcnss-start | wifi-prepare | hotspot-start | hotspot-stop
set -eu
umask 077
sys=${OPENFLIP_SYS:-/sys}               # the tests use a made up tree
factory=${OPENFLIP_FACTORY:-/run/factory}
dev=${OPENFLIP_RMTFS:-/dev/rmtfs}
links=${OPENFLIP_FIRMWARE:-/run/openflip-firmware}
wifi=${OPENFLIP_WIFI:-/var/lib/openflip/wifi}
etc=${OPENFLIP_ETC:-/etc}
warm=${OPENFLIP_WARM:-/run/openflip-wcnss-warm}
tries=${OPENFLIP_TRIES:-30}             # seconds to wait for the modem

fail() { echo "radio: $*" >&2; exit 1; }

# ---- factory firmware ----
# The kernel looks here first. Only what the processors ask for is in it.
firmware() {
    image=$factory/modem/image
    [ -d "$image" ] || image=$factory/modem
    rm -rf "$links"
    mkdir -p "$links/wlan/prima"
    for file in "$image"/mba.* "$image"/modem.* "$image"/wcnss.*; do
        if [ -f "$file" ]; then ln -s "$file" "$links/"; fi
    done
    for nv in "$factory/persist" "$factory/persist/wlan/prima"; do
        nv=$nv/WCNSS_qcom_wlan_nv.bin
        if [ -s "$nv" ]; then ln -sf "$nv" "$links/wlan/prima/"; fi
    done
    printf %s "$links" > "$sys/module/firmware_class/parameters/path"
    [ -e "$links/modem.mdt" ] || [ -e "$links/wcnss.mdt" ] || fail "no factory firmware found"
}

# ---- modem ----
processor() {
    for state in "$sys"/bus/platform/devices/4080000.remoteproc/remoteproc/remoteproc*/state; do
        if [ -e "$state" ]; then return 0; fi
    done
    return 1
}

# The modem answers over QRTR, directly or through libqmi's proxy.
qmi() {
    # shellcheck disable=SC2086 # the port is an option and its value
    qmicli --silent $port "$@"
}

find_port() {
    n=0
    while [ $n -lt "$tries" ]; do
        for port in "-d qrtr://0" "-pd qrtr://0"; do
            if began=$(qmi --dms-get-operating-mode 2>/dev/null); then return 0; fi
        done
        sleep 1
        n=$((n + 1))
    done
    return 1
}

# The folder that the modem's storage service serves. Four partitions are the
# real ones. The fifth holds what the factory gave this phone, and is a copy.
modem_storage() {
    for name in modemst1 modemst2 fsg fsc; do ln -sfn "$dev/$name" "$RUNTIME_DIRECTORY/$name"; done
    cat "$dev/tunning" > "$RUNTIME_DIRECTORY/tunning"
}

modem_start() {
    modprobe qcom_q6v5_mss
    n=0
    until processor; do
        [ $n -lt 5 ] || fail "no modem processor"
        sleep 1
        n=$((n + 1))
    done
    if [ "$(cat "$state")" != running ]; then echo start > "$state" || fail "the modem did not start"; fi
    # Sound needs this processor too. So it stays silent on the air until
    # ModemManager is asked to use the network, and fails if it won't.
    find_port || fail "the modem does not answer"
    qmi --dms-set-operating-mode=low-power >/dev/null || fail "the transmitter does not turn off"
    # What the firmware does by itself before that. See docs/radio-bringup.md, test 4.
    echo "radio: the modem began in mode $(echo "$began" | sed -n "s/.*Mode: '\(.*\)'.*/\1/p")" >&2
}

# The sound card goes with the modem, and the kernel waits until every program
# has let go of it. One that plays notices that the card is gone. One that has
# paused, such as a film in the browser, doesn't, and until it ends there would
# be no modem and no calls. So it ends here. The sound devices have number 116.
free_sound() {
    sleep 3
    while :; do
        # shellcheck disable=SC2010,SC2012 # only numbers are read, never a name
        for pid in $(ls -lL "${OPENFLIP_PROC:-/proc}"/[0-9]*/fd 2>/dev/null | awk '
            /^\/.*\/fd:$/ { split($0, part, "/"); pid = part[length(part) - 1]; next }
            /^c/ && $5 == "116," && !seen[pid]++ { print pid }'); do
            echo "radio: a program kept the sound of a stopped modem, ending it" >&2
            kill -9 "$pid" 2>/dev/null || true
        done
        sleep 1
    done
}

modem_stop() {
    processor || return 0
    case $(cat "$state") in running | crashed) ;; *) return 0 ;; esac
    free_sound &
    helper=$!
    # After a crash the kernel starts it again by itself. Stop it after that.
    n=0
    while [ "$(cat "$state")" = crashed ] && [ $n -lt 15 ]; do
        sleep 1
        n=$((n + 1))
    done
    good=true
    if [ "$(cat "$state")" = running ]; then echo stop > "$state" || good=false; fi
    kill $helper 2>/dev/null || true
    $good || fail "the modem did not stop"
}

# "ready", or "SLOT ID" of the first card whose application nobody chose yet.
card() {
    qmi --uim-get-card-status 2>/dev/null | awk '
        /Primary GW:.*slot/ { ready = 1 }
        /^Slot \[/ { slot = $2; gsub(/[^0-9]/, "", slot); present = 0 }
        /Card state:/ { present = /present/ }
        /Application type:/ { phone = /type: *.u?sim \(/ }
        /Application ID:/ {
            getline
            gsub(/[ \t]/, "")
            if (present && phone && !id && $0 ~ /^[0-9A-Fa-f:]+$/) { id = $0; at = slot }
        }
        END { if (ready) print "ready"; else if (id) print at, id }'
}

# ModemManager looks for a modem once it has a network device. This one
# appears only after the modem was told to open its data channel. The
# firmware may also leave it to us to choose the SIM card. No PIN is sent.
modem_ready() {
    find_port || fail "the modem does not answer"
    if [ ! -e "$sys/class/net/wwan0" ]; then
        qmi --dpm-open-port=hw-data-ep-type=bam-dmux,hw-data-ep-iface-number=1,hw-data-rx-id=1,hw-data-tx-id=1 \
            >/dev/null || fail "no data channel"
    fi
    n=0
    until [ -e "$sys/class/net/wwan0" ]; do
        [ $n -lt 10 ] || fail "no data device"
        sleep 1
        n=$((n + 1))
    done
    n=0
    while [ $n -lt 8 ]; do
        found=$(card)
        case "$found" in
            ready) return 0 ;;
            *\ *) qmi "--uim-change-provisioning-session=slot=${found% *},activate=yes,session-type=primary-gw-provisioning,aid=${found#* }" \
                      >/dev/null 2>&1 || true ;;
        esac
        sleep 1
        n=$((n + 1))
    done
    # Without a card the modem is still there, for emergency calls.
    return 0
}

# The last step of flight mode, when ModemManager has ended. A modem that still
# transmits after ten seconds or ten tries starts anew, because it begins silent.
# If it's about to stop anyway, systemd turns that down.
seconds() { read -r now _ < /proc/uptime; echo "${now%.*}"; }
modem_quiet() {
    tries=1
    again=0
    end=$(($(seconds) + 10))
    while processor && [ "$(cat "$state")" = running ]; do
        if find_port; then
            case $began in *low-power*) return 0 ;; esac
            if qmi --dms-set-operating-mode=low-power >/dev/null && find_port; then
                case $began in *low-power*) return 0 ;; esac
            fi
        fi
        again=$((again + 1))
        if [ $again -ge 10 ] || [ "$(seconds)" -ge $end ]; then
            systemctl --no-block --job-mode=fail restart openflip-modem.service || true
            return 0
        fi
        sleep 1
    done
}

# ---- the processor of Wi-Fi and Bluetooth ----
wcnss_ready() {
    n=0
    until [ -e "$sys/class/net/wlan0" ]; do
        [ $n -lt 25 ] || return 1
        sleep 1
        n=$((n + 1))
    done
}

# Loading its driver starts it, so the drivers that talk to it come first.
# Its first start since the phone was switched on calibrates the radio. When
# that doesn't end, Wi-Fi hears no network, and a second start mends it. Seen
# on the phone on 2027-01-02. See kernel patch 0403.
wcnss_start() {
    modprobe -a wcnss_ctrl wcn36xx btqcomsmd
    modprobe qcom_wcnss_pil
    [ ! -e "$warm" ] || return 0
    wcnss_ready || return 0
    if dmesg | grep -q 'expected cold boot completion'; then
        echo "radio: the calibration did not end, starting once more" >&2
        modprobe -r qcom_wcnss_pil
        sleep 1
        modprobe qcom_wcnss_pil
        wcnss_ready || return 0
        sleep 1                         # until systemd has seen it too
    fi
    : > "$warm"
}

# ---- Wi-Fi ----
# wcn36xx reads its address from the board description, which has none. Use
# the one the factory gave this phone, else make one up and keep it.
set_address() {
    now=$(cat "$sys/class/net/wlan0/address")
    if [ "$now" != 00:00:00:00:00:00 ]; then return 0; fi
    hex=$(sed -n 's/^Intf0MacAddress=\([0-9A-Fa-f]\{12\}\).*/\1/p' "$factory/persist/wlan_mac.bin" 2>/dev/null | head -n 1)
    case "$hex" in
        ''|000000000000|?[13579bdfBDF]*)
            mkdir -p "$wifi"
            if ! grep -Eqx '02[0-9a-f]{10}' "$wifi/address" 2>/dev/null; then
                hex=$(tr -d - < /proc/sys/kernel/random/uuid | cut -c1-10)
                echo "02$hex" > "$wifi/address.new"
                mv "$wifi/address.new" "$wifi/address"
            fi
            hex=$(cat "$wifi/address") ;;
    esac
    ip link set dev wlan0 address "$(echo "$hex" | sed 's/../&:/g;s/:$//')" || fail "no Wi-Fi address"
}

wifi_prepare() {
    set_address
    # Or Linux leaves the network at each sleep, and no message would arrive.
    iw phy "$(cat "$sys/class/net/wlan0/phy80211/name")" wowlan enable any ||
        echo "radio: Wi-Fi will be off while the phone sleeps" >&2
    mkdir -p "$wifi"
    if [ ! -s "$wifi/networks.conf" ]; then
        cp "$etc/wpa_supplicant/station.conf" "$wifi/networks.conf.new"
        mv "$wifi/networks.conf.new" "$wifi/networks.conf"
    fi
}

hotspot_start() {
    set_address
    ip link set dev wlan0 down
    iw dev ap0 del 2>/dev/null || true
    iw dev wlan0 interface add ap0 type __ap addr "$(cat "$sys/class/net/wlan0/address")"
    # First the rules, then the forwarding.
    nft -f "$etc/nftables/openflip-hotspot.nft"
    echo 1 > "${OPENFLIP_PROC:-/proc}/sys/net/ipv4/ip_forward"
}

hotspot_stop() {
    echo 0 > "${OPENFLIP_PROC:-/proc}/sys/net/ipv4/ip_forward"
    nft delete table inet openflip_hotspot 2>/dev/null || true
    iw dev ap0 del 2>/dev/null || true
}

case "${1:-}" in
    firmware) firmware ;;
    modem-storage) modem_storage ;;
    modem-start) modem_start ;;
    modem-stop) modem_stop ;;
    modem-ready) modem_ready ;;
    modem-quiet) modem_quiet ;;
    wcnss-start) wcnss_start ;;
    wifi-prepare) wifi_prepare ;;
    hotspot-start) hotspot_start ;;
    hotspot-stop) hotspot_stop ;;
    *) fail "unknown step" ;;
esac
