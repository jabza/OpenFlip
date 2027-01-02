# Radios of the Nokia 2720 Flip: how they start and how to test them

Modem, mobile data, Wi-Fi, hotspot, Bluetooth, location and time on the TA-1168 (MSM8905, 512 MB). [Connectivity](connectivity.md) says what the owner gets and what an app can use.

**State:** built, and tested without the phone. Wi-Fi alone has run on the phone in an [earlier RAM trial](wifi-handset-trial.md), with other programs around it. Everything else on this page has never met the hardware. Only the modem's processor starts with the phone, with its transmitter off, because it carries the sound.

## Who starts what

`openflip-device` starts and stops four systemd units. Each pulls in what it needs, and that goes away again with the last unit that needs it.

| Owner's switch | Unit | Pulls in |
| --- | --- | --- |
| none, it starts with the phone | `openflip-modem.service` | `openflip-rmtfs`, `openflip-firmware` |
| Mobile network | `ModemManager.service` | |
| Wi-Fi | `openflip-wifi.service` | `openflip-wcnss`, `openflip-firmware` |
| Hotspot | `openflip-hotspot.service` | `openflip-wcnss`, `openflip-firmware` |
| Bluetooth | `bluetooth.service` | `openflip-wcnss`, `openflip-firmware` |
| Flight mode | stops all four, and starts them again after | |

systemd-networkd, resolved and timesyncd start together with the first of them. A [preset](../board/nokia-beatles/handset/rootfs/usr/lib/systemd/system-preset/20-openflip-radio.preset) keeps all of these out of the boot. `qcom_wcnss_pil` and `qcom_q6v5_mss` are [blacklisted](../board/nokia-beatles/handset/rootfs/usr/lib/modprobe.d/openflip-radio.conf), because udev would otherwise load them and the first one starts its processor at once.

The steps that are more than one command are in [radio.sh](../board/nokia-beatles/handset/rootfs/usr/libexec/openflip/radio.sh).

### Modem

1. `run-factory-modem.mount` and `run-factory-persist.mount`: partition 22 (vfat) and 29 (ext4, `noload`), read only, below `/run/factory`. A udev rule gives them their names and looks only at the built-in eMMC.
2. `openflip-firmware`: links to `mba.*`, `modem.*`, `wcnss.*` and the Wi-Fi calibration in `/run/openflip-firmware`, which `firmware_class.path` points to.
3. `openflip-rmtfs`: serves modemst1, modemst2, fsg, fsc and tunning, and no other partition. `/dev/rmtfs` holds links to just these five and systemd lets the process open nothing else. The modem of this phone stops by itself without tunning, which holds what the factory gave it: its numbers and radio calibration. So systemd opens it for reading only, and the modem gets a copy in memory (3 MiB) whose changes end with the service. The service needs `CAP_NET_ADMIN`, because the kernel gives away the low QRTR ports for no less. rmtfs 1.3 calls `fdatasync` after every write before it answers the modem. The package's own unit and udev rule, which would offer every partition at boot, are masked.
4. `openflip-modem`: loads `qcom_q6v5_mss`, starts the processor, waits for QMI over QRTR, notes the mode it began in, and turns the transmitter off. If that fails it stops the processor again, and tries anew after five seconds, then less and less often, in the end every ten minutes.
5. `ModemManager`: before it starts, `radio.sh modem-ready` opens the BAM-DMUX data channel (without `wwan0` ModemManager finds no modem) and, if the firmware left it open, chooses the first SIM card with a phone application. ModemManager then turns the transmitter on.

Switching the mobile network off stops ModemManager and turns the transmitter off. The last step looks whether the modem really went silent, tries for ten seconds, and otherwise starts the modem anew, which begins silent. The processor runs on for the sound. At shutdown it stops before rmtfs, so its last writes arrive. `openflip.modem=0` on the kernel command line leaves all of it off for a test.

No program here sends, repeats or stores a SIM PIN. A locked card stays in the state "on" until the phone service unlocks it with what the owner typed.

