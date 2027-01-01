# Development and testing

The [interactive simulator](../simulator/index.html) and the ARM guest are independent. The simulator exercises controls and layout on a PC. The guest runs the actual ARM kernel, Buildroot, systemd and LVGL renderer. Neither emulates the Qualcomm modem, battery, camera sensor, Nokia boot chain or shared panel wiring.

## Interactive simulator

Open `simulator/index.html` directly, or serve it on loopback as shown in the README. No network is needed for the phone UI. Browser and Wikipedia previews open an external HTTPS address in your desktop browser only after **Open site**. The host browser handles subsequent navigation. No WPE build is bundled.

| Try | Keys |
| --- | --- |
| Open Tools, start and pause the stopwatch | Enter, Enter, Enter, Enter. Press # when paused to reset. |
| Preview Camera and return | From Home press E, Enter, Backspace. Images are simulated and never saved. |
| Dial or see contacts | Type digits from Home or press Right. A starts a simulated call, Esc ends it. |
| Interrupt a tool | F closes the flip. I rings. Minus mutes. F opens, A answers, Esc hangs up. Check that focus returns. |
| Change theme | Up from Home, choose with arrows, Enter. Reset clears the saved theme and bookmarks. |
| Use Browser | Tools → Browser → Search or address. Use the on-screen keypad for multi-tap or type or paste from the computer keyboard. Press OK to review the destination, # to toggle a bookmark, then Back to edit or OK to open. |
| Search Wikipedia | Tools → Wikipedia → Down. Enter a query and review the destination. |

While editing, computer letters are literal text. Phone keys 2–9 cycle letters within 800 ms. Right commits the current letter, Left deletes, 0 gives a space, 1 cycles URL punctuation, * adds a dot and # switches case or numeric mode. Search uses DuckDuckGo in this prototype. The local event log omits typed text and dialled digits.

Run `node --test tests/model.test.js tests/interaction.test.js` with Node 22 or newer. For the browser test, start the server on port 2720 and run these commands from the checkout in PowerShell with Edge installed. The test intercepts external previews.

```powershell
npm install --prefix ./out/ui-test --no-save --ignore-scripts playwright-core
$env:NODE_PATH = (Resolve-Path ./out/ui-test/node_modules).Path
node tests/browser.cjs
```

## Build the ARM guest

Use x86-64 Linux or WSL2. The build cache defaults to `~/.cache/openflip` on a Linux filesystem. Keep paths free of spaces. Set the WORK environment variable to a fresh absolute path to test a clean build. Reserve several GB and allow network access for downloads. Use a normal unprivileged account.

