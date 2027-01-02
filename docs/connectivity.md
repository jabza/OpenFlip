# Connections of the handset system

Mobile data, Wi-Fi, hotspot, Bluetooth, location and the time on the Nokia 2720 Flip. How the radios start and how to test them is in [Radio bring-up](radio-bringup.md). **On the phone, only Wi-Fi with WPA2 has run so far.** What was seen is in [What works](hardware.md).

`openflip-device` owns all of it ([radio.c](../native/device/radio.c), [wifi.c](../native/device/wifi.c), [bluetooth.c](../native/device/bluetooth.c), [vpn.c](../native/device/vpn.c), [location.c](../native/device/location.c)). The shell and apps use `org.openflip.Device1` through [client.h](../native/device/client.h). On the phone `openflip-device set radio wifi on`, `openflip-device wifi scan` and so on do the same from a terminal.

## Switches

All radios are **off until somebody turns them on** with `SetRadio`. The choice is kept over a restart. Flight mode turns off all transmitters and brings back what was on. The hotspot is never turned on again by itself.

Each radio reports one state: off, starting, on, joining, online, wrong password, no address or failed. A start that never worked stays failed until the owner tries again. A radio that worked and then died is started again at most three times an hour. Turned on while its processor is still going down, the first start can fail at once. Then a second one follows two seconds later by itself.

The **first start since the phone was switched on takes up to half a minute**, because the processor of Wi-Fi and Bluetooth calibrates the radio. If that doesn't end, Wi-Fi hears no network, so [radio.sh](../board/nokia-beatles/handset/rootfs/usr/libexec/openflip/radio.sh) starts the processor once more.

## Wi-Fi

* 2.4 GHz only. Open networks, WPA2 and WPA3 with a password. Company networks (EAP) and WEP are refused.
* **WPA3 is untested on the phone.** It needs protected management frames (802.11w), which mainline's `wcn36xx` does not offer. [Kernel patch 0402](../board/nokia-beatles/handset/patches/0402-wcn36xx-protected-management-frames.patch) lets mac80211 do them in software. Qualcomm's own driver for this chip family has both, so the radio itself is able to.
* Where a network offers WPA3 and WPA2, the phone tries WPA3 first. If that fails for any reason within 15 seconds, it uses WPA2, as before, and keeps to what worked. A network saved with WPA3 never goes back to WPA2 by itself: forget it and join again. WPA2 leaves 802.11w off, so nothing changes for it.
* Saved networks are in `/var/lib/openflip/wifi/networks.conf`, readable by root only. A new network is saved only after it accepted the password.
* Some routers say nothing to a wrong WPA3 password. Where there is WPA3 alone, the phone then reports a failure after 30 seconds and not a wrong password.
* A wrong password, a network that gives no address (20 seconds) and any other failure (30 seconds) are told apart.
* The phone looks for saved networks less and less often, and not at all while the screen is dark. The radio sleeps between beacons.
* **Asleep, the phone stays joined**, so that a message can wake it. `radio.sh wifi-prepare` asks for that with `iw phy … wowlan enable any`, because Linux otherwise leaves the network at each sleep and comes back after it. The radio answers who asks for the phone's address by itself and throws other broadcasts away. Each packet for the phone itself wakes it. [Kernel patch 0404](../board/nokia-beatles/handset/patches/0404-wcn36xx-stay-joined-while-the-host-sleeps.patch) mends what stood in the way. If the radio refuses, the phone leaves the network as before. On the phone it stayed joined through every sleep. It slept for 60 of 75 seconds with nothing sent to it, and for 48 with a ping every 30 seconds, each answered within a quarter of a second.
* Channels follow the world-wide setting (00) and the country that access points announce. On channels 12 and 13 the phone only listens until it has heard an access point there.
* Names may hold any bytes. Control characters and bytes that are not UTF-8 are shown as `?`.

### Testing WPA3 on the phone