If the modem crashes, the kernel starts it again, but without its data channel and without a word about its transmitter. The sound card goes with the modem, which tells `openflip-device`. If systemd still takes `openflip-modem` for running two seconds later, `openflip-device` restarts it, and ModemManager with it, at most three times an hour. If only ModemManager loses the modem, it restarts that alone.

The kernel lets a modem stop only when the last program has let go of its sound card. A program that plays notices that the card is gone, but one that has paused, such as a film in the browser, doesn't. Until somebody closed that page, there would be no modem and no calls. So stopping the modem ends such a program after three seconds. The page then says that it ended, and can be loaded again.

**Sound needs this processor too.** The audio DSP is part of the modem. So `openflip-modem.service` runs in flight mode too, and the transmitter stays off until ModemManager turns it on. Between the start of the processor and step 4 the firmware decides by itself whether it transmits. Measure this (test 4 below).

### Wi-Fi and Bluetooth

One processor (WCNSS, WCN3620 radio) serves both. Loading `qcom_wcnss_pil` starts it and removing it stops it. Mainline brings no address for either radio:

* Wi-Fi takes `Intf0MacAddress` from `wlan_mac.bin` on persist, else a made-up local one that is kept in `/var/lib/openflip/wifi/address`.
* Bluetooth takes the one in `.bt_nv.bin` on persist, else a made-up one that is kept with the settings. `openflip-device` hands it to the kernel over the management socket, because `hci0` stays unconfigured without it.

### Kernel

[0401](../board/nokia-beatles/handset/patches/0401-wcn36xx-ignore-5-ghz-scan-packets-on-wcn3620.patch) keeps mac80211 from warning about 5 GHz packets that a WCN3620 cannot have received. [0102](../board/nokia-beatles/handset/patches/0102-qcom-smd-sleep-and-wake.patch) lets a message from the modem wake the phone. In the sound test of 2 January 2027 stopping the modem made the kernel panic, because that patch's wakeup source was removed twice. Every power off and every crash of the modem would have ended like that. The patch now puts the wakeup source away first, and the next image stopped the modem without a panic. [0115](../board/nokia-beatles/handset/patches/0115-clk-fix-clk-not-being-unlinked-from-consumers-list.patch), from the Linux list, mends a worse one: at every stop of the modem Linux wrote a pointer into freed memory, exactly where the allocator keeps its list. The release candidate of 2 January 2027 gave two page dumps after such stops and restarted minutes later, as YouTube opened. An emulated sound processor and a kernel with a memory checker (KASAN) showed the write, and no longer do. With the patch the phone stopped the modem three times in one start, and a kernel that checks its memory found nothing wrong. The pinned board description already enables both processors, so the radios need no overlay.

**Left out: memshare.** Some modems ask Linux for memory for GPS with the QMI service of the same name. The reference system has working GPS on this phone without it, and it is 1,100 lines outside mainline plus 2 MiB of memory. If GPS never gets a fix, take msm8916-mainline a47a49e5fe0b with binding 4bdf3f3e1d1a.

## Tests without the phone

| Command | Covers |
| --- | --- |
| `python3.12 -B tests/device-radio.py` | the service with made-up neighbours: nothing on until asked, kept choices, flight mode, wrong password, no address, saved and hostile network names, hotspot, pairing, data, time |
| `python3.12 -B tests/device-radio-system.py` | `radio.sh` with made-up tools, valid units, nothing enabled at boot, partition names, D-Bus access |
| `python3 tests/device-radio-guest.py --kernel DIR` | the real service, units, network files, rules and programs in an emulated ARM computer with the handset kernel and two simulated radios (`mac80211_hwsim`): a wrong and a right password, an address, flight mode, joining again, mobile data next to Wi-Fi, and another device on the hotspot |
| `python3 tests/modem-stop.py --kernel zImage --root DIR` | the real kernel with made-up shared memory: the modem's channels and their wakeup source go and come back, three times |
| `python3 scripts/handset-kernel.py` | the patch applies and every option survives |