On Debian or Ubuntu install standard [Buildroot host tools](https://buildroot.org/downloads/manual/manual.html#requirement-mandatory), CMake, Node.js, a hard-float ARM cross compiler and QEMU. For example, with packaged Node available separately if necessary,

```sh
sudo apt install build-essential bash bc bison bzip2 cmake cpio curl device-tree-compiler \
  file flex g++ gcc-arm-linux-gnueabihf libc6-dev-armhf-cross git gzip libssl-dev \
  make patch perl python3 qemu-system-arm qemu-user rsync sed tar unzip wget xz-utils
bash scripts/dev.sh audit
bash scripts/dev.sh early JOBS=6
bash scripts/dev.sh smoke JOBS=6
bash scripts/dev.sh frames JOBS=6
```

The WSL wrapper excludes Windows paths and supports a pre-existing private tool prefix in `$WORK/tools/usr`. Native Linux can use make directly. Use GNU install for Buildroot. The development configuration uses Linux 6.18.71, Buildroot 2026.11, Bootlin ARMv7 hard-float glibc userspace and [LVGL 9.4.0](https://github.com/lvgl/lvgl/releases/tag/v9.4.0). Inspect tarball URLs and SHA-256 values in [fetch.sh](../scripts/fetch.sh). The kernel uses the host cross compiler. LVGL and the shell use Buildroot's compiler.

| Target | What a pass establishes |
| --- | --- |
| audit | Checks a pinned Bananarchy device tree against the kernel source. Read [hardware findings](bananarchy.md) for limitations. |
| early | QEMU virt boots the ARM kernel and a small C initramfs probe, prints `OPENFLIP_EARLY_OK` and powers down. |
| smoke | Boots the 128 MiB ext4 development image in snapshot mode with networking disabled. Checks systemd as PID 1, a D-Bus query, the hardware service, serial device and memory cgroup. Runs the LVGL self-test, requires `OPENFLIP_LVGL_OK` and `OPENFLIP_SMOKE_OK`, then checks shutdown. |
| frames | Executes the ARM shell via qemu-arm and checks both panel sizes and identical restoration after a call. Inspect PNGs in `out/frames`. Requires Node in the Linux PATH. |

The kernel and ext4 image are in `$WORK/kernel/arch/arm/boot/zImage` and `$WORK/rootfs/images/rootfs.ext4`. Serial logs are `$WORK/qemu-early.log` and `$WORK/qemu-systemd.log`. The hardware unit writes a read-only inventory snapshot to `/run/openflip/hardware`. The smoke unit runs only with `openflip.test=1`.

The LVGL self-test renders a scripted sequence to RAM. It uses RGB565 with a single 153,600-byte main buffer. The cover uses 115,200 bytes of that allocation. The renderer tests call priority, lid transitions and selection restoration. The handset mode uses physical keys and displays. A QEMU memory reading cannot predict RAM available with the modem online.

## Read-only storage tests

Run `make smoke-ro` to boot `$WORK/rootfs/images/rootfs.squashfs` read-only in QEMU with volatile `/var`. The 9,043,968-byte development root includes systemd, D-Bus and LVGL and excludes WPE. Check `$WORK/qemu-squashfs.log` for `OPENFLIP_READONLY_OK`, `OPENFLIP_LVGL_OK`, `OPENFLIP_SMOKE_OK` and clean poweroff.

For the [prepared TA-1168](handset-boot.md#run-another-interactive-test-on-this-prepared-handset), run `make rootfs`, then `make phone-system` for the baseline and `make phone-squashfs` for the compressed variant. Both images run from RAM. The latter checks `OPENFLIP_USR_RO_OK` in QEMU before export to `out/nokia-beatles/squashfs/`.

On Windows, `py scripts/boot-ram.py --squashfs` validates the local image. Run `py scripts/boot-ram.py --squashfs --boot` on the prepared host to start the session. Use `.\scripts\watch-phone.ps1 -SyncClock -TimeoutSeconds 60` to check `ReadOnlyUsr=True`, `Systemd=True` and the [storage match](handset-boot.md#storage-tests). Here only `/usr` uses SquashFS, backed by a file in RAM. After the timer expires, use `py scripts/boot-ram.py --check-loader` to confirm return to the loader without sending an image.

## Source assets

[VT323](https://github.com/google/fonts/tree/main/ofl/vt323) and its [SIL Open Font License](../simulator/fonts/OFL.txt) are included. The native font tables use lv_font_conv 1.5.3. Each table records its generation options in its header. Keep the font and LVGL licences with redistributed binaries. The development disk contains third-party software. Review Buildroot legal information and source obligations before distributing a handset image.

One Bit uses [OpenFlip Ink](../simulator/fonts/INK-OFL.txt), a subset of Terminus 4.49.1 generated by [ink-fonts.py](../scripts/ink-fonts.py). The [radio reference](https://github.com/Guru-RF/OpenX6X00/blob/HEAD/tools/fonts/mkpixel.sh) uses the same source bitmap family. Both simulators use [the shaded Vector splash, upright status icon and version string](../simulator/brand.js). Replay the splash from the top-left icon. A normal keypad action dismisses it immediately.

To package the two local kits after a successful test run, use `python3 scripts/package-sim.py --work "$HOME/.cache/openflip"`. WebKit experiments have [their own test procedure](../webkit/README.md) and stay outside both kits.