`iw phy | grep CMAC` must name a cipher, or the kernel lacks patch 0402. Join a network that offers WPA3 alone and look at `dmesg`. The lines come in this order. The first one missing is the step that failed.

| Line in `dmesg` | If something else is there |
| --- | --- |
| `wlan0: authenticated` | **WPA3 itself (SAE) failed.** `authentication with … timed out`: no answer. `denied authentication (status 15)` or `(status 1)`: wrong password |
| `wlan0: associated` | `denied association (code=31)`: the router and the phone disagree about **802.11w** |
| no `deauthenticat…` within ten seconds of it | the handshake failed, most likely over the **802.11w** key for broadcasts |
| `wcn36xx: first protected management frame: …` | may be missing until the router sends one, for example when it restarts. If it never comes, the firmware drops them: the connection works, perhaps slower |

An address and data come after that and work the same as with WPA2. Then leave it connected for an hour, load a large file and restart the router: the phone should notice and join again. `rejected association temporarily` while joining again is normal.

The supplicant is silent on purpose, since its log has names in it. To hear it until the next restart, with `SME:`, `WPA:` and `CTRL-EVENT-` lines in `journalctl -u openflip-wifi`, turn Wi-Fi off, do this and turn it on:

```sh
mkdir -p /run/systemd/system/openflip-wifi.service.d
cat > /run/systemd/system/openflip-wifi.service.d/log.conf <<END
[Service]
ExecStart=
ExecStart=/usr/sbin/wpa_supplicant -i wlan0 -D nl80211 -c /var/lib/openflip/wifi/networks.conf
END
systemctl daemon-reload
```

There `CTRL-EVENT-AUTH-REJECT … auth_type=3` is SAE, and `CTRL-EVENT-ASSOC-REJECT … status_code=31` or `Failed to configure IGTK to the driver` is 802.11w.

## Mobile network

* `openflip-modem.service` starts the modem's processor at boot, because all sound needs it, **with the transmitter off**. The switch `cellular` starts and stops ModemManager. Off and flight mode stop it, and its stop step turns the transmitter off. The processor keeps running. A modem that doesn't start neither fails nor delays the boot. `openflip.modem=0` on the kernel command line leaves it off, and then there is no sound.
* `openflip-phone` owns the rest: it enables the modem, registers, and keeps the switches for mobile data and roaming and the access point. The device service never connects.
* Only `openflip-phone` turns the mobile network on and off. It keeps the owner's choice and turns back what `openflip-device set radio cellular` says. In Settings it goes with flight mode. On the command line: `busctl call org.openflip.Phone1 /org/openflip/Phone1 org.openflip.Phone1 Radio b true`, or `false`.
* Whenever ModemManager has a connected bearer, `openflip-device` writes its address, name servers and packet size into `/run/systemd/network/50-openflip-mobile.network` and systemd-networkd applies it. The file goes away with the connection. Only the first bearer counts, so a second one for MMS isn't used for the internet. If the MMS bearer is the only one, it is.
* Wi-Fi has metric 600 and mobile data 2000, so Wi-Fi goes first whenever it is there.
* `cellular` says `starting` until the modem is there, then `on`, and `online` once it is registered or connected.

## Hotspot

* WPA2, channel 6, IPv4, one radio: **Wi-Fi and hotspot exclude each other**. Turning the hotspot on stops Wi-Fi and turning it off brings it back.
* Name and password are set with `SetHotspot`. Without a password ten random letters are made on first use and kept.
* Devices get 192.168.72.x from systemd-networkd and ask the phone for names. The [nftables rules](../board/nokia-beatles/handset/rootfs/etc/nftables/openflip-hotspot.nft) let them reach the mobile network and nothing else on the phone. The rules and the forwarding go away with the hotspot.
* It turns itself off after ten minutes without a device. The phone does not sleep while it is on.

## Bluetooth

The owner picks a device and pairs. The phone says it has neither display nor keys, which gives "just works" pairing. A numeric question is accepted only for the picked device and only while pairing. Old headsets get the PIN 0000. Requests from any other device are refused. Keyboards are not supported.

