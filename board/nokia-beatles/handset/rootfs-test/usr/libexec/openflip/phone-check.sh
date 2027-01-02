#!/bin/sh
# Tries the phone's parts without anybody's help, for the shell of a RAM test:
#
#   sh phone-check.sh           everything, about six minutes
#   sh phone-check.sh quick     without the sleep at the end, about four
#   sh phone-check.sh sleep     only that
#   sh phone-check.sh modem     the modem's processor, sound, and the sleep beside it, about
#                               five minutes, without a SIM card, its transmitter off.
#                               Only with the owner's yes to exactly this, and in an
#                               image made with --modem. Nothing else starts it
#   sh phone-check.sh air       the modem on air without a SIM card: masts, satellites, flight
#                               mode, and the sleep beside it, about eight minutes. Only with
#                               the owner's yes to transmitting, `touch
#                               /run/openflip-may-transmit`. It calls and sends nothing
#
#   sh phone-check.sh place     where the phone is, by Wi-Fi and by satellites, with the modem's
#                               transmitter off: three minutes by a window, then the sleep.
#                               Also without a SIM card, and with the same yes as for modem
#
# One line for each part: PASS, FAIL, or SKIP if there's nothing to try it with.
# Join a Wi-Fi network first. Lid open, browser closed. Names of networks and
# devices and numbers never show. It writes nothing but /run/phone-check.txt, and
# every switch goes back to where it was. For the sleep it leaves the cable, as
# the phone doesn't sleep while a computer is on it, and comes back by itself.
what=${1:-all}
out=/run/phone-check.txt
passed=0 failed=0 skipped=0
say() { echo "$*"; echo "$*" >> $out; }
pass() { passed=$((passed + 1)); say "PASS $*"; }
fail() { failed=$((failed + 1)); say "FAIL $*"; }
skip() { skipped=$((skipped + 1)); say "SKIP $*"; }
# judge RESULT NAME DETAIL
judge() { result=$1; shift; if [ "$result" = 0 ]; then pass "$@"; else fail "$@"; fi; }
up() { read -r t _ < /proc/uptime; echo "${t%.*}${t#*.}"; }     # hundredths of a second
since() { t=$(($(up) - $1)); echo "$((t / 100)).$((t / 10 % 10)) s"; }
D=openflip-device
state() { $D status 2>/dev/null | sed -n "s/^$1 //p"; }
# until SECONDS COMMAND...: waits for it to succeed
until_ok() {
    end=$(($(up) + $1 * 100)); shift
    until "$@" > /dev/null 2>&1; do [ "$(up)" -lt $end ] || return 1; sleep 0.3; done
}
is() { [ "$(state "$1")" = "$2" ]; }
# limit SECONDS COMMAND...: there's no timeout command here
limit() {
    seconds=$1; shift
    "$@" & job=$!
    (sleep "$seconds"; kill $job) > /dev/null 2>&1 & clock=$!
    wait $job; result=$?
    kill $clock 2> /dev/null
    return $result
}
bad='BUG:|Oops|WARNING:|Call [Tt]race|blocked for more|I/O error|hangcheck recover|under-?voltage|watchdog did not stop|crash detected in'

system_part() {
    until_ok 60 sh -c '[ "$(systemctl is-system-running)" != starting ]'
    [ -z "$(systemctl --failed --no-legend --plain)" ]; judge $? system "$(systemctl is-system-running), $(systemctl --failed --no-legend --plain | wc -l) failed units"
    systemctl is-active -q openflip-health.target; judge $? health "shell, phone and device service$([ "$(systemctl show -p NRestarts --value openflip)" = 0 ] || echo ', one crashed before')"
    sh /usr/libexec/openflip/test-locked.sh > /dev/null 2>&1
    case $? in 0) pass storage-lock "the phone's storage refuses writes" ;; *) skip storage-lock "no storage that refuses writes" ;; esac
    free=$(awk '/MemAvailable/ {print int($2 / 1024)}' /proc/meminfo)
    [ "$free" -ge 200 ]; judge $? memory "$free MB free, $(awk '/SwapTotal/ {print int($2 / 1024)}' /proc/meminfo) MB of room for packed pages"
    hot=$(cat /sys/class/thermal/thermal_zone*/temp 2> /dev/null | sort -n | tail -1)
    if [ -n "$hot" ]; then [ "$hot" -gt 5000 ] && [ "$hot" -lt 75000 ]; judge $? warmth "$((hot / 1000)) C at the warmest place of the chip"; else skip warmth "no sensor"; fi
    c=/sys/devices/system/cpu/cpu0/cpuidle
    if [ -d $c ]; then
        last=$(ls -d $c/state* | tail -1) before=$(cat "$last/time"); sleep 5
        part=$((($(cat "$last/time") - before) / 50000))
        [ $part -ge 50 ]; judge $? idle "a processor without work was off for $part % of five seconds"
    else skip idle "no idle states"; fi
}