## Tests on the phone

Go in this order and stop at the first failure. `journalctl -b -u 'openflip-*' -u ModemManager` shows what the units said. The kernel prints radio addresses into its log, so read that before sharing it.

1. **Everything off.** Start the phone with all switches off. `openflip-device status` shows `off` for wifi, bluetooth, cellular and hotspot. `cat /sys/class/remoteproc/*/state` prints nothing or `offline`, and `systemctl is-active openflip-rmtfs systemd-networkd` prints `inactive` twice.
2. **Wi-Fi.** `openflip-device set radio wifi on`, `wifi scan`, `wifi list`, `wifi join NAME`. Pass: `wifi online` within 30 seconds and a page opens. Then try a wrong password (`wrong-password`), switch off and on (joins by itself), and restart the phone (joins by itself).
3. **Bluetooth.** `set radio bluetooth on`, `bluetooth scan on`, `bluetooth list`, `bluetooth pair ADDRESS`. Pass: `bluetooth on`, the headphones are listed as paired and connected, and connect again after both were off. There is no sound yet. Also with Wi-Fi on at the same time.
4. **Modem, silent.** Only with the calibration backup at hand and verified. A [RAM test](image.md#a-ram-test) with `--modem` can't write the calibration: the kernel refuses every write to the phone's storage, and `rmtfs -r` keeps the modem's changes in memory. First see that `cat /sys/block/mmcblk0/force_ro` says 1 and `systemctl cat openflip-rmtfs` shows `-r`. Then `systemctl start openflip-modem`. Pass: it ends without an error and `qmicli -d qrtr://0 --dms-get-operating-mode` says `low-power`. Note how long the start takes. Then `systemctl stop openflip-modem`: the processor is `offline` and rmtfs is gone. Repeat five times and compare modemst1, modemst2, fsg and tunning with the backup. After a RAM test none may differ. On an installed phone modemst1 and 2 may, the others may not.
   `journalctl -u openflip-modem` says in which mode the firmware began, before it was told to be silent. Without a SIM card it only listens in any mode. On 2 January 2027 it began as `shutting-down`, so silent, without a card. If it begins as `online`, flight mode isn't kept for a second or two after a start with a card, and that has to change.
5. **Network.** With a SIM card and the owner's yes to transmitting. In a RAM test ModemManager doesn't start before `touch /run/openflip-may-transmit`. Turn flight mode off in Settings, or on the command line as in [Connections](connectivity.md#mobile-network). Pass: `mmcli -m any` shows the operator and `registered` or `connected` within two minutes, `cellular online`, and with Wi-Fi off a page opens. `ip route` shows metric 2000 on `wwan0`.
6. **PIN.** With a locked SIM card the state stays `on`, and the number of tries that `qmicli -d qrtr://0 --uim-get-card-status` shows never falls by itself, also after three restarts.
7. **Flight mode.** `set radio flight on`: both processors `offline` within 20 seconds (the modem stays up if sound uses it, with mode `low-power`). `set radio flight off` brings back what was on.
8. **Hotspot.** `set radio hotspot on`. Another device joins, gets 192.168.72.x and opens a page over mobile data. With no device joined it is off after ten minutes, and Wi-Fi comes back if it was on.
9. **Sleep.** With the network on and the lid closed, call the phone. Pass: it wakes. Then with Wi-Fi off let something send it a packet over an open connection: it wakes too, `journalctl -u openflip-device` names `smsm` or `bam_dma`. Leave it for an hour and compare `/sys/power/suspend_stats/success` with the time: many short sleeps mean that the modem wakes the phone for its signal reports.
10. **Location.** `phone-check.sh place` by a window, or `openflip-device location` outside. Once with the mobile network on and once in flight mode, as [the receiver](connectivity.md#location) should need only the modem's processor. Pass: a position within five minutes each time, and `journalctl -u openflip-device` says how many satellites it heard.
11. **Time.** Take out the battery for a minute, start without any radio, and compare the clock. Pass: right, or not earlier than the last time it was known.
