#!/usr/bin/env python3
"""Wi-Fi, hotspot and mobile data of the handset system in an emulated ARM
computer with two simulated radios, and with --location how GeoClue finds it. Real: the handset kernel with mac80211,
openflip-device, our units, rules and network files, systemd, networkd,
resolved, nftables, WireGuard, GeoClue, wpa_supplicant on both ends and the
sockets to the modem. Not real: the radio chip, the modem and their firmware,
and what BeaconDB says.
About ten minutes, or three with --vpn for the tunnel alone or --location for
GeoClue alone.

    python3 tests/device-radio-guest.py --kernel DIR [--supplicant FILE] [--vpn | --location]

WPA3 is real on both ends too. That says nothing about the phone's own radio,
which needs kernel patch 0402 for it.

DIR is the output of scripts/handset-kernel.py. The programs come from
Ubuntu's ARM archive, checked by apt, into WORK/radio-guest. Root, apt,
qemu-system-arm, e2fsprogs and arm-linux-gnueabihf-gcc are needed. Nothing on
this computer's network changes. FILE replaces Ubuntu's wpa_supplicant 2.10,
for example with the one from the Buildroot target."""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
HANDSET = ROOT / "board/nokia-beatles/handset"
PACKAGES = """systemd systemd-resolved systemd-timesyncd udev dbus wpasupplicant hostapd iw nftables iproute2
busybox-static kmod bluez iputils-ping libsystemd-dev dnsmasq-base bash coreutils util-linux mount grep sed mawk
procps libc-bin wireguard-tools geoclue-2.0""".split()
LIB = "usr/lib/arm-linux-gnueabihf"
AUDIO = """#include "internal.h"
int audio_start(struct device *d) { (void)d; return 0; }
int audio_route(struct device *d, const char *r) { (void)d; (void)r; return 0; }
int audio_call(struct device *d, const char *r) { (void)d; (void)r; return 0; }
int audio_mic_mute(struct device *d, bool m) { (void)d; (void)m; return 0; }
int audio_volume(struct device *d, const char *s, int p) { (void)d; (void)s; (void)p; return 0; }
"""
UNITS = {   # instead of the radio processor and its firmware
    "openflip-wcnss.service.d/test.conf": """[Service]
ExecStart=
ExecStart=/usr/sbin/modprobe mac80211_hwsim radios=2
ExecStart=/bin/sh -c 'ip netns add far 2>/dev/null; sleep 1; \
iw phy $(cat /sys/class/net/wlan1/phy80211/name) set netns name far'
ExecStopPost=
ExecStopPost=/usr/sbin/modprobe -r mac80211_hwsim
""",
    "openflip-firmware.service": "[Service]\nType=oneshot\nRemainAfterExit=yes\nExecStart=/bin/true\n",
    "sys-subsystem-net-devices-wlan0.device.d/slow.conf": "[Unit]\nJobRunningTimeoutSec=300\n",
    "guest-test.service": """[Unit]
After=openflip-device.service
[Service]
ExecStart=/root/scenario
StandardOutput=tty
StandardError=tty
TTYPath=/dev/ttyAMA0
""",
}
MASKED = ("systemd-firstboot", "systemd-logind", "hostapd", "dnsmasq", "serial-getty@ttyAMA0", "getty@tty1")
SCENARIO = r'''#!/bin/bash
# wlan0 and ap0 are the phone. Space "far" is another device with wlan1,
# space "net" is the mobile network behind wwan0.
exec 2>&1
export PATH=/usr/sbin:/usr/bin
D=openflip-device NAME="It's \"far\" é" FAILED=0
ok() { echo "PASS $*"; }
bad() { echo "FAIL $*"; FAILED=1; }
check() { local what=$1; shift; if "$@" >/dev/null 2>&1; then ok "$what"; else bad "$what"; fi; }
reach() { # WHAT SECONDS COMMAND...
    local what=$1 end=$((SECONDS + $2)); shift 2
    until "$@" >/dev/null 2>&1; do
        if [ $SECONDS -ge $end ]; then bad "$what"; $D status; systemctl list-jobs --no-pager; journalctl -b --no-pager -q | tail -25; return; fi
        sleep .5
    done
    ok "$what"
}
is() { $D status | grep -qx "$1 $2"; }
not() { ! "$@"; }
far() { ip netns exec far "$@"; }
net() { ip netns exec net "$@"; }
inactive() { ! systemctl is-active -q "$1"; }
named() { journalctl -b -q -o cat _COMM=systemd-network + _COMM=wpa_supplicant + _COMM=openflip-device | grep far; }
far_side() {
    far ip addr add 10.9.0.1/24 dev wlan1
    far hostapd -B /root/hostapd.conf >/dev/null
    far dnsmasq --no-resolv --no-hosts --bind-interfaces --user=root --pid-file= --interface=wlan1 \
        --dhcp-range=10.9.0.50,10.9.0.60,1h --dhcp-option=3,10.9.0.1 --dhcp-option=6,10.9.0.1 --address=/far.example/10.9.0.1
}

$D inhibit test &
[ ! -e /root/location-alone ] || . /root/location-alone
for unit in systemd-networkd systemd-resolved systemd-timesyncd openflip-wifi openflip-wcnss bluetooth; do
    check "$unit is off at boot" inactive $unit
done
check "no radio interface at boot" [ ! -e /sys/class/net/wlan0 ]

$D set radio wifi on
reach "Wi-Fi turns on" 300 is wifi on
check "saved networks are private" [ "$(stat -c %a /var/lib/openflip/wifi/networks.conf)" = 600 ]
far_side
found() { $D wifi scan; sleep 2; $D wifi list | grep -qF "$NAME"; }
reach "an odd name is found" 120 found
echo "wrong password" | $D wifi join "$NAME"
reach "a wrong password is told" 160 is wifi wrong-password
check "and not saved" not grep -q "^network=" /var/lib/openflip/wifi/networks.conf
echo "right password" | $D wifi join "$NAME"
reach "the right one brings an address" 160 is wifi online
check "names resolve" getent hosts far.example
check "no service logs its name" not named

# The tunnel's server is the other device. What it hears on wlan1 itself has gone
# around the tunnel, so that address is where nothing may arrive.
umask 077; wg genkey > /tmp/server; wg genkey > /tmp/phone; umask 022
far ip addr add 203.0.113.1/32 dev wlan1
far ip link add wg0 type wireguard
far wg set wg0 private-key /tmp/server listen-port 51820 peer "$(wg pubkey < /tmp/phone)" allowed-ips 10.77.0.2/32
far ip addr add 10.77.0.1/24 dev wg0; far ip link set wg0 up
tunnel() { # NAME SERVER
    printf '%s\n' '[Interface]' "PrivateKey = $(cat /tmp/phone)" 'Address = 10.77.0.2/32' 'DNS = 10.77.0.1' '[Peer]' \
        "PublicKey = $(wg pubkey < /tmp/server)" 'AllowedIPs = 0.0.0.0/0' "Endpoint = $2" | $D vpn add "$1"
}
open() { ping -c 1 -W 2 203.0.113.1; }
told() { ping -c 1 -W 2 203.0.113.1 2>&1 | grep -i unreachable; }
watched() { [ "$(ip rule | grep -c '^10[345]:')$(ip -6 rule | grep -c '^10[345]:')" = "$1$1" ]; }
check "without a tunnel an address out there answers" open
check "nobody else made networkd's folder" [ ! -e /run/systemd/network ]
tunnel Nowhere far.example:9
$D vpn on Nowhere
check "switched on, nothing goes around a tunnel from the first moment" not open
reach "the tunnel's interface is there" 20 [ -e /sys/class/net/vpn0 ]
check "nothing goes around one without an answer" not open
reach "but to Wi-Fi's own neighbours" 20 ping -c 1 -W 3 10.9.0.1
systemctl kill -s KILL openflip-device; sleep 3
check "nothing gets out after the service crashed" not open
$D inhibit test &
tunnel Home far.example:51820
$D vpn on Home
reach "a tunnel with a server by its name is online" 90 is vpn online
check "and the address answers through it" open
check "by the tunnel" sh -c "ip route get 203.0.113.1 | grep vpn0"
ip link del vpn0
check "a tunnel that's taken away leaves nothing open" not open
check "and says so at once" told
chmod 700 /run/systemd/network; $D vpn off Home; $D vpn on Home; sleep 3
check "one that can't be made leaves nothing open" not open
check "the rules are there for both protocols" watched 2
chmod 755 /run/systemd/network; $D vpn off Home
check "Wi-Fi kept its route all the time" sh -c "ip route | grep 'default.*dev wlan0' && networkctl status wlan0 | grep -i 'routable (configured)'"
reach "switched off, it goes out directly" 20 open
check "without rules left behind" watched 0
$D vpn forget Home; $D vpn forget Nowhere
far ip link del wg0; far ip addr del 203.0.113.1/32 dev wlan1

if [ -e /root/vpn-alone ]; then
    check "nothing failed" [ -z "$(systemctl --failed --no-legend)" ]
    echo "GUEST_DONE $FAILED"; sync; systemctl poweroff -ff; sleep 60
fi

$D set radio flight on
reach "flight mode turns it off" 60 is wifi off
reach "and its processor" 60 inactive openflip-wcnss
pkill hostapd; pkill dnsmasq
$D set radio flight off
reach "it comes back" 300 is wifi on
far_side
reach "and joins by itself" 300 is wifi online

hub() { pkill hostapd; sleep 1; far hostapd -B "/root/$1.conf" >/dev/null; }
seen() { $D wifi scan; sleep 2; $D wifi list | grep -qF "$1"; }
kind() { tr -d '\n\t' < /var/lib/openflip/wifi/networks.conf | grep -q "ssid=\"$1\"[^}]*key_mgmt=$2[^}]*ieee80211w=$3"; }
hub wpa3
reach "a hub with WPA3 alone is found" 120 seen "New hub"
echo "wrong password" | $D wifi join "New hub"
reach "WPA3 tells a wrong password" 160 is wifi wrong-password
echo "right password" | $D wifi join "New hub"
reach "WPA3 brings an address" 160 is wifi online
reach "and is saved as WPA3" 20 kind "New hub" SAE 2
hub both
reach "a hub with WPA3 and WPA2 is found" 120 seen "Both"
echo "right password" | $D wifi join "Both"
reach "it is joined" 160 is wifi online
reach "with WPA3" 20 kind "Both" SAE 2
hub trap
reach "a hub whose WPA3 is broken is found" 120 seen "Trap"
echo "right password" | $D wifi join "Trap"
reach "it is joined all the same" 200 is wifi online
reach "with WPA2" 20 kind "Trap" WPA-PSK 0
for name in "New hub" Both Trap; do $D wifi forget "$name"; sleep 1; done
hub hostapd
reach "the first network is back" 120 found
$D wifi join "$NAME" </dev/null
reach "and joined without asking" 160 is wifi online

ip netns add net
ip link add wwan0 type veth peer name net0 netns net
net ip addr add 10.64.0.1/24 dev net0; net ip link set net0 up; net ip link set lo up
net ip addr add 198.51.100.7/32 dev lo
ip link set wwan0 up    # ModemManager does this
sleep 2
check "mobile data has no address before it is connected" not sh -c "ip -4 addr show dev wwan0 | grep inet"
mkdir -p /run/systemd/network
printf '%s\n' '[Match]' Name=wwan0 '[Link]' ActivationPolicy=manual RequiredForOnline=no MTUBytes=1430 \
    '[Network]' LinkLocalAddressing=no IPv6AcceptRA=no LLMNR=no MulticastDNS=no Address=10.64.0.2/30 DNS=10.64.0.1 \
    '[Route]' Destination=0.0.0.0/0 Scope=link Metric=2000 > /run/systemd/network/50-openflip-mobile.network
networkctl reload       # both as radio.c does
mobile() { ip route | grep "default dev wwan0.*metric 2000"; }
reach "it gets address and route" 60 mobile
check "Wi-Fi goes first" sh -c "ip route get 198.51.100.7 | grep 'dev wlan0'"
net dnsmasq --no-resolv --no-hosts --bind-interfaces --user=root --pid-file= --listen-address=10.64.0.1 --address=/mobile.example/198.51.100.7
sleep 1
check "names are not asked at the operator meanwhile" not resolvectl query mobile.example

echo "phone password" | $D hotspot "Phone's own"
$D set radio hotspot on
reach "the hotspot turns on" 300 is hotspot on
check "instead of Wi-Fi" inactive openflip-wifi
pkill hostapd; far ip addr flush dev wlan1
far wpa_supplicant -B -i wlan1 -D nl80211 -c /root/station.conf >/dev/null
reach "another device joins" 300 far sh -c "iw dev wlan1 link | grep Connected"
check "and gets an address" far busybox udhcpc -i wlan1 -n -q -t 10 -s /root/lease
check "it reaches the mobile network" far ping -c 2 -W 5 198.51.100.7
net busybox nc -l -p 99 > /tmp/peer & sleep 1
echo hello | far busybox nc -w 3 198.51.100.7 99; sleep 1
check "also over TCP" grep hello /tmp/peer
check "the phone answers for names" far sh -c "busybox nslookup mobile.example 192.168.72.1 | grep 198.51.100.7"
busybox nc -l -p 4444 > /tmp/hole & sleep 1
echo x | far busybox nc -w 3 192.168.72.1 4444; sleep 1
check "and opens no other port" [ ! -s /tmp/hole ]
$D set radio hotspot off
reach "Wi-Fi comes back after it" 300 is wifi on
check "without the rules" [ -z "$(nft list ruleset)" ]
check "without forwarding" grep -qx 0 /proc/sys/net/ipv4/ip_forward
check "without its interface" [ ! -e /sys/class/net/ap0 ]
$D wifi forget "$NAME"
reach "a saved network is forgotten" 60 not grep -q "^network=" /var/lib/openflip/wifi/networks.conf
rm /run/systemd/network/50-openflip-mobile.network; networkctl reload
reach "mobile data goes away" 60 not mobile

modprobe bluetooth
$D set radio bluetooth on
reach "bluetoothd runs" 120 systemctl is-active bluetooth
check "nothing failed" [ -z "$(systemctl --failed --no-legend)" ]
echo "GUEST_DONE $FAILED"
sync; systemctl poweroff -ff
'''