battery_part() {
    mv=$(state battery_mv) t=$(state battery_deci_c)
    case $mv in ''|unknown) skip battery "no gauge"; return ;; esac
    [ "$mv" -ge 3400 ] && [ "$mv" -le 4405 ]; judge $? battery "$mv mV, $(state battery) %, charging $(state charging), full $(state full), cable $(state cable)"
    case $t in ''|unknown) fail battery-temperature "not known" ;; *) [ "$t" -ge 100 ] && [ "$t" -le 420 ]; judge $? battery-temperature "$((t / 10)).$((t % 10)) C" ;; esac
}

light() { cat /sys/class/leds/*"$1"*/brightness 2> /dev/null | head -1; }
lights_part() {
    for led in "torch torch" "keypad-light kbd_backlight"; do
        name=${led% *} file=${led#* } old=$(light "$file")
        [ -n "$old" ] || { skip "$name" "not there"; continue; }
        $D set "$name" on > /dev/null; sleep 0.3; on=$(light "$file")
        $D set "$name" off > /dev/null; sleep 0.3; off=$(light "$file")
        [ "$name" = keypad-light ] && $D set "$name" on > /dev/null
        # The keys have no light while the screen is dark.
        if [ "$name" = keypad-light ] && [ "$(cat /sys/class/backlight/*/bl_power | head -1)" != 0 ]; then skip "$name" "the screen is dark"; continue; fi
        [ "${on:-0}" -gt 0 ] && [ "$off" = 0 ]; judge $? "$name" "on $on, off $off"
    done
    old=$(state brightness)
    case $old in ''|unknown) skip brightness "no screen light" ;; *)
        $D set brightness 3 > /dev/null; sleep 0.3; low=$(cat /sys/class/backlight/*/brightness | head -1)
        $D set brightness 12 > /dev/null; sleep 0.3; high=$(cat /sys/class/backlight/*/brightness | head -1)
        $D set brightness "$old" > /dev/null
        [ "$low" -lt "$high" ]; judge $? brightness "$low, then $high" ;;
    esac
    if grep -qi vib /sys/class/input/event*/device/name 2> /dev/null; then
        faults() { journalctl -b -u openflip-device --no-pager -o cat 2> /dev/null | grep -c '^vibrator:'; }
        before=$(faults)
        $D vibrate 200 > /dev/null; sleep 0.5
        [ "$(faults)" = "$before" ]; judge $? vibrator "no fault in 0.2 s"
    else skip vibrator "not there"; fi
}

camera_part() {
    ls /dev/video* > /dev/null 2>&1 && grep -qi cam /sys/class/video4linux/*/name || { skip camera "not there"; return; }
    fps=$(limit 30 openflip-speed camera 2>&1 | grep -iE 'a second|fps' | head -1)
    [ -n "$fps" ]; judge $? camera "${fps:-no pictures}"
}

online() { is wifi online; }
network_part() {
    [ -e /sys/class/net/wlan0 ] || is wifi online || { skip wifi "off or not there. Join a network first"; return 1; }
    until_ok 30 online || { skip wifi "not online. Join a network first"; return 1; }
    for turn in 1 2; do
        $D set radio wifi off > /dev/null; until_ok 15 is wifi off || fail "wifi-off-$turn" "$(state wifi)"
        [ $turn = 1 ] && sleep 3
        from=$(up); $D set radio wifi on > /dev/null; until_ok 45 online; judge $? "wifi-again-$turn" "online after $(since "$from")"
    done
    router=$(ip route show default | sed -n 's/.*via \([0-9.]*\).*/\1/p' | head -1)
    answer=$(ping -c 10 "$router" 2> /dev/null | tail -2 | tr '\n' ' ')
    case $answer in *' 0% packet loss'*) pass router "$(echo "$answer" | sed 's/.*= *//')" ;; *) fail router "$(echo "$answer" | grep -o '[0-9]*% packet loss')" ;; esac
    from=$(up); limit 15 curl -fsS -o /dev/null https://example.com/ 2> /dev/null; result=$?
    judge $result https "name, certificate and page in $(since "$from"), curl says $result"
    speed=$(limit 40 curl -fsS -o /dev/null -m 35 -w '%{speed_download}' 'https://speed.cloudflare.com/__down?bytes=8000000' 2> /dev/null)
    speed=${speed%%.*}; [ "${speed:-0}" -gt 300000 ]; judge $? download "$((${speed:-0} / 1000)) kB a second"
    until_ok 20 test -e /run/systemd/timesync/synchronized; judge $? clock "set by the network, $(date -u +%Y-%m-%d)"
}

