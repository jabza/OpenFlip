# Development and testing

For the prepared Nokia TA-1168, follow the [RAM-boot quick start](ram-boot.md).

The [simulator](#interactive-simulator) and the ARM guest are independent. The simulator runs the phone's own screens in a browser. The guest runs the actual ARM kernel, Buildroot, systemd and LVGL renderer. Neither emulates the Qualcomm modem, battery, camera sensor, Nokia boot chain or shared panel wiring.

## Windows and WSL development

Keep the editable checkout on Windows and use Linux storage for the build, SDK, compiler objects and generated sources. Windows retains the native USB connection. All build targets below run offline with respect to the handset, although Buildroot may download public package sources.

On the main development PC, Ubuntu and the OpenFlip toolchain are on D:. Ubuntu's
`/srv/openflip-build` is bind-mounted at `/mnt/wsl/openflip-build` so the
existing Buildroot and CMake paths remain valid. The fstab entry is
`/srv/openflip-build /mnt/wsl/openflip-build none bind,nosuid,nodev,noauto 0 0`.
Run `scripts\dev-volume.ps1 prepare` before direct Linux builds after a cold
start. WSL mounts its own temporary filesystem over `/mnt/wsl` after fstab.
The launcher checks that both directories are the same inode on Ubuntu's
ext4 filesystem. It rejects a stale standalone disk if the migrated tree
exists. Hosts with only the legacy `OPENFLIP_BUILD` disk can still attach it
on demand. Never use the two copies interchangeably after a migration.

```powershell
.\scripts\dev-volume.ps1 prepare
.\scripts\dev-volume.ps1 rootfs
.\scripts\dev-volume.ps1 test
.\scripts\dev-volume.ps1 frames
.\scripts\dev-volume.ps1 phone-parity
.\scripts\dev-volume.ps1 phone-cover
```

The regular build stages public source inputs from Git's tracked and non-ignored build paths into `/mnt/wsl/openflip-build/project`. Keep changes in the checkout. Never edit the generated copy. A second snapshot in `project-web` lets `wpe-sdk` build while the shell changes. These trees share cached downloads but have separate Buildroot output directories. Source sync excludes the repository's private and recovery folders. Keep all device material outside the build paths.

The native shell builds one object per C file with header dependencies. Subsequent frame and phone checks reuse LVGL and the matching kernel when their input lists and artifacts still match. Use `-Full` to run the normal prerequisite recipes after changing external SDK or kernel sources. This flag keeps incremental build products. Use a fresh WORK for a clean release rebuild. Every RAM package still goes through frame checks, QEMU and both boot layouts. The launcher verifies the exported checksum again on Windows. It never starts a USB session.

The kernel and native build use Linux's available processors. The separate WPE SDK uses half that count, rounded up. WebKit C++ concurrency also accounts for Linux memory. The ARM Ubuntu dependency probe and the Buildroot runtime have different sysroots and output directories. Only use the latter for a release.

## Interactive simulator

```sh
pip install ziglang
python scripts/simulator.py
```

Open [localhost:2720](http://127.0.0.1:2720). This works on Windows, macOS and Linux, without WSL. The script downloads LVGL once, compiles `native/` and `simulator/phone.c` to WebAssembly and serves the result. Run it again after a change. It compiles only what changed. `--page FILE` writes a single page that opens without a server.

The screens, keys, settings, tones and the lock are the phone's own code. The page adds the keypad, a clock, storage and sound. Calls, messages, Wi-Fi, the camera and web pages are pretend, so the simulator says nothing about drivers, speed or websites.

| Try | Keys |
| --- | --- |
| Open a tool | Enter, arrows, Enter. Backspace goes back and Esc goes Home. |
| Close the phone | F. A volume key lights the outside display again. |
| Interrupt a tool with a call | I rings, A answers, Esc hangs up. The tool is still where you left it. |
| Get a message | M. Home and the outside display show one line. |
| Follow a ride | R books one with a pretend Uber, and each further R is its next step. |
| Lock with a PIN | Settings, Lock, Set a PIN. Then F twice. |
| Switch the torch | Hold T, the side button. The page says that it is on. |
| Pause the music | Tap T while Spotify or Files plays, also with the phone closed. |
| Hear the ringtones | Settings, Sound, Ringtone, then arrows. |

Q and E are the softkeys, 0 to 9, * and # the keypad. In a text field, press a digit again for the next letter or hold it for the number. # changes between small letters and capitals. **Erase** forgets every setting and the PIN.

`node tests/simulator.cjs` checks a page that `--page out/simulator.html` wrote. It needs Playwright, as does `make test`, which checks the [web tools](web-tool-host.md#tests). [Real sites](../webkit/README.md#run-the-host-on-a-pc) open on a PC with WPE WebKit.

To see the same screens as a native program with memory checks, run `make pc`. `make shots KEYS='ok =tools'` saves pictures.

## Build the ARM guest

Use x86-64 Linux or WSL2. The build cache defaults to `~/.cache/openflip` on a Linux filesystem. Keep paths free of spaces. Set the WORK environment variable to a fresh absolute path to test a clean build. Reserve several GB and allow network access for downloads. Use a normal unprivileged account.

On Debian or Ubuntu install standard [Buildroot host tools](https://buildroot.org/downloads/manual/manual.html#requirement-mandatory), CMake, Node.js, a hard-float ARM cross compiler and QEMU. For example, with packaged Node available separately if necessary,

```sh
sudo apt install build-essential bash bc bison bzip2 cmake cpio curl device-tree-compiler kmod \
  file flex g++ gcc-arm-linux-gnueabihf libc6-dev-armhf-cross git gzip libssl-dev \
  lz4 make patch perl python3 qemu-system-arm qemu-user rsync sed tar unzip wget xz-utils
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

## Native screens on the PC

`make pc` builds the phone's own LVGL shell for Linux with address and
undefined-behaviour checks, then runs its self-test. It needs a C compiler,
CMake and the libsystemd headers, and no ARM toolchain.

`make shots` presses keys on a virtual clock and saves the real screens.

```sh
make shots KEYS='ok =tools tool=clock down ok ok +1500 =timer theme=1 =one-bit'
```

A word presses a key, `+1500` waits that many milliseconds and `=name` writes
`out/shots/name.png`. `tool=calendar` opens a Tool and `theme=1` changes a setting.
`ring=07700900142` and `text=07700900142` are a call and a text from that number,
`end=1` has the other side end the call as busy, `route=2` switches the call's sound,
`radio=0` turns the mobile network off, `signal=20` sets its strength in percent
and `sim=1` locks the SIM. `spotify=-1` is before its setup, 0 to 4 are the setup's
steps, 5 is when the sign-in is over, and from 10 on it's a trouble. The people and the modem are made up in
[fake.c](../native/phone/fake.c). Keys are `ok`, `up`, `down`,
`left`, `right`, `back`, `menu-left`, `menu-right`, `call`, `end`, `open`,
`close`, `vol+`, `vol-`, `media` for a headset's button, `tap` for the side button, `*`, `#`, a digit, or `hold-5` for a held digit.

With `MEDIA=1`, Files shows [real files](media.md#build-it) from the folder in
`STATE_DIRECTORY`. Otherwise they are made up. So are the [chats](messages.md#build-it):
`talk=` with `out`, `human`, `code`, `pin`, `password`, `name`, `offline`, `online`, `text`,
`ring`, `video` or `gone` changes them, and `place=51.5,-0.12` is where the phone is.

Put each new Tool in its own file under `native/tools` and describe it with
[struct app](../native/app.h). The shell keeps the panel, the lid, calls and End.

## Read-only storage tests

Run `make smoke-ro` to boot `$WORK/rootfs/images/rootfs.squashfs` read-only in QEMU with volatile `/var`. The 9,043,968-byte development root includes systemd, D-Bus and LVGL and excludes WPE. Check `$WORK/qemu-squashfs.log` for `OPENFLIP_READONLY_OK`, `OPENFLIP_LVGL_OK`, `OPENFLIP_SMOKE_OK` and clean poweroff.

For the [prepared TA-1168](handset-boot.md#run-another-interactive-test-on-this-prepared-handset), run `make rootfs`, then `make phone-system` for the baseline and `make phone-squashfs` for the compressed variant. Both images run from RAM. The latter checks `OPENFLIP_USR_RO_OK` in QEMU before export to `out/nokia-beatles/squashfs/`.

On Windows, `py scripts/boot-ram.py --squashfs` validates the local image. Run `py scripts/boot-ram.py --squashfs --boot` on the prepared host to start the session. Use `.\scripts\watch-phone.ps1 -SyncClock -TimeoutSeconds 60` to check `ReadOnlyUsr=True`, `Systemd=True` and the [storage match](handset-boot.md#storage-tests). Here only `/usr` uses SquashFS, backed by a file in RAM. After the timer expires, use `py scripts/boot-ram.py --check-loader` to confirm return to the loader without sending an image.

## Source assets

[VT323](https://github.com/google/fonts/tree/main/ofl/vt323) and its [SIL Open Font License](../simulator/fonts/OFL.txt) are included. The native font tables use lv_font_conv 1.5.3. Each table records its generation options in its header. Keep the font and LVGL licences with redistributed binaries. The development disk contains third-party software. Review Buildroot legal information and source obligations before distributing a handset image.

The other fonts and the icons in `native/ui` come from Terminus, Inter, Pixelarticons, Lucide and Simple Icons. [ui-assets.py](../scripts/ui-assets.py) makes them from pinned versions and [LICENSES.md](../native/ui/LICENSES.md) has their terms.

To package the two local kits after a successful test run, use `python3 scripts/package-sim.py --work "$HOME/.cache/openflip"`. WebKit experiments have [their own test procedure](../webkit/README.md) and stay outside both kits.