# Three hubs on one radio. BeaconDB is a script that keeps what it was asked.
LOCATION = r'''
bus() { setpriv --reuid "$1" --regid "$1" --clear-groups busctl call org.freedesktop.GeoClue2 /org/freedesktop/GeoClue2/Manager \
    org.freedesktop.DBus.Peer Ping; }
inside() { sh -c "echo \$\$ > /sys/fs/cgroup/system.slice/geoclue.service/cgroup.procs && ping -c 1 -W 3 $1"; }
check "GeoClue doesn't run at boot" inactive geoclue
$D set radio wifi on
reach "Wi-Fi turns on" 300 is wifi on
far hostapd -B /root/hubs.conf > /dev/null
far ip addr add 10.9.0.1/24 dev wlan1
far dnsmasq --no-resolv --no-hosts --bind-interfaces --user=root --pid-file= --interface=wlan1 --dhcp-range=10.9.0.50,10.9.0.60,1h
found() { $D wifi scan; sleep 2; $D wifi list | grep -qF "Hub one"; }
reach "a hub is found" 120 found
echo "right password" | $D wifi join "Hub one"
reach "and joined" 160 is wifi online
$D location > /tmp/places 2>&1 & places=$!
began=$SECONDS
reach "GeoClue finds the phone by the hubs around" 120 is location online
echo "     after $((SECONDS - began)) s"
sleep 3
check "where BeaconDB says" grep -q "^51.50330 -0.11960 within 3[0-9] m" /tmp/places
stays() { for _ in $(seq 12); do sleep 5; is location online || return; done; }
check "and it stays found" stays
check "asked about two hubs" [ "$(head -n 1 /tmp/questions | grep -o macAddress | wc -l)" = 2 ]
check "without a name" not grep -qiE "hub|nomap|ssid" /tmp/questions
check "it runs as a user of its own" [ "$(ps -o user= -C geoclue)" = geoclue ]
check "root may ask it" bus 0
check "nobody else may" not bus 65534
check "its settings are for it alone" not setpriv --reuid 65534 --regid 65534 --clear-groups cat /run/openflip-location/geoclue.conf
check "it reaches this phone" inside 127.0.0.1
check "and no other address" not inside 10.9.0.1
check "which the phone itself does" ping -c 1 -W 3 10.9.0.1
modprobe qrtr-tun; qrtr-modem & modem=$!
reach "the modem's satellites are more sure" 60 grep -q "^-10.25000 20.50000 within [34] m" /tmp/places
kill $modem; wait $modem 2> /dev/null
back() { sed '1,/^-10.25/d' /tmp/places | grep -q "^51.50330"; }
reach "without the modem it goes by the hubs again" 120 back
$D location lookup off
asked=$(wc -l < /tmp/questions); sleep 15
check "switched off, nobody asks BeaconDB" [ "$(wc -l < /tmp/questions)" = "$asked" ]
kill $places
reach "it all ends with the last one who asks" 20 is location off
reach "GeoClue too" 120 inactive geoclue
touch /tmp/deaf; qrtr-modem & modem=$!
sleep 1
for i in 1 2 3 4 5; do timeout 3 $D location > /dev/null; done
check "a modem that hangs holds nothing up" timeout 5 $D status
check "and the journal names it" sh -c "journalctl -b -q -u openflip-device | grep -q 'nothing from satellites .* it did not answer'"
kill $modem
check "no place in the journal" not sh -c "journalctl -b -q | grep -E '51[.]50|10[.]25'"
journalctl -b -q --no-pager -o cat -u geoclue -u openflip-device | grep -v "^Start\|^Stop" | tail -n 8
check "nothing failed" [ -z "$(systemctl --failed --no-legend)" ]
echo "GUEST_DONE $FAILED"; sync; systemctl poweroff -ff; sleep 60
'''
BEACONDB = """#!/bin/sh
case "$*" in *data-binary*) { cat; echo; } >> /tmp/questions ;; *) exit 22 ;; esac
echo '{"location":{"lat":51.5033,"lng":-0.1196},"accuracy":35}'
"""


