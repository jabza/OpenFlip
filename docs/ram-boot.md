# RAM-boot quick start

Use this cycle on a **prepared Nokia 2720 Flip TA-1168** with diagnostic
lk2nd already installed. It runs a temporary OS until power-off or reset.
Never flash a timed test image. A stock phone needs separate bring-up.

Run commands from the checkout root. Windows owns USB. Ubuntu builds on
ext4. Edit the checkout, never a generated snapshot. If the paired build
is already available, skip to **Boot from Windows**.

## Build or refresh the Wi-Fi image

In PowerShell, prepare the build volume after starting WSL.

```powershell
.\scripts\dev-volume.ps1 prepare
```

Use the [prepared SDK and board files](cover-driver.md#dedicated-image)
and [lean WPE build](../webkit/README.md). In Ubuntu, locate the local
connectivity output. If none exists, run
`bash scripts/connectivity-build.sh --build` once. Use the directory
printed by that [build](connectivity.md#isolated-package-build) in place
of `XXXXXXXX`.

```bash
v=/mnt/wsl/openflip-build
ls -d "$v"/connectivity.*
net="$v/connectivity.XXXXXXXX"
bash scripts/connectivity-build.sh --check "$net" &&
  python3 -B scripts/cover-driver-build.py --wifi "$net"
```

Wait for `OPENFLIP_WIFI_RAM_OK`. Save the `cover-ram.*` directory printed
in the build log. For shell, onboarding or Browser host edits, reuse that
kernel to shorten the next build. Pass the parent of `session.*`.

```bash
python3 -B scripts/cover-driver-build.py --wifi "$net" --kernel-work "$v/cover-ram.XXXXXXXX"
```

Omit `--kernel-work` after kernel, configuration or device tree changes
or if the fingerprint check fails. Rebuild WPE separately for engine
changes. The optional `--video-test` needs the [playback SDK](web-handset-trial.md#video-is-a-separate-test)
and adds a silent, independent VP8 test at startup.

## Boot from Windows

Keep the flip open and USB connected. Close other serial monitors. The
prepared PC uses WinUSB for Fastboot, PyUSB and pyserial under
`out/native-edl/.python` and `out/native-legacy/libusb-1.0.dll`.
Keep the image, `usr.squashfs` and both checksum files together under
`out/nokia-beatles/wifi/`. Do not rebuild into this directory during transfer.

Run the block together in PowerShell. The first two commands check files
offline. The loader query checks the board, panel and boot limit. Only
`--boot` starts the phone. Send the paired runtime immediately afterwards.

```powershell
py -B scripts/boot-ram.py --wifi
if ($LASTEXITCODE) { throw 'Image preflight failed' }
py -B scripts/send-web-runtime.py --wifi
if ($LASTEXITCODE) { throw 'Runtime preflight failed' }
py -B scripts/boot-ram.py --check-loader
if ($LASTEXITCODE) { throw 'Check the diagnostic loader' }
py -B -u scripts/boot-ram.py --wifi --boot
if ($LASTEXITCODE) { throw 'RAM boot failed' }
py -B -u scripts/send-web-runtime.py --wifi --send --watch
if ($LASTEXITCODE) { throw 'Check the last monitor record' }
```

Expect `OPENFLIP_WEB_RUNTIME_MOUNTED`, then `OPENFLIP_WIFI 8 1 0`
for UTC and `OPENFLIP_WIFI 6 1 0` for Welcome. Enter credentials only
on the phone. Setup has four minutes. The session then lasts up to ten
minutes online or one minute offline. See [controls and monitor records](wifi-handset-trial.md#first-run).
The normal last countdown is `remaining=1`. For the next run, wait for
the loader to return or reconnect the powered-off phone, then repeat the block.

## If the run stops

- **KaiOS logo or no loader** — The logo can remain while lk2nd waits.
  Check for exactly one Fastboot device `18d1:d00d` with WinUSB and repeat
  `--check-loader`. Avoid navigating the [invisible loader menu](handset-boot.md).
- **Runtime rejected or no COM port** — Check the pair, cable and exclusive
  access. The sender discovers the port automatically. Let the session end
  and start a fresh boot. Never resend into a partial transfer.
- **Power stop or unexpected restart** — Record the last numeric status
  and both build hashes. Investigate the [power checks](battery-gauge.md)
  before retrying. Keep logs under ignored `out/` and device material private.

For a [cover-only image](cover-driver.md#dedicated-image) or
[offline web trial](web-handset-trial.md), follow that profile's commands.
The default boot profile and separate serial watcher do not perform the
Wi-Fi runtime handshake.