hotspot_part() {
    $D set radio hotspot on > /dev/null 2>&1 || { fail hotspot "refused"; return; }
    from=$(up); until_ok 40 is hotspot on; ok=$? took=$(since "$from")
    [ $ok = 0 ] && iw dev ap0 info 2> /dev/null | grep -q 'type AP' && ip addr show dev ap0 | grep -q 192.168.72. && nft list tables | grep -q hotspot
    judge $? hotspot "state $(state hotspot) after $took, $(iw dev ap0 info 2> /dev/null | grep -o 'type .*\|channel [0-9]*' | tr '\n' ' ')"
    from=$(up); $D set radio hotspot off > /dev/null; until_ok 45 online; judge $? wifi-after-hotspot "online after $(since "$from")"
}

vpn_part() {
    # Keys of nobody, and a server that doesn't exist: the tunnel has to stay closed.
    key() { head -c 32 /dev/urandom | base64; }
    printf '[Interface]\nPrivateKey = %s\nAddress = 10.2.0.2/32\nDNS = 10.2.0.1\n[Peer]\nPublicKey = %s\nAllowedIPs = 0.0.0.0/0\nEndpoint = 192.0.2.1:51820\n' "$(key)" "$(key)" |
        $D vpn add phone-check > /dev/null || { fail vpn "the configuration was refused"; return; }
    $D vpn on phone-check > /dev/null
    until_ok 15 is vpn joining && grep -qs DEVTYPE=wireguard /sys/class/net/*/uevent; judge $? vpn "a tunnel, state $(state vpn)"
    if limit 8 curl -fsS -o /dev/null -m 6 https://1.1.1.1/ 2> /dev/null; then fail vpn-closed "traffic went around a tunnel without a server"; else pass vpn-closed "nothing goes around a tunnel without a server"; fi
    $D vpn off phone-check > /dev/null; $D vpn forget phone-check > /dev/null
    from=$(up); until_ok 30 limit 8 curl -fsS -o /dev/null -m 6 https://example.com/; judge $? vpn-off "online again after $(since "$from")"
}

bluetooth_part() {
    was=$(state bluetooth)
    case $was in ''|unknown) skip bluetooth "not there"; return ;; esac
    ls /sys/class/remoteproc/* > /dev/null 2>&1 || { skip bluetooth "no radio here"; return; }
    from=$(up); $D set radio bluetooth on > /dev/null; until_ok 40 is bluetooth on; judge $? bluetooth "$(state bluetooth) after $(since "$from")"
    if is bluetooth on; then
        $D bluetooth scan on > /dev/null; sleep 12; $D bluetooth scan off > /dev/null
        found=$($D bluetooth list | grep -c ':')
        if [ "$found" -gt 0 ]; then pass bluetooth-scan "$found devices in 12 s"; else skip bluetooth-scan "nobody answered in 12 s"; fi
        online; judge $? wifi-beside-bluetooth "wifi $(state wifi)"
    fi
    [ "$was" = off ] && $D set radio bluetooth off > /dev/null
}

# A program that dies has to come back by itself. That ends openflip-health.target,
# as an update isn't kept after a crash.
crash_part() {
    for unit in openflip-device openflip-phone openflip; do
        before=$(systemctl show -p NRestarts --value $unit)
        systemctl kill -s KILL $unit; from=$(up)
        until_ok 15 sh -c "[ \$(systemctl show -p NRestarts --value $unit) -gt ${before:-0} ] && systemctl is-active -q $unit"
        judge $? "crash-$unit" "back after $(since "$from")"
    done
    until_ok 10 sh -c "$D status | grep -q ^awake_for"; judge $? device-answers "after the crash"
}

# This awk has no sine, so each sample of a tone comes from the two before it.
WAVE='function cosine(x, t, r, i) { t = r = 1; for (i = 1; i < 30; i += 2) { t *= -x * x / i / (i + 1); r += t } return r }
      function root(x, r, i) { if (x <= 0) return 0; r = x > 1 ? x : 1; for (i = 0; i < 60; i++) r = (r + x / r) / 2; return r }
      function turn(f) { return 6.283185307179586 * f / 48000 }'
# tone HERTZ: 1.5 seconds, 12 dB below full
tone() {
    awk -v f="$1" "$WAVE"' BEGIN { k = 2 * cosine(turn(f)); b = -cosine(turn(f) - 1.5707963267948966); for (i = 0; i < 72000; i++) { v = int(8000 * a); if (v < 0) v += 65536
        printf "%02x%02x%02x%02x", v % 256, int(v / 256), v % 256, int(v / 256); n = k * a - b; b = a; a = n } }' | xxd -r -p
}
# heard HERTZ: of half a second that the microphone heard, how much is this tone, twice
# and three times it (a strained loudspeaker makes those), and everything, in
# thousandths of full
heard() {
    od -An -v -td2 -w2 | awk -v f="$1" "$WAVE"' BEGIN { for (h = 1; h < 4; h++) k[h] = f * h < 20000 ? 2 * cosine(turn(f * h)) : 0 }
        NR > 38400 && n < 24000 { n++; for (h = 1; h < 4; h++) { d = $1 + k[h] * b[h] - c[h]; c[h] = b[h]; b[h] = d } q += $1 * $1; m += $1 }
        END { if (n < 24000) { print "0 0 0 0"; exit }
              for (h = 1; h < 4; h++) printf "%.2f ", 1.4142 * root(b[h] * b[h] + c[h] * c[h] - k[h] * b[h] * c[h]) / n / 32.768
              printf "%.1f\n", root(q / n - m * m / n / n) / 32.768 }'
}
# listen DEVICE HERTZ: plays it, or nothing for "quiet". Sets h1, h2, h3 and all.
listen() {
    [ "$1" = quiet ] || tone "$2" > /run/phone-check.tone
    arecord -q -D default -t raw -f S16_LE -r 48000 -c 1 -d 2 /run/phone-check.raw 2> /run/phone-check.alsa & recorder=$!
    sleep 0.3
    if [ "$1" != quiet ]; then limit 5 aplay -q -D "$1" -t raw -f S16_LE -r 48000 -c 2 /run/phone-check.tone 2>> /run/phone-check.alsa; fi
    wait $recorder
    read -r h1 h2 h3 all << END
$(heard "$2" < /run/phone-check.raw)
END
    head -3 /run/phone-check.alsa | while read -r line; do say "     $line"; done
    rm -f /run/phone-check.raw /run/phone-check.tone /run/phone-check.alsa
}
more() { awk -v a="$1" -v b="$2" 'BEGIN { exit !(a > b) }'; }
partitions() {
    for name in modemst1 modemst2 fsg fsc tunning; do
        for disk in /sys/class/block/mmcblk0p*; do
            grep -qx "PARTNAME=$name" "$disk/uevent" && sha256sum "/dev/${disk##*/}"
        done
    done
}
# Without a SIM card a phone only listens, and with its transmitter off it doesn't
# even that. Anything else ends the modem at once.
Q="qmicli -d qrtr://0"
cards() { $Q --uim-get-card-status 2> /dev/null | grep "Card state:" | sed "s/.*: '\([a-z-]*\).*/\1/" | sort | uniq -c | tr -s ' \n' ' '; }
mode() { $Q --dms-get-operating-mode 2> /dev/null | sed -n "s/.*Mode: '\(.*\)'/\1/p"; }
on_air() { [ "$(mode)" = online ]; }
# "systemctl is-active" says no before the last step, which turns the transmitter off, has run.
ended() { case $(systemctl show -p ActiveState --value "$1") in inactive | failed) ;; *) false ;; esac; }
silent() {
    mode=$(mode)
    cards=$(cards)
    case "$mode/$cards" in low-power/*present*) false ;; low-power/*) true ;; *) false ;; esac
    result=$?
    judge $result "$1" "transmitter: ${mode:-no answer}, SIM cards:${cards:- not known}"
    [ $result = 0 ] || systemctl stop openflip-modem
    return $result
}
why() { { cat /sys/kernel/debug/devices_deferred 2> /dev/null; dmesg | grep -iE 'q6|apr|adsp|msm8916|wcd|sound|mss|remoteproc|qrtr|rmtfs' | tail -25; journalctl -b -u openflip-modem -u openflip-rmtfs --no-pager -o cat | tail -12; } | cut -c1-160 | while read -r line; do say "     $line"; done; }
locked() {
    sh /usr/libexec/openflip/test-locked.sh > /dev/null 2>&1 && systemctl cat openflip-rmtfs | grep -q '^ExecStart=.*rmtfs .*-r ' ||
        { fail modem "the phone's storage isn't locked, so it stays off"; return 1; }
    ! grep -qw openflip.modem=0 /proc/cmdline || { skip modem "this image can't start it"; return 1; }
}
modem_part() {
    locked || return
    systemctl cat ModemManager | grep -q '^ConditionPathExists=/run/openflip-may-transmit' && [ ! -e /run/openflip-may-transmit ] ||
        { fail modem "something could switch the transmitter on, so it stays off"; return; }
    partitions > /run/phone-check.partitions
    found=$(grep -c . /run/phone-check.partitions); [ "$found" = 5 ]; judge $? modem-partitions "$found found"
    for turn in 1 2 3; do
        from=$(up); systemctl start openflip-modem; result=$?
        judge $result "modem-start-$turn" "$(since "$from"), $(journalctl -b -u openflip-modem --no-pager -o cat | grep -o 'the modem began .*' | tail -1)"
        [ $result = 0 ] || { why; systemctl stop openflip-modem; return; }
        silent "modem-silent-$turn" || return
        [ $turn = 3 ] && break
        from=$(up); systemctl stop openflip-modem; judge $? "modem-stop-$turn" "$(since "$from")"
        sleep 2
    done
    until_ok 30 grep -q msm8916 /proc/asound/cards; judge $? sound-card "$(grep -c '\[' /proc/asound/cards) found" || why
    # Nothing plays, so the codec and its clock in the modem have to rest, also after the restarts.
    codec=/sys/bus/platform/devices/771c000.audio-codec/power/runtime_status
    until_ok 15 grep -q suspended $codec; judge $? codec-rests "it is $(cat $codec)"
    sound_part
    data_part
}
# The way for mobile data up to the modem, which throws it away: it has no network and its
# transmitter is off. Something goes out every second until the end, also right before sleep.
channel() { cat /sys/bus/platform/drivers/bam-dmux/*/power/"$1" 2> /dev/null; }
# The driver counts no packets, but its DMA channel interrupts once for each.
sent() { awk '/ 61 Level +bam_dma/ { for (i = 2; $i ~ /^[0-9]+$/; i++) n += $i } END { print n + 0 }' /proc/interrupts; }
data_net=/run/systemd/network/50-openflip-mobile.network
data_part() {
    : > /run/phone-check.data
    $Q --dpm-open-port=hw-data-ep-type=bam-dmux,hw-data-ep-iface-number=1,hw-data-rx-id=1,hw-data-tx-id=1 > /dev/null 2>&1
    until_ok 10 test -e /sys/class/net/wwan0; judge $? data-channel "wakes the phone: $(channel wakeup)"
    [ -e /sys/class/net/wwan0 ] || return
    # As openflip-device does it with the operator's address. networkd takes away any other.
    mkdir -p /run/systemd/network
    printf '%s\n' '[Match]' Name=wwan0 '[Link]' ActivationPolicy=manual RequiredForOnline=no '[Network]' LinkLocalAddressing=no \
        IPv6AcceptRA=no Address=192.0.2.2/32 '[Route]' Destination=192.0.2.1/32 Scope=link > $data_net
    systemctl start systemd-networkd; networkctl reload; ip link set wwan0 up
    until_ok 10 sh -c 'ip route get 192.0.2.1 2> /dev/null | grep -q wwan0'; judge $? data-address "$(ip route | grep -c wwan0) route"
    before=$(sent); ping -c 3 -W 1 192.0.2.1 > /dev/null 2>&1
    [ "$(sent)" -ge $((before + 3)) ]; judge $? data-out "$(($(sent) - before)) packets to the modem"
    until_ok 5 sh -c 'grep -q suspended /sys/bus/platform/drivers/bam-dmux/*/power/runtime_status'; judge $? data-rests "$(channel runtime_status) after the last one"
    systemd-run -q --collect --unit=phone-check-data ping -q -i 1 192.0.2.1
}
data_end() {
    [ -e /run/phone-check.data ] && [ -e /sys/class/net/wwan0 ] || return
    rm /run/phone-check.data
    systemctl stop phone-check-data; sleep 3
    before=$(sent); ping -c 3 -W 1 192.0.2.1 > /dev/null 2>&1
    [ "$(sent)" -ge $((before + 3)) ]; judge $? data-after-sleep "$(($(sent) - before)) packets to the modem, $(dmesg | grep -c 'bam-dmux.*\(imed out\|ailed\)') complaints, then $(sleep 2; channel runtime_status)"
    ip link set wwan0 down; rm -f $data_net; networkctl reload
}
# As Settings does it. The service for calls keeps this choice, and turns back what
# openflip-device is told about the mobile network by anybody else.
mobile() { busctl call org.openflip.Phone1 /org/openflip/Phone1 org.openflip.Phone1 Radio b "$1" > /dev/null 2>&1; }
# Without a card a phone finds the masts and listens. Nobody is called, nothing is sent,
# and neither the names of networks nor the place are shown.
air_part() {
    [ -e /run/openflip-may-transmit ] || { skip air "nobody said yes to transmitting"; return; }
    locked || return
    systemctl start openflip-modem || { fail modem-start; why; return; }
    silent air-silent || return
    # It answers late after a start. Only its word that every slot is empty will do.
    empty=1
    for _ in 1 2 3 4 5 6 7 8 9 10; do
        cards=$(cards)
        case $cards in *present* | *error* | *unknown*) break ;; *absent*) empty=0; break ;; esac
        sleep 2
    done
    judge $empty no-card "SIM cards:${cards:- no answer}"
    [ $empty = 0 ] || { systemctl stop openflip-modem; return; }
    partitions > /run/phone-check.partitions
    from=$(up); mobile true || { fail mobile-network "the service for calls doesn't take it"; return; }
    until_ok 120 sh -c 'mmcli -m any -K'; judge $? modem-manager "knows the modem after $(since "$from"): $(mmcli -m any -K 2> /dev/null | sed -n 's/^modem.generic.state[a-z-]* *: //p' | tr '\n' ' ')"
    until_ok 30 sh -c "$D status | grep -q '^cellular [^s]'"; say "     the switch without a SIM card: $(state cellular)"
    until_ok 30 on_air; judge $? on-air "the transmitter is $(mode) after $(since "$from")"
    until_ok 90 sh -c "$Q --nas-get-signal-info | grep -q dBm"
    judge $? masts "$($Q --nas-get-signal-info 2> /dev/null | sed -n "s/^\([A-Z0-9]*\):$/\1/p; s/.*\(RSSI\|RSRP\): '\(.*\)'/\1 \2/p" | tr '\n' ' ') after $(since "$from")"
    satellites_part
    # Settings tells both services.
    from=$(up); $D set radio flight on > /dev/null; mobile false
    until_ok 30 ended ModemManager; say "     flight mode took $(since "$from")"; silent flight-mode || return
    sleep 5; silent flight-mode-stays || return
    from=$(up); $D set radio flight off > /dev/null; mobile true
    until_ok 120 sh -c 'mmcli -m any -K'; judge $? after-flight-mode "the modem is back after $(since "$from")"
    until_ok 30 on_air; judge $? on-air-again "the transmitter is $(mode) after $(since "$from")"
}
# Satellites are only heard. Near a window or outside.
sky() { journalctl -b -u openflip-device --no-pager -o cat 2> /dev/null | sed -n 's/^location: \(.* from satellites\)/\1/p'; }
satellites_part() {
    before=$(sky | wc -l) from=$(up)
    $D location > /run/phone-check.places 2>&1 & places=$!
    # By the Wi-Fi around, long before the satellites. Only how sure it is may show.
    if online; then
        until_ok 30 is location online; found=$? took=$(since "$from"); sleep 3
        judge $found place-nearby "$(state location) after $took, good to $(sed -n 's/^.* within \(.* m\),.*/\1/p' /run/phone-check.places | tail -1)"
    else skip place-nearby "no Wi-Fi"; fi
    until_ok 180 sh -c "! kill -0 $places || [ \"\$(journalctl -b -u openflip-device --no-pager -o cat | grep -c ' from satellites')\" -gt $before ]"
    kill $places; wait $places 2> /dev/null
    until_ok 5 sh -c "$D status | grep -q '^location off'"; heard=$(sky | tail -n +$((before + 1)) | head -1)
    case $heard in '' | nothing* | *' 0 heard'*) false ;; esac; judge $? satellites "${heard:-the service said nothing}"
    rm -f /run/phone-check.places
    [ "$heard" ] || journalctl -b -u openflip-device --no-pager -o cat | grep '^location' | tail -3 | while read -r line; do say "     $line"; done
}
# The same with the transmitter off, as in flight mode: nothing leaves the phone by the modem.
place_part() {
    locked || return
    systemctl start openflip-modem || { fail modem-start; why; return; }
    silent place-silent || return
    partitions > /run/phone-check.partitions
    satellites_part
    silent place-silent-after
}
air_end() {
    mobile false
    until_ok 30 ended ModemManager; judge $? mobile-network-off "ModemManager has ended"
}
modem_end() {
    [ -e /run/phone-check.air ] && { rm /run/phone-check.air; air_end; }
    data_end
    if silent modem-silent-after; then
        # A program that has paused holds on to the sound, and the modem has to stop all the same.
        aplay -q -D default -t raw -f S16_LE -r 48000 -c 2 /dev/zero 2> /dev/null & paused=$!
        sleep 1; kill -STOP $paused; from=$(up)
        systemctl stop openflip-modem; took=$(since "$from")
        processor=$(cat /sys/bus/platform/devices/4080000.remoteproc/remoteproc/remoteproc*/state)
        [ "$processor" = offline ] && [ "${took%.*}" -lt 10 ]; judge $? modem-stop-paused "the modem is $processor after $took"
        kill -9 $paused 2> /dev/null; wait $paused 2> /dev/null
    fi
    partitions | cmp -s - /run/phone-check.partitions; judge $? calibration "the modem's partitions are as before"
    rm -f /run/phone-check.partitions
}
sound_part() {
    grep -q msm8916 /proc/asound/cards || { why; return; }
    until_ok 10 is route speaker; judge $? route "$(state route), headset $(state headset), media $(state volume_media) %, ring $(state volume_ring) %"
    listen quiet 1000; quiet=$h1; say "     the room: $h1 of 1 kHz, $all in all, out of 1000"
    least=$(awk -v q="$quiet" 'BEGIN { print q * 5 + 1 }') heard_any=
    for to in default ring; do
        listen $to 1000
        more "$h1" "$least"; judge $? "sound-$to" "the microphone heard $h1 of 1 kHz, $h2 of 2, $h3 of 3, $all in all"
        more "$h1" "$least" && heard_any=yes
    done
    [ "$heard_any" ] || { amixer -c 0 contents 2> /dev/null | grep -A2 -iE "'(RX|SPK|EAR|MultiMedia|DEC|ADC|PRI_MI2S|TERT)" | grep -vE '^--' | paste - - - | sed 's/numid=[0-9]*,iface=MIXER,//' | cut -c1-150 | while read -r line; do say "     $line"; done; why; return; }
    for hertz in 300 600 2000 4000 8000; do
        listen default $hertz; say "     loudspeaker, $hertz Hz: $h1, twice it $h2, three times $h3, $all in all"
    done
    old=$(state volume_media)
    for volume in 30 60 100; do
        $D set volume media $volume > /dev/null; listen default 1000
        say "     loudspeaker, media at $volume %: $h1 of 1 kHz, $h2 of 2, $h3 of 3, $all in all"
        [ $volume = 30 ] && low=$h1
    done
    more "$h1" "$low"; judge $? volume "$low at 30 %, $h1 at 100 %"
    $D set volume media "$old" > /dev/null
    # The earpiece is made for an ear, and the microphone is at the other end of the phone.
    # So it plays as loud as the loudest call, at the pitch that such small ones do best.
    listen quiet 2000; quiet=$h1
    $D route earpiece > /dev/null; sleep 0.5
    amixer -q -c 0 cset name='RX1 Digital Volume' 84; listen default 2000
    more "$h1" "$(awk -v q="$quiet" 'BEGIN { print q * 5 + 0.3 }')"; judge $? sound-earpiece "the microphone heard $h1 of 2 kHz, and $quiet without it"
    $D route off > /dev/null
}