def run(*command, **options):
    return subprocess.run([str(part) for part in command], check=True, **options)


def programs(top):
    """Ubuntu's ARM packages, unpacked and never installed on this computer."""
    apt, files = top / "apt", top / "packages"
    if files.exists():
        return files
    for folder in ("lists/partial", "cache/archives/partial"):
        (apt / folder).mkdir(parents=True, exist_ok=True)
    (apt / "status").touch()
    key = "/usr/share/keyrings/ubuntu-archive-keyring.gpg"
    (apt / "sources.list").write_text("".join(
        f"deb [arch=armhf signed-by={key}] http://ports.ubuntu.com/ubuntu-ports {suite} main universe\n"
        for suite in ("noble", "noble-updates")))
    (apt / "apt.conf").write_text(f"""Dir::State "{apt}"; Dir::State::status "{apt}/status";
Dir::State::lists "{apt}/lists"; Dir::Cache "{apt}/cache"; Dir::Etc::sourcelist "{apt}/sources.list";
Dir::Etc::sourceparts "-"; APT::Architecture "armhf"; APT::Architectures {{ "armhf"; }};
APT::Install-Recommends "false"; APT::Sandbox::User "root";\n""")
    env = dict(os.environ, APT_CONFIG=str(apt / "apt.conf"))
    run("apt-get", "-q", "update", env=env)
    run("apt-get", "-q", "-y", "--download-only", "install", *PACKAGES, env=env)
    stage = top / "packages.new"
    shutil.rmtree(stage, ignore_errors=True)
    for package in sorted((apt / "cache/archives").glob("*.deb")):
        run("dpkg-deb", "-x", package, stage)
    stage.rename(files)
    return files


