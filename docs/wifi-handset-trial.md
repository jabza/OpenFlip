# First run and the Wi-Fi RAM trial

For the shortest path from an edit to a running phone, see the
[RAM-boot quick start](ram-boot.md).

The [interactive review](interface-design.md) uses sample networks. The
TA-1168 RAM image uses the real keypad and an opt-in WLAN path. On
1 January 2027, the handset joined Wi-Fi from first run, obtained an
IPv4 lease and DNS settings, and opened a live HTTPS page and a link.

## Handset evidence

The TA-1168 acknowledged image `40437d5c` and mounted its paired runtime.
The owner saw the first-run screen. The USB log ended after ten voltage
samples when the cable was removed. The handset then displayed
**Wi-Fi unavailable**. The old build requested time only after starting
the radio, so a missing clock reply and an earlier radio error could both
produce that screen. No association or password failure was established.

On image `0217baad` the phone confirmed the new UTC handshake before
Welcome. Selecting Wi-Fi produced `OPENFLIP_WIFI 7 2 0` and **Firmware
unavailable**. The storage map had passed, but preparation stopped before
the WLAN modules loaded. The offline path reached Home and subsequently
stopped on a [BMS reading](battery-gauge.md#wi-fi-trial-stop).

The earlier inventory kernel reserved 32 minor device numbers per MMC
disk. This 6.18 build reserves eight, so partitions 22 and 29 use Linux's
extended block major 259. The original reader required 179. The updated
reader accepts both and still matches the exact major and minor under the
verified internal MMC parent before and after opening. Geometry, size,
read-only mount and mounted device identity checks still apply.
Synthetic tests reproduced the rejection and passed with the change.

On image `9e05f9ea` the handset completed radio startup and scanning.
The owner saw the network list and found their access point. The previous
voltage guard stopped the session before joining. The [updated Wi-Fi
kernel](battery-gauge.md#reference-calibration-in-the-wi-fi-ram-build)
uses the captured references for live readings.

Image `ccc5a011` with runtime `2df23052` reached `OPENFLIP_WIFI 5 0 0`
followed by `OPENFLIP_BROWSER`, confirming the online path. The first
rendered frame arrived 11,984 ms after Browser launch. The owner confirmed
the live Wikipedia portal appeared and a link opened. Frame timing measures
the first paint, not the time for all page resources to load. The local
log is `out/review/wifi-probe-20270101-194417.txt`.

## First run

Use **Up** or **Down** to choose **Set up Wi-Fi** or **Start offline**,
then press the **centre square**. Starting offline opens Home without requesting the radio.
The right softkey on Welcome is a shortcut to this choice.

| Screen | Left softkey | Centre square | Right softkey |
| --- | --- | --- | --- |
| Networks | Back to Welcome | Select | Rescan |
| Network name | Back to networks | Next | Delete |
| Password | Back to the previous screen | Join | Delete |
| Symbols | Back to the field | Insert | |
| Connected | | Home | |

**Scan QR code** appears inside **Set up Wi-Fi**. The scanner starts
automatically and asks before joining. A working camera driver is required.
On a handset without camera capture, choose a listed network or enter it manually.

Use a 2.4 GHz WPA2-Personal network with CCMP. Phone entry supports
printable ASCII names of 1–32 bytes and passphrases of 8–63 bytes.
A hash following an unmatched double quote in the passphrase is rejected
because the supplicant can interpret it as a comment. The final network
row allows manual entry. A scan failure still offers that row.

- Tap 2–9 repeatedly for letters. Wait 500 ms or press D-pad Right to finish
  a letter. Only the pending letter is visible in a password.
- Hold 0–9 for 450 ms to enter the digit instead of the letter and keep the current letter mode.
  **#** changes between small letters and capitals.
- **\*** opens symbols. **0** gives a space in letter mode.
- Close the lid to blank the panel. Reopen it to resume within the time limit.
  End interrupts the trial. It never marks setup as complete.

Once connected, every [web tool](web-tool-host.md) opens its real site. The
arrow keys move a highlight, the centre square taps it and the left softkey goes
back. Outside text fields, **2 / 8 / 4 / 6** scroll up, down, left and right.
Opening YouTube verifies navigation only. See the
[video test](web-handset-trial.md#video-is-a-separate-test).

## Build and verify

In PowerShell run `.\scripts\dev-volume.ps1 prepare`. In Ubuntu from this
checkout, use the private directory printed by the connectivity build.

```sh
python3 -B tests/wifi-setup.py
python3 -B tests/wifi-scan.py
python3 -B tests/wifi-connect.py
python3 -B tests/wifi-lease.py
python3 -B scripts/cover-driver-build.py --wifi /mnt/wsl/openflip-build/connectivity.XXXXXXXX
```

The builder also accepts `--kernel-work` with a matching private Wi-Fi kernel
directory. It checks the six modules, packaged client and DHCP hook, TLS
provider, runtime digest, offline QEMU guest and both boot layouts.
Windows can then validate both files without opening the device.

```powershell
py -B scripts/boot-ram.py --wifi
py -B scripts/send-web-runtime.py --wifi
```

## Handset run

Leave the flip open and USB connected. Close other serial monitors. With the
diagnostic loader present, run the following commands in order and stop if
any check fails. Enter the network on the phone, or [save it once](#saved-test-network).

```powershell
py -B scripts/boot-ram.py --check-loader
if ($LASTEXITCODE -eq 0) { py -B scripts/boot-ram.py --wifi --boot }
if ($LASTEXITCODE -eq 0) { py -B scripts/send-web-runtime.py --wifi --send --watch }
```

The shell has four minutes for setup including radio startup. The timed
session then runs for an hour online or 60 seconds offline. Paired
voltage checks remain active. USB supplies UTC for TLS and receives numeric
diagnostics. No network names, scan lists, URLs or passphrases are logged
by the monitor.

| Monitor record | Meaning |
| --- | --- |
| `OPENFLIP_BMS seq source age_ms width_us raw vb lo hi estimate_uv vadc_uv` | [Kernel capture](battery-gauge.md#reference-calibration-in-the-wi-fi-ram-build) with the original BMS count in `raw`. Source 1 identifies a completed FIFO capture. The same sequence may repeat |
| `OPENFLIP_VADC_LIVE voltage_uv vb lo hi` | Published battery voltage in µV and a separate VBAT and reference scan. Use `OPENFLIP_BMS` for the raw count. Dividing the calibrated voltage by 300 is invalid |
| `OPENFLIP_WIFI 8 set 0` | UTC handshake immediately after runtime transfer. One means clock set |
| `OPENFLIP_WIFI 6 1 0` | Starting first run |
| `OPENFLIP_WIFI 0 0 0` | Owner requested Wi-Fi |
| `OPENFLIP_WIFI 1 0 0` | Handset-local WCNSS firmware staged in RAM from verified read-only factory mounts |
| `OPENFLIP_WIFI 2 index errno` | Module load failed |
| `OPENFLIP_WIFI 3 running phy` | Pronto and wireless device progress |
| `OPENFLIP_WIFI 4 up errno` | Interface activation |
| `OPENFLIP_WIFI 7 result 0` | Radio and clock outcome. Zero means ready for a scan |
| `OPENFLIP_WIFI 10 result 0` | Joining the saved test network. Zero means online. Any other result opens the normal setup |
| `OPENFLIP_WIFI 9 image_fs calibration_fs metadata nv` | Firmware preparation failure. The first three fields use the [radio status enums](../native/probe/radio-inventory.h). The last is the calibration presence flag |
| `OPENFLIP_WIFI 6 0 0` | Offline path selected |
| `OPENFLIP_WIFI 5 result 0` | Setup exit. Zero also covers offline selection |
| `OPENFLIP_BROWSER open painted frames ms tool` | The page that was opened last: whether a browser runs, whether it painted again after the first picture, how often, the milliseconds from opening to the first picture or −1, and its tool. Confirm live content separately |
| `OPENFLIP_VIDEO status verified` | Optional software VP8 test. `0 12` means all 12 generated frames passed |
| `OPENFLIP_WEB_END result code status` | A page's service ended: systemd's result (`success`, `watchdog`, `oom-kill`, `signal`) and how its host ended |
| `OPENFLIP_MEMORY current peak available high oom_kills` | Browser cgroup usage, peak and system available memory in KiB, then high-limit events and OOM kills. −1 means unavailable |

### Saved test network

Joining by hand for each run needs the owner. Instead the owner can save one
network on the PC, once:

```powershell
py -B scripts/saved_wifi.py
```

It asks for the name and password, and Windows encrypts both for that user
account. The file stays in the ignored `private/` folder. Add `--saved-wifi` to
the last command above. The phone then asks for the network after the clock,
joins it and opens Home without the setup. The password goes over the cable into
the phone's memory, and neither side logs it. A guest network is the best
choice. `--forget` deletes the file. Images for phone storage don't have this code.

### Pictures of the screen

Add `--screens out\review\screens` to the last command. The PC then asks the
phone every three seconds for the picture that the shell drew last, and keeps
each one that differs as a PNG file. The name has the time and the state: `lit`,
`dark`, `cover` or `closed`. Only changed rows cross the cable, and a checksum
covers the whole picture. It shows what the shell drew, not the panel itself.

Wi-Fi setup answers no such request, so there are no pictures of a password
there. Later pictures can show chats and accounts. Keep them under `out/`.
Only the RAM test image has this code.

### Pressing keys from the PC

With `--screens`, write keys into a file named `keys` in that folder. The PC
sends and removes it, and the phone presses them 150 ms apart.

| In the file | Key |
| --- | --- |
| `u` `d` `l` `r` `o` `b` `e` | Up, Down, Left, Right, centre, Back, End |
| `<` `>` `+` `-` | Left and right softkey, volume |
| `0`–`9` `*` `#` | The number keys. `h5` holds 5 |
| `C` `O` | The lid closes or opens. The real lid stays where it is |
| `_` | Waits 700 ms |
| `end` on its own | Ends the session, so that the loader returns |

Call and Power can't be pressed this way. Wi-Fi setup takes no keys from the PC.

The [join helper](../native/probe/wifi-connect.c) accepts one private pipe
record. Its transient 0600 configuration resides in RAM and is removed
after the supplicant reads it. Association, an IPv4 address and DNS must
all succeed. On failure the helper stops its own supplicant and attempts
lease cleanup. Neither cellular service nor account linking is enabled.

## Installed profile boundary

The native `WIFI_SETUP=1` shell has a standalone `--wifi-setup` entry point
and a `--first-run` entry point. The latter uses a service-owned 0700
`STATE_DIRECTORY` outside the read-only OS image. It records only an empty
0600 `setup-complete` file after an explicit offline choice or an acknowledged
connection. Later launches bypass the UI. The ARM test exercises this with a
temporary directory, including interrupted setup and invalid state.

With `WEB_RAM=1` the installed-state code is compiled out. Each RAM boot
starts fresh. Persistent installation, saved networks, the system service
for reconnecting and the production handoff to Home remain release work.