sleeps() { journalctl -b -u openflip-device --no-pager -o cat 2> /dev/null | grep '^slept'; }
# When Wi-Fi joined, in time since the start. Leaving and coming back would change it.
joined() { iw dev wlan0 station dump 2> /dev/null | sed -n 's/.*associated at \[boottime\]:[[:space:]]*//p'; }
# What came in, by kind. Numbers only, no addresses.
packets() {
    awk '/^(Ip|Icmp|IcmpMsg|Tcp|Udp|IpExt):/ { if ($1 == kind) for (i = 2; i <= NF; i++) print $1 name[i], $i
         else { kind = $1; split($0, name) } }' /proc/net/snmp /proc/net/netstat
    cat /proc/net/snmp6 2> /dev/null
}
# Three alarms, each from a program of its own, and the phone has to sleep up to each.
sleep_part() {
    usb=/sys/kernel/config/usb_gadget/openflip/UDC udc=$(cat /sys/kernel/config/usb_gadget/openflip/UDC 2> /dev/null)
    # If the shell holds on to the screen for longer, this waits with it.
    until_ok 90 sh -c "! $D status | grep -qE '^awake_for (held: screen|screen)\$'" || { fail sleep "the screen stays on: $(state awake_for)"; return; }
    [ -n "$udc" ] && echo '' > $usb
    until_ok 125 sh -c "$D status | grep -q '^awake_for -\$'" || { [ -n "$udc" ] && echo "$udc" > $usb; fail sleep "awake for: $(state awake_for)"; return; }
    before=$(sleeps | wc -l); from=$(date +%s); joined=$(joined)
    packets > /run/phone-check.packets
    for after in 25 50 75 110; do $D wake-at +$after > /dev/null; done
    while [ $(($(date +%s) - from)) -lt 78 ]; do sleep 0.5; done
    $D inhibit phone-check > /dev/null 2>&1 & hold=$!
    [ -n "$udc" ] && echo "$udc" > $usb
    sleep 3
    sleeps | tail -n +$((before + 1)) > /run/phone-check.sleeps
    total=$(awk '{s += $2} END {print s + 0}' /run/phone-check.sleeps) times=$(wc -l < /run/phone-check.sleeps)
    others=$(grep -ciE 'keypad|gpio-keys|pwrkey|unknown' /run/phone-check.sleeps)
    while read -r line; do say "     $line"; done < /run/phone-check.sleeps
    say "     received:$(packets | awk 'NR == FNR { was[$1] = $2; next } $1 ~ /In/ && $1 !~ /Octets|InDelivers|NoECT/ && $2 > was[$1] { printf " %s %d", $1, $2 - was[$1] }' /run/phone-check.packets -)"
    [ "$total" -ge 50 ]; judge $? sleep "$total of 75 seconds, in $times times"
    [ "$others" = 0 ]; judge $? woken-by-alarm "$others times by a key or something unknown"
    if [ -z "$joined" ]; then skip wifi-in-sleep "not on a network"
    else [ "$(joined)" = "$joined" ]; judge $? wifi-in-sleep "woken by packets $(grep -c wcn36xx_rx /run/phone-check.sleeps) times, and it $([ "$(joined)" = "$joined" ] && echo "never left the network" || echo "left the network")"; fi
    kill $hold 2> /dev/null
}