**What plain BlueZ gives:** scanning, pairing, connecting, and the remote control keys of headphones. It carries **no sound**.

* Music (A2DP) needs a program that encodes SBC and offers itself to BlueZ as an endpoint. Buildroot has bluez-alsa 4.3.1 for that. It uses GLib, which ModemManager and BlueZ bring anyway, plus the small `sbc` library, and presents the headphones as an ALSA device. SBC is the cheapest codec for this processor. This is the recommended way.
* Calls (HFP) have two halves. bluez-alsa can speak the headset's commands over RFCOMM. The voice cannot pass through Linux, because `btqcomsmd` has no voice channel: the DSP has to send it to the Bluetooth core itself (kernel patch 0216).

`bluetooth_audio` in the state says that a device that can play sound is connected.

## VPN

WireGuard only, one tunnel at a time. A configuration is the text of a `wg-quick` file, at most 4 KB with up to 8 peers. `openflip-device vpn add NAME < file.conf`, then `vpn on NAME`. The switch is kept over a restart.

On the phone it's Settings, Network, VPN ([vpn.c](../native/vpn.c)). **Add from card** lists the `.conf` files right on the memory card that have an `[Interface]` in them. For Proton VPN, sign in at account.protonvpn.com on a computer, choose Downloads, WireGuard configuration, and copy the file to the card. Each file is one server. Delete it from the card afterwards, because it holds the key.

* **Strict.** Every value is checked and printed again. Commands (`PostUp` and the like), `Table`, `FwMark` and unknown settings are refused, with the number of the line. `/var/lib/openflip/vpn` holds the files, readable by root only.
* **Routes** are those of `wg-quick`: everything that is not the tunnel's own traffic asks the tunnel's routes first, except for devices in the same network, such as the router or a printer. If a tunnel takes all of IPv4 but no IPv6, or the other way round, the other one is unreachable and not open.
* **Names** go to the tunnel's name server alone if the configuration has one. The Wi-Fi network's own setting for that is taken back meanwhile, which renews the Wi-Fi address once. **Without a `DNS` line the router or the operator still sees which names are asked.**
* **The server's own name** is asked from the Wi-Fi or mobile network below the tunnel, again after each change of network and every 10 seconds until there is an answer. Wi-Fi's name server answers for that one name only. systemd-networkd never sees the name, because it would ask through the tunnel that needs the answer.

| `vpn` | Meaning |
| --- | --- |
| starting | waits for a network |
| joining | waits for the server |
| online | the server answered within the last 3 minutes. Not checked again until the network changes |
| failed | no answer for about 45 seconds. It is still tried, once a minute. Or the kept configuration is broken |

**Switched on, it stays closed.** From that moment a rule of the service's own sends everything nowhere that is not the tunnel's own traffic, not for the same network and not taken by the tunnel ([netlink.c](../native/device/netlink.c)). It doesn't depend on the tunnel, on systemd-networkd or on the service itself: it holds without a network, without an answer, if the tunnel can't be made or is taken away, if the kept configuration is broken, while one tunnel replaces another, and after the service crashed. After a restart of the phone it's there before the first radio. Traffic goes out directly in these cases:

