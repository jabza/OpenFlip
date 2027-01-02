# The start of the phone

[OpenFlip](../README.md) · [Updates](updates.md) · [RAM boot](ram-boot.md) · [Device service](device-service.md)

The loader starts the kernel, and the kernel starts one small program:
[`native/boot/early.c`](../native/boot/early.c), `/init` in the initramfs. It
mounts the system and the owner's data and becomes systemd. The initramfs also
has the setup of both screens, 149 bytes, which their driver needs before that.

**Tested in QEMU, not on the phone yet.** See [what is tested](#what-is-tested).

## An ordinary start

1. Mount `/dev`, `/proc` and `/sys`. A crash of the kernel restarts the phone after 5 seconds. A clock from before the build is set to the time of the build.
2. Map the slot that the loader chose, with dm-verity, and mount it read-only as `/`.
3. Find `userdata` by its name and its exact place. Nothing is mounted from a phone with another layout.
4. Check and mount the owner's data as `/var`, see below.
5. Put the phone's own random number over the empty `/etc/machine-id`. It's kept in `/var/lib/openflip/machine-id`, and erasing the phone makes a new one.
6. Write one line to the kernel log and start systemd: `OPENFLIP_BOOT <ms since the kernel started> <a, b or ram> <state of the data>`.

If the system can't be mounted, the log gets `OPENFLIP_BOOT_FAIL <step> <error>`
and the phone restarts. The loader has counted the try and falls back to the
other slot.

There are no modules and no tools in the initramfs. The kernel has all drivers
built in that are needed up to here, and [`handset-initramfs.py`](../scripts/handset-initramfs.py)
refuses a kernel that doesn't. `e2fsck` and `mke2fs` run from the system that is
already mounted. So they are covered by its signature, exist once, and take no
room in the boot image. Without a system there is nothing to check the data for.

The program doesn't touch the watchdog. The loader started it, the kernel feeds
it for the first two minutes, then systemd has to. Checks of the data are
stopped before that.

## The owner's data

`/var` is ext4 with the label `openflip-data` and 4 KiB blocks, mounted
`nosuid,nodev,noatime,commit=30,errors=remount-ro`. `commit=30` lets the eMMC rest longer. At
most the last half minute is lost in a power cut, and only what no program
synced. Databases sync by themselves.

| State | Meaning |
| --- | --- |
| `ok` | Checked and mounted |
| `repaired` | `e2fsck -p`, or else `-y`, repaired something |
| `grown` | The small file system from the installation now fills the partition |
| `reset` | A factory reset just finished |
| `none` | A RAM test. The phone's storage isn't opened |
| `missing` | No such partition, or it can't be read |
| `foreign` | Something else is on it, such as the data of KaiOS |
| `broken` | It's ours, but can't be repaired or mounted |

With the last three, and when a reset fails, the phone starts with an empty
`/var` in memory, so that it still makes calls. The word is then in
`/run/openflip/data-failed`, and the shell should say that nothing will be kept.
**Nothing is ever formatted by itself.** Foreign data stay byte for byte as they are.

The installation over USB writes a small one of 64 MiB, made by `empty_data()` in
[`install-phone.py`](../scripts/install-phone.py). Growing uses the kernel's own resize of a mounted ext4. It is journaled, so a
power cut is harmless, and `resize2fs` isn't needed.

## Factory reset

Ordinarily `openflip-device` leaves a file and restarts the phone, and
`openflip-erase.service` empties `/var` before any program that keeps something
starts. It leaves the updater's own state alone.

That isn't possible when the data can't be mounted. Then `openflip-device` sets
a mark in the last 512 bytes of `userdata`. ext4 uses whole blocks of 4 KiB and
the partition ends 7 sectors after the last one, so no file system ever writes
there. `data_reset_mark()` in [`early.h`](../native/boot/early.h) does it.

With the mark the early start discards the partition up to it, makes a new ext4
with a new UUID, mounts it, and only then clears the mark. A cut at any point leads to the same work again. The
label can't do this job: discarding and `mke2fs` both remove it for a while.

Discarding tells the eMMC that the blocks are free. Whether the chip erases them
at once is up to the chip, so this isn't a safe deletion against someone who
opens the phone.

## A test system in RAM

With `openflip.ram=SHA256,BYTES` in place of `openflip.slot` the phone never
opens its storage. It shows up on USB as a serial port, offers exactly this
checksum and size, and waits three minutes for
[`send-root.py`](../scripts/send-root.py). The system goes into memory, at most
120 MiB, and is mounted only if the checksum is right. `/var` is in memory too.

A RAM test ends by itself: after ten minutes, and when the battery leaves
3.400 to 4.405 V three times in a row or can't be measured for 90 seconds. The
phone then restarts into its loader. The early start watches the battery during
the transfer, afterwards
[`openflip-test-guard.service`](../board/nokia-beatles/handset/rootfs-test/usr/lib/systemd/system/openflip-test-guard.service)
does. `openflip.gauge=none` turns only this check off, for QEMU. The RAM loader
script refuses an image with it.

```powershell
py -B scripts/send-root.py out\nokia-beatles\handset\root.squashfs          # checks, and prints the word for the command line
py -B scripts/send-root.py out\nokia-beatles\handset\root.squashfs --send   # right after the RAM boot
```

The port stays for systemd. The overlay
[`handset/rootfs-test`](../board/nokia-beatles/handset/rootfs-test) puts a root
shell on it. It's for RAM tests only. The unit also refuses to start without
`openflip.ram`.

## What is tested

    python3 -B tests/early-init.py KERNEL_OUT TOOLS [scenario ...]

`KERNEL_OUT` is the output of `scripts/handset-kernel.py`, and `TOOLS` an ARM
root with `e2fsck` and `mke2fs`. Needs QEMU, `mksquashfs` and e2fsprogs. The
kernel, the early start, the slot code, the file system tools and the sender are
the real ones. systemd is replaced by a small program that reports the mounts.

| Scenario | Shows |
| --- | --- |
| `normal` | Mounts, kept data, clock, panic setting |
| `grow` | 64 MiB grow to the whole partition, also after a cut |
| `repair` | Wrong counters and a destroyed directory |
| `foreign` | Other data and an empty partition unchanged, then a reset that the owner asked for |
| `broken` | A file system that can't be repaired |
| `reset` | Cuts at six moments, and the state in which no superblock is left |
| `missing` | No system, or nothing on the command line: one line and a restart |
| `ram` | A system over the real USB serial gadget on a software controller, then one with a wrong bit. The disk unchanged, and the port usable afterwards |

systemd 255 from Ubuntu was started by hand on top of both kinds of start. It
kept the mounted `/run` and `/var`, and the test console answered over USB.

Only the phone can show its eMMC and USB controller, the loader and watchdog,
and how long the checks take on real storage.
