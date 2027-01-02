# Making a release

[OpenFlip](../README.md) · [How updates work](updates.md)

A release is one signed bundle on GitHub. Phones with the matching certificate install it over the air. The same bundle is used for the first installation over USB.

## Once: the signing key

**Done on 2 January 2027** for this repository. [`update.crt`](../board/nokia-beatles/update/update.crt) is the certificate, and running the script again would lock out every phone that trusts it. A fork needs its own.

Run this on your own computer, in Linux or WSL, with `openssl` and a signed-in [`gh`](https://cli.github.com).

```sh
bash scripts/update-key.sh
git add board/nokia-beatles/update/update.crt
```

It makes the key in memory, stores it as a secret of the GitHub environment `release` and keeps only the public certificate. Only a workflow on `main` can read the secret. Nobody can read it back from GitHub, so a lost secret means a new key and one USB installation.

## Each release

Start the workflow [Release](../.github/workflows/release.yml) on `main` with a version such as `1.0.1` and **publish** ticked. It

1. refuses a version that isn't higher than every release before, and runs the tests,
2. builds the browser, the [phone system](image.md) and the boot loader from that commit,
3. packages the build without the key,
4. signs it in a separate job, and
5. publishes the bundle, the small index that phones read, checksums, the [source and licences](../THIRD-PARTY.md#when-you-distribute-an-image) and the boot loader.

Without the tick it does everything but publish, and keeps the signed files with the run for a week. Use a version such as `1.1.0-rc.1` for that. Started on another branch than `main`, it builds everything and signs nothing.

Reckon with three hours. Over two of them go into the browser and its libraries. GitHub keeps both for the next run until they change, but drops them after a week without a run. The same goes for the engine of [Signal and Telegram calls](messages.md#build-it), which is built at the same time.

The repository's secrets `TELEGRAM_API_ID` and `TELEGRAM_API_HASH` say to Telegram whose program this is. Without them an image has no Telegram.

A published `1.1.0-rc.1` becomes a pre-release, which phones don't look at. Numbers only go up. A release that failed on a phone isn't tried again, so publish the fix under the next number.

## What the build has to deliver

[`release-bundle.py`](../scripts/release-bundle.py) takes one directory, which `make release-set` fills as [the phone's image](image.md) describes:

| File | Contents |
| --- | --- |
| `zImage`, `System.map`, `board.dtb` | The kernel and the TA-1168 device tree |
| `initramfs.gz` | The [early start](boot.md), which mounts what [`slot_root()`](../native/boot/slot-root.h) returns |
| `root.squashfs` | The system, with the updater added by [`stage-update.py`](../scripts/stage-update.py), `openflip-health.target` and `VERSION_ID` in `/etc/os-release` |
| `build.json` | `commit`, and `cmdline` with the kernel's own words |

It adds the hash tree to the root, puts the root's hash on the kernel command line and checks that everything fits: 400 MiB for the root, 24 MiB for the boot image. It refuses a root without the health target, the watchdog setting or the updater, and a key whose certificate isn't in the root. An image must not contain firmware or calibration from the phone. The phone reads its own.

## First install

This replaces KaiOS and **erases everything on the phone**: contacts, messages, photos and apps. Copy what you want to keep, and make the [private backup](preservation.md) first. The phone needs the diagnostic loader in Fastboot, as for a [RAM boot](ram-boot.md).

Download the bundle and `OpenFlip-lk2nd-normal.img` from the release. In WSL, with `rauc`, `squashfs-tools` and `e2fsprogs`, check both and unpack:

```sh
python3 scripts/install-phone.py prepare openflip-nokia-beatles-1.0.0.raucb \
  OpenFlip-lk2nd-normal.img out/install --keyring board/nokia-beatles/update/update.crt \
  --backup private/FIRMWARE
```

`private/FIRMWARE` is the folder that [`copy-firmware.py`](../scripts/copy-firmware.py) made for the private backup. The firmware of the phone's [video decoder](video-decoder.md) is only in KaiOS' `system` partition, which the installation overwrites. So it's taken from the backup, compared after the copy and put where a factory reset leaves it alone. **Don't pass `out/install` on**, because it holds that file.

`prepare` first checks every partition in that folder. OpenFlip runs the phone's modem, and the modem writes to its calibration (`modemst1` and `modemst2`) from the first start on. If that goes wrong, only the backup brings it back, and no other phone's would do. Without a backup, `--no-backup` installs all the same. Then there is no way back, and the processor has to decode all video.

In PowerShell:

```powershell
py -B scripts/install-phone.py check out\install
py -B scripts/install-phone.py write out\install --erase-kaios
```

`write` fills the `system` and `cache` partitions, puts an empty file system in `userdata` and then starts OpenFlip with the new boot loader in RAM. The installed loader is still there. If the cable comes out or the system doesn't start, start again from the top.

Nothing reads the whole root back after this, so try calls, the camera and the web before you go on. A damaged part only shows when it is used.

When OpenFlip runs well, go back to Fastboot and make the loader permanent. This is the only step that writes to `boot`.

```powershell
py -B scripts/install-phone.py loader out\install
```

From then on the phone starts by itself. Volume Down at power on leads to Fastboot, Volume Up to the factory recovery. **Don't use its cache wipe or factory reset.** On most Android phones they erase `cache`, where OpenFlip keeps its boot images, and the phone then waits in Fastboot for a new installation. To install over USB later, start the diagnostic loader in RAM first with `boot-loader-ram.py --boot`, then use `write` with `--keep-data` instead of `--erase-kaios`. Your contacts, messages and settings stay.

**Not done on a phone yet.** [`tests/test_install_phone.py`](../tests/test_install_phone.py) runs the installer against the loader's flash rules with the cable pulled at each step, and then starts the result with the real loader code.