def assemble(top, files, kernel, supplicant, alone):
    guest = top / "root"
    shutil.rmtree(guest, ignore_errors=True)
    shutil.copytree(files, guest, symlinks=True)
    for name in ("bin", "sbin", "lib"):
        if not (guest / name).is_symlink():
            shutil.copytree(guest / name, guest / "usr" / name, symlinks=True, dirs_exist_ok=True)
            shutil.rmtree(guest / name)
            (guest / name).symlink_to(f"usr/{name}")
    for link, target in (("usr/bin/sh", "bash"), ("usr/bin/awk", "mawk"), ("usr/sbin/ip", "../bin/ip"),
                         ("usr/sbin/init", "/usr/lib/systemd/systemd")):
        (guest / link).unlink(missing_ok=True)
        (guest / link).symlink_to(target)
    for name in ("proc", "sys", "dev", "run", "tmp", "root"):
        (guest / name).mkdir(exist_ok=True)
    etc = guest / "etc"
    for name in ("etc/init.d", "etc/systemd/system-generators", "usr/share/doc", "usr/share/man", "usr/share/locale"):
        shutil.rmtree(guest / name, ignore_errors=True)
    (etc / "passwd").write_text("root:x:0:0:root:/root:/bin/sh\nmessagebus:x:101:101::/:/bin/false\n"
                                "geoclue:x:981:981::/:/bin/false\n")
    (etc / "group").write_text("root:x:0:\nmessagebus:x:101:\ngeoclue:x:981:\n")
    subprocess.run(["systemd-sysusers", f"--root={guest}"], capture_output=True)
    (etc / "machine-id").write_text("0123456789abcdef" * 2 + "\n")
    (etc / "nsswitch.conf").write_text("passwd: files\ngroup: files\nhosts: resolve files dns\n")
    (etc / "resolv.conf").unlink(missing_ok=True)
    (etc / "resolv.conf").symlink_to("../run/systemd/resolve/stub-resolv.conf")

    # Ours.
    shutil.copytree(HANDSET / "rootfs", guest, symlinks=True, dirs_exist_ok=True)
    shutil.copy(ROOT / "native/device/org.openflip.Device1.conf", guest / "usr/share/dbus-1/system.d")
    (top / "audio.c").write_text(AUDIO)
    sources = [p for p in sorted((ROOT / "native/device").glob("*.c")) if p.name not in ("audio.c", "client-stub.c", "fake.c")]
    sources.append(ROOT / "native/spotify/json.c")
    run("arm-linux-gnueabihf-gcc", "-std=c11", "-O2", "-Wall", "-Wextra", "-I", ROOT / "native/device",
        "-isystem", files / "usr/include", *sources, top / "audio.c", "-o", guest / "usr/bin/openflip-device",
        "-L", files / LIB, f"-Wl,-rpath-link,{files / LIB}", "-lsystemd", "-lm")
    run("arm-linux-gnueabihf-gcc", "-std=gnu11", "-O2", "-Wall", "-Wextra", "-static", ROOT / "tests/qrtr-modem.c",
        "-o", guest / "usr/bin/qrtr-modem")
    if supplicant:
        shutil.copy(supplicant, guest / "usr/sbin/wpa_supplicant")

    # Three modules that the phone has no use for, built for its kernel.
    extra = top / "modules"
    extra.mkdir(exist_ok=True)
    for source in ("net/wireless/virtual/mac80211_hwsim.c", "net/wireless/virtual/mac80211_hwsim.h", "net/veth.c",
                   "../net/qrtr/tun.c", "../net/qrtr/qrtr.h"):
        shutil.copy(kernel / "linux/drivers" / source, extra)
    (extra / "Kbuild").write_text("obj-m := mac80211_hwsim.o veth.o qrtr-tun.o\nqrtr-tun-y := tun.o\n")
    run("make", "-s", "-C", kernel / "kernel", f"M={extra}", "ARCH=arm", "CROSS_COMPILE=" + os.environ.get(
        "CROSS_COMPILE", "arm-linux-gnueabihf-"), "modules")
    shutil.copytree(kernel / "modules/lib/modules", guest / "usr/lib/modules", symlinks=True, dirs_exist_ok=True)
    release = (kernel / "kernel/include/config/kernel.release").read_text().strip()
    for module in extra.glob("*.ko"):
        shutil.copy(module, guest / "usr/lib/modules" / release)
    run("depmod", "-b", guest, release)

    for name, text in UNITS.items():
        path = etc / "systemd/system" / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
    for name in MASKED:
        (etc / f"systemd/system/{name}.service").unlink(missing_ok=True)
        (etc / f"systemd/system/{name}.service").touch()
    run("systemctl", f"--root={guest}", "preset-all", capture_output=True)
    for name, target in (("default.target", "/usr/lib/systemd/system/multi-user.target"),
                         ("multi-user.target.wants/guest-test.service", "../guest-test.service")):
        link = etc / "systemd/system" / name
        link.unlink(missing_ok=True)
        link.symlink_to(target)
    home = guest / "root"
    (home / "scenario").write_text(SCENARIO)
    (home / "scenario").chmod(0o755)
    if alone:
        (home / f"{alone}-alone").write_text(LOCATION if alone == "location" else "")
    if alone == "location":
        (guest / "usr/bin/curl").write_text(BEACONDB)
        (guest / "usr/bin/curl").chmod(0o755)
    (home / "lease").write_text("""#!/bin/busybox sh
[ "$1" = bound ] || exit 0
ip addr add $ip/24 dev $interface; ip route add default via $router\n""")
    (home / "lease").chmod(0o755)
    (home / "hostapd.conf").write_text(r"""interface=wlan1
driver=nl80211
ssid2=P"It's \"far\" \xc3\xa9"
hw_mode=g
channel=6
ieee80211n=1
wpa=2
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
wpa_passphrase=right password
""")
    (home / "hubs.conf").write_text("interface=wlan1\ndriver=nl80211\nhw_mode=g\nchannel=6\nbssid=02:00:00:00:01:00\n" + "bss={}\n".join(
        f"ssid={name}\nwpa=2\nwpa_key_mgmt=WPA-PSK\nrsn_pairwise=CCMP\nwpa_passphrase=right password\n"
        for name in ("Hub one", "Hub two", "Hub three_nomap")).format("far2", "far3"))
    # "Trap" says WPA3 with another password than its WPA2, as a hub with a fault would.
    for name, ssid, keys, more in (("wpa3", "New hub", "SAE", "ieee80211w=2\nsae_password=right password\n"),
                                   ("both", "Both", "WPA-PSK SAE", "ieee80211w=1\nwpa_passphrase=right password\n"),
                                   ("trap", "Trap", "WPA-PSK SAE", "ieee80211w=1\nwpa_passphrase=right password\n"
                                                                   "sae_password=something else\n")):
        (home / f"{name}.conf").write_text(f"""interface=wlan1
driver=nl80211
ssid={ssid}
hw_mode=g
channel=6
ieee80211n=1
wpa=2
wpa_key_mgmt={keys}
rsn_pairwise=CCMP
sae_pwe=2
sae_require_mfp=1
{more}""")
    (home / "station.conf").write_text('network={\n ssid=P"Phone\'s own"\n psk="phone password"\n}\n')
    image = top / "root.ext4"
    image.unlink(missing_ok=True)
    with open(image, "wb") as file:
        file.truncate(500 << 20)
    run("mke2fs", "-q", "-t", "ext4", "-d", guest, image)
    return image


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--work", type=Path, default=Path(os.environ.get("WORK", Path.home() / ".cache/openflip")))
    parser.add_argument("--kernel", type=Path, required=True)
    parser.add_argument("--supplicant", type=Path)
    parser.add_argument("--vpn", dest="alone", action="store_const", const="vpn", help="the tunnel alone")
    parser.add_argument("--location", dest="alone", action="store_const", const="location", help="GeoClue alone")
    args = parser.parse_args()
    top, kernel = args.work.resolve() / "radio-guest", args.kernel.resolve()
    top.mkdir(parents=True, exist_ok=True)
    image = assemble(top, programs(top), kernel, args.supplicant, args.alone)
    machine = ["qemu-system-arm", "-M", "virt", "-cpu", "cortex-a7", "-smp", "2", "-m", "512", "-nographic",
               "-no-reboot", "-nic", "none", "-kernel", kernel / "zImage",
               "-append", "console=ttyAMA0 root=/dev/vda rw loglevel=4 systemd.show_status=0",
               "-drive", f"file={image},format=raw,if=none,id=disk", "-device", "virtio-blk-device,drive=disk"]
    log = []
    with subprocess.Popen([str(part) for part in machine], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, errors="replace") as guest:
        for line in guest.stdout:
            print(line, end="", flush=True)
            log.append(line.strip())
    passed = sum(line.startswith("PASS ") for line in log)
    if "GUEST_DONE 0" not in log or any(re.match("FAIL ", line) for line in log):
        sys.exit("The guest did not pass")
    print(f"OPENFLIP_RADIO_GUEST_OK {passed} checks")


if __name__ == "__main__":
    main()
