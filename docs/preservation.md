# TA-1168 preservation and installation boundary

The owner selected firmware, system and calibration only. Leave the handset’s installed contents alone during development. No flash, erase, filesystem creation, repartitioning or boot-state changes before a release-qualified 1.0.0 image. Use RAM boots and a disposable slot simulation. OpenFlip is intended to be the only operating system after installation.

## What to keep

* Retain the factory startup firmware, hardware configuration, modem and device-specific radio calibration. Early firmware can draw a splash independently of the OS. Removing a boot graphic would not remove KaiOS.
* Preserve the [measured partition map](../board/nokia-beatles/ta-1168-22.01.17.02.csv). The [offline model](slot-store.md) fits paired root and boot regions inside the existing system and cache ranges. Give OpenFlip independent rescue and shared writable data at installation. Keep factory partitions out of the updater.
* The original recovery set has both GPT copies, boot, recovery, devinfo, modemst1, modemst2, fsc, fsg and persist. It predates the unlock. The current boot snapshot includes the installed diagnostic loader. Keep the original boot image separately. Never blindly restore devinfo or mix snapshots from different phones.
* The second set includes the carrier and board firmware from this device. It cannot recover personal files. Neither set is a full eMMC image. A verified read is not evidence that recovery boots successfully.

## Private local backup

The [receiver](../scripts/copy-firmware.py) accepts a fixed list of 22 partition numbers, names and sizes. This includes the original system volume, modem, tuning, hardware configuration, calibration, boot and recovery. No userdata, cache, removable storage, SIM contents or filesystem browsing. Treat all of these files as sensitive. Do not put them in Git, a release bundle or a public issue. Store an additional protected copy offline.

1. Validate the earlier private recovery folder with `py -B scripts/verify-phone-backup.py --recovery-dir ORIGINAL`. Both GPTs, all 33 public partition ranges, sizes and the ten original checksums must match.
2. Run the [synthetic sender tests](../tests/firmware-copy.py) on Linux and `python3 -B -m unittest discover -s tests -p 'test_copy_firmware.py'` for receiver tests. Build with `bash scripts/dev.sh phone-firmware-copy`. Keep the generated image and its temporary pairing token local.
3. On the development PC with the known diagnostic loader, `py -B scripts/copy-firmware.py ORIGINAL --copy` starts the special RAM image and creates a **new** directory under the ignored private folder. It cannot select arbitrary paths or offsets on the phone. Leave the phone connected until the helper exits.
4. The [sender](../native/probe/firmware-copy.c) checks the internal disk and exact partition map before accepting the build token. Each open must be a read-only block device with the expected kernel identity and size. There are no disk mounts in this image. Each 64 KiB block has a CRC-32 and requires an acknowledgement. The second pass reopens the partitions with direct I/O and the receiver compares every byte with the saved first pass.
5. Only after both passes agree does the PC write the SHA-256 manifest and check the files from disk. A partial folder without that manifest is unverified. Recheck with `py -B scripts/copy-firmware.py ORIGINAL --verify FIRMWARE`. The original calibration and recovery set is also compared separately. Live modem state can change between boots. Preserve both epochs and investigate differences before considering a restore.

The token separates backup sessions on the physically attached test cable. It is embedded in the temporary image. Do not use this transport over a network or expose it in a normal build. No normal OpenFlip boot image includes the copy function.
