# Connections of the handset system

Mobile data, Wi-Fi, hotspot, Bluetooth, location and the time on the Nokia 2720 Flip. How the radios start and how to test them is in [Radio bring-up](radio-bringup.md). **Nothing on this page has run on the phone yet**, except that Wi-Fi with this driver and this supplicant joined a network in the [RAM trial](wifi-handset-trial.md).

`openflip-device` owns all of it ([radio.c](../native/device/radio.c), [wifi.c](../native/device/wifi.c), [bluetooth.c](../native/device/bluetooth.c)). The shell and apps use `org.openflip.Device1` through [client.h](../native/device/client.h). On the phone `openflip-device set radio wifi on`, `openflip-device wifi scan` and so on do the same from a terminal.

## Switches

All radios are **off until somebody turns them on** with `SetRadio`. The choice is kept over a restart. Flight mode turns off all transmitters and brings back what was on. The hotspot is never turned on again by itself.

Each radio reports one state: off, starting, on, joining, online, wrong password, no address or failed. A start that never worked stays failed until the owner tries again. A radio that worked and then died is started again at most three times an hour.

## Wi-Fi

* 2.4 GHz only. Open networks and WPA2 with a password. Networks that offer WPA2 and WPA3 together work through WPA2. **WPA3 alone does not**: `wcn36xx` has no protected management frames. Company networks (EAP) and WEP are refused.
* Saved networks are in `/var/lib/openflip/wifi/networks.conf`, readable by root only. A new network is saved only after it accepted the password.
* A wrong password, a network that gives no address (20 seconds) and any other failure (30 seconds) are told apart.
* The phone looks for saved networks less and less often, and not at all while the screen is dark. The radio sleeps between beacons. In standby the connection ends and comes back after waking.
* Channels follow the world-wide setting (00) and the country that access points announce. On channels 12 and 13 the phone only listens until it has heard an access point there.
* Names may hold any bytes. Control characters and bytes that are not UTF-8 are shown as `?`.

## Mobile data

ModemManager connects and says which address the operator gave. `openflip-device` writes that into `/run/systemd/network/50-openflip-mobile.network` and systemd-networkd applies it. Wi-Fi has metric 600 and mobile data 2000, so Wi-Fi goes first whenever it is there. ModemManager never changes routes itself.

| Setting | First value | Meaning |
| --- | --- | --- |
| `mobile_data` | 1 | connect when registered |
| `mobile_roaming` | 0 | also on a foreign network |
| `apn`, `apn_user`, `apn_password` | none | the owner's own access point |

Without an own access point the phone takes the operator's from the [provider list](https://gitlab.gnome.org/GNOME/mobile-broadband-provider-info) (360 KB, 57 KB compressed), tries its next entry after a refusal and then an empty name, which most LTE networks accept. A failed connection is tried again after 15 seconds, later up to every half hour.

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

## Location

The modem contains the GPS receiver. ModemManager offers it on each modem as `org.freedesktop.ModemManager1.Modem.Location`: `Setup(sources, signal)`, `GetLocation()` and `InjectAssistanceData()` for the satellite forecast file (XTRA) named in `AssistanceDataServers`. Apps must not get that interface. A location service, which asks the owner first, should

1. require the mobile network switch to be on, since the modem is off otherwise,
2. call `Setup` with GPS raw (4) and, for a first rough place, 3GPP (1),
3. fetch the forecast file when online and older than a day, over HTTPS where the server has it,
4. call `Setup(0, false)` when the last app stops asking, or the receiver drains the battery.

This service is not written yet. Nothing turns the receiver on today.

## Time

systemd-timesyncd sets the clock once there is a network. Until then the operator's time (NITZ) is used. The phone's own counter cannot be set, so `openflip-device` keeps the difference between counter and time and applies it at the next start. The time zone that an operator sends is not applied.

## Packages

[handset-radio.fragment](../configs/handset-radio.fragment) holds the Buildroot options. Merge it over `openflip_defconfig`:

```sh
out=$(mktemp -d); br=$WORK/buildroot-2026.11
CONFIG_=BR2_ KCONFIG_CONFIG=$out/merged $br/support/kconfig/merge_config.sh -m \
    configs/openflip_defconfig configs/handset-radio.fragment
make -C $br O=$out BR2_EXTERNAL=$PWD BR2_DEFCONFIG=$out/merged defconfig
python3 scripts/check-config.py $out/merged $out/.config
```

ModemManager is built without polkit, and its own D-Bus policy lets every user send requests. [openflip-radio.conf](../board/nokia-beatles/handset/rootfs/etc/dbus-1/system.d/openflip-radio.conf) takes that back for ModemManager and BlueZ. Only root, and the phone service through its own policy, may use them.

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