* after the tunnel was switched off or forgotten,
* to devices in the same network, such as the router,
* what a tunnel for some addresses only (an office's) doesn't ask for,
* what such a tunnel does ask for, while it isn't there yet or its interface is missing. Only a tunnel for everything is held closed,
* for devices on the **hotspot**. They use the mobile network as before, not the tunnel.

Until commit `5e363ea` none of this worked on the phone: systemd-networkd couldn't read the folder that the service made for it, so there was no tunnel, and traffic went around it. `python3 tests/device-radio-guest.py --kernel DIR --vpn` shows all of the above with a real tunnel in the emulator, in three minutes.

## Location

[GeoClue](https://gitlab.freedesktop.org/geoclue/geoclue) finds the phone, as on other Linux systems. It weighs what the satellites, the Wi-Fi routers and the radio masts nearby say. `openflip-device` gives it the satellites and answers what it asks about routers and masts. It's also the only one that may ask GeoClue for a place, so that one service keeps the rule of who may know.

A program switches it on with `Location(true)` and reads `Position()`. In the shell that's `place_get()`. It ends when the program switches it off or goes away, and when the last one has left, GeoClue and the receiver end too. Only root and the group `openflip` may ask, and they have to ask the owner first. Positions never reach the state, the signals or the journal.

| Source | Needs | Accuracy | First place |
| --- | --- | --- | --- |
| Wi-Fi routers nearby that the phone knows | Wi-Fi on. No network | About 20 to 100 m | 1.5 seconds |
| Routers that it doesn't know, from [BeaconDB](https://beacondb.net) | Wi-Fi on, and any network | As BeaconDB says | 1.5 seconds, and what BeaconDB takes to answer |
| Radio masts, the same way | The mobile network | 300 m to some kilometres | |
| Satellites, the modem's receiver | The sky. No SIM card, no mobile network, also in flight mode | 3 to 50 m | Half a minute to some minutes |
| The last known place, `/var/lib/openflip/location` | | As it was, with its time | At once |

The times for Wi-Fi are from a PC, with the real GeoClue and a made-up Wi-Fi that answers at once. The phone has to listen on every channel first, which takes some seconds more. Nobody has timed any of this on the phone yet.

* **The receiver** is in the modem's processor, which runs anyway for the sound. [gps.c](../native/device/gps.c) talks to it by itself (QMI's LOC service over QRTR), without ModemManager, which only runs while the mobile network is on. Whether the modem finds satellites with its transmitter off is for `phone-check.sh place` to show.
* **A faster start.** The receiver gets the time, the rough place from Wi-Fi, and a satellite forecast (XTRA). For the forecast the service fetches the file that the modem names, usually from Qualcomm, once a day when online and only while somebody looks for the place. It tries https first. That server sees the phone's internet address and nothing else. A forecast of up to 7 days is used.
* **The phone learns.** While satellites or BeaconDB say where it is, it remembers which routers are around: the address, the place, and how far it's heard. It never keeps a name. After two different days it believes what it learned. Two in sight that agree are enough to answer without asking anybody. A router that moved is forgotten. The list is in `/var/lib/openflip/nearby`.
* **BeaconDB** is filled by volunteers and young. In many streets it knows no router yet, and then only a mast or the satellites help there until the phone has learned the place. It is asked only for what the phone can't answer, and not while satellites do. It gets the addresses and strengths of at most 24 routers and 2 masts. Names don't leave the phone, nor does anything that says whose it is, but BeaconDB sees the internet address. Routers whose name ends in `_nomap` are left out. **Online lookup** in Settings, Location turns it off, as does `openflip-device location lookup off`. What the phone found out by itself is never sent there.
* **Forget places** there deletes the last known place, the list of routers and the places that the tools remember.
* **Standby ends it.** With a dark screen and nothing that keeps the phone awake, the search ends until the phone is in use again. Navigation with a dark screen needs an inhibitor.
* **GeoClue sees no network** but this phone: its unit allows only local addresses. It asks [nearby.c](../native/device/nearby.c), which listens inside the phone only while somebody looks for the place, at an address with a password that changes each time the phone starts.

`location` is `starting` while it looks, `online` with a place from the last minute, and `failed` if there's nothing it could find a place with: no receiver, and no Wi-Fi or mobile network. Each search leaves one line in the journal: how long it took, how many satellites it heard, and how well. If it heard nothing because the receiver was not there, did not answer or refused, the line says which.

## Time

systemd-timesyncd sets the clock once there is a network, and asks again after ten seconds if the first question fails. Until then the operator's time (NITZ) is used. The phone's own counter cannot be set, so `openflip-device` keeps the difference between counter and time and applies it at the next start. The time zone that an operator sends is not applied.

With Automatic off, `SetTime` makes the owner's time stay. The service then ignores the operator's time, stops timesyncd and leaves the file `/var/lib/openflip/device/clock-by-hand`. While that is there, systemd doesn't start timesyncd with a network. An answer that timesyncd got just before it stopped is put right again. Turning Automatic on deletes the file, and starts timesyncd if Wi-Fi or the mobile network is on. Tested on a PC against a made-up systemd and ModemManager, not on the phone.

## Packages

[handset-radio.fragment](../configs/handset-radio.fragment) holds the Buildroot options. Merge it over `openflip_defconfig`:

```sh
out=$(mktemp -d); br=$WORK/buildroot-2026.11
CONFIG_=BR2_ KCONFIG_CONFIG=$out/merged $br/support/kconfig/merge_config.sh -m \
    configs/openflip_defconfig configs/handset-radio.fragment
make -C $br O=$out BR2_EXTERNAL=$PWD BR2_DEFCONFIG=$out/merged defconfig
python3 scripts/check-config.py $out/merged $out/.config
```

ModemManager is built without polkit, and its own D-Bus policy lets every user send requests. [openflip-radio.conf](../board/nokia-beatles/handset/rootfs/etc/dbus-1/system.d/openflip-radio.conf) takes that back for ModemManager, BlueZ and GeoClue. Only root, and the phone service through its own policy, may use them. GeoClue may ask ModemManager for the masts in reach, and nothing else.

The older [connectivity.fragment](../board/nokia-beatles/connectivity.fragment) is an offline check of a smaller set, where everything stays masked. `bash scripts/connectivity-config.sh --check` checks it. It is not part of the handset system.

## Isolated package build

On the WSL `OPENFLIP_BUILD` ext4 volume, the [build helper](../scripts/connectivity-build.sh) uses the pinned source and tools under `/mnt/wsl/openflip-build/work`. It creates a private output, copies seven external-tree inputs and the download cache, and uses Buildroot's source checks for additional archives. It limits package builds to three workers and leaves the normal rootfs, WPE SDK and project snapshots alone.

```sh
bash scripts/connectivity-build.sh --build
# Replace the example with the directory printed after CONNECTIVITY_OUT.
bash scripts/connectivity-build.sh --check /mnt/wsl/openflip-build/connectivity.XXXXXXXX
python3 tests/connectivity-build.py /mnt/wsl/openflip-build/connectivity.XXXXXXXX
```

Use `--resume DIR` only for an interrupted build with unchanged inputs. The helper requests individual package targets and applies the connectivity guard directly to their private `output/target`. It skips filesystem generation and the native shell hook. Treat incomplete output as unguarded. Wait for `OPENFLIP_CONNECTIVITY_BUILD_OK`. Verification reads ARM ELF metadata and system files without executing the programs. No target directory from this check is suitable for boot or installation.

The first build and independent recheck passed. The eight ARM hard-float executables total **4,776,188 bytes** before filesystem stripping, excluding libraries and plug-ins. The checker found their direct dependencies, the Qualcomm SoC plug-in, its udev rules and all seven masks. Tests on a disposable copy rejected a missing mask, missing `qmicli`, a missing Qualcomm plug-in, an additional D-Bus launcher, a supplicant configuration and an unexpected firmware-directory file.

| Package group | Verified executables | Bytes |
| --- | --- | ---: |
| Cellular | `ModemManager`, `mmcli`, `qmicli` | 3,291,952 |
| QRTR | `qrtr-cfg`, `qrtr-lookup` | 29,756 |
| Wi-Fi | `iw`, `wpa_supplicant`, `wpa_cli` | 1,454,480 |

The private package tree also contains 43 ModemManager plug-ins and the `qmi-firmware-update` utility. Exclude the updater and review the minimum plug-in set when preparing a phone image.