log_part() {
    n=$(dmesg | grep -cE "$bad"); [ "$n" = 0 ]; judge $? kernel-log "$n lines that shouldn't be there"
    dmesg | grep -E "$bad" | tail -5 | cut -c1-160 | while read -r line; do say "     $line"; done
    left=$(systemctl --failed --no-legend --plain | wc -l); [ "$left" = 0 ]; judge $? at-the-end "$left failed units"
}
finish() { log_part; say "PHONE_CHECK_DONE $passed passed, $failed failed, $skipped skipped"; }

if [ "$what" != asleep ]; then : > $out; fi
if [ "$what" = modem ] || [ "$what" = air ] || [ "$what" = place ]; then
    if [ "$what" = air ]; then air_part; : > /run/phone-check.air; else ${what}_part; fi
    systemctl is-active -q openflip-modem || { rm -f /run/phone-check.partitions /run/phone-check.air; finish; exit; }
fi
if [ "$what" = all ] || [ "$what" = quick ]; then
    system_part; battery_part; lights_part; camera_part
    if network_part; then hotspot_part; vpn_part; fi
    bluetooth_part; crash_part
fi
if [ "$what" = quick ]; then finish; exit; fi
if [ "$what" != asleep ]; then
    # This shell ends with the cable, so the rest runs on its own.
    echo "Now the sleep. The cable goes quiet for up to four minutes. Then: cat $out"
    systemd-run -q --collect --unit=phone-check --setenv=PASSED=$passed --setenv=FAILED=$failed --setenv=SKIPPED=$skipped \
        /bin/sh "$(readlink -f "$0")" asleep
    exit
fi
passed=${PASSED:-0} failed=${FAILED:-0} skipped=${SKIPPED:-0}
sleep_part
[ -e /run/phone-check.partitions ] && modem_end
finish
echo "$(tail -1 $out)" > /dev/kmsg
