# The phone's image

[OpenFlip](../README.md) · [Start](boot.md) · [Releases](releases.md) · [Device service](device-service.md)

One command builds everything that runs on the phone, from source:

```bash
make release-set VERSION=1.0.0-rc.1 WEB=$WORK/web-layer
```

The result in `$WORK/handset/set` is what
[`release-bundle.py`](../scripts/release-bundle.py) signs. It names the commit it
was built from, so it refuses files that aren't committed.

**Starts in QEMU, and from RAM on the phone.** Nobody has installed it yet. See
[what is tested](#what-is-tested) and [what works on the phone](hardware.md).

## What goes in

| Part | From |
| --- | --- |
| Kernel, modules, board description | [`handset-kernel.py`](../scripts/handset-kernel.py): Linux 6.18.71, the patches in [`handset/patches`](../board/nokia-beatles/handset/patches), the overlays in [`handset/dt`](../board/nokia-beatles/handset/dt) |
| Early start | [`native/boot/early.c`](../native/boot/early.c) and the setup of both screens |
| System packages | Buildroot with [`openflip_defconfig`](../configs/openflip_defconfig), [`handset-radio.fragment`](../configs/handset-radio.fragment) and [`handset.fragment`](../configs/handset.fragment) |
| OpenFlip's programs | `openflip-shell`, `openflip-phone`, `openflip-device`, [`openflip-mail`](mail.md), [`openflip-spotify`](spotify.md) without Spotify's player, [`openflip-media`](media.md), [`openflip-talk`](messages.md) and the updater |
| Units, rules, settings | [`handset/rootfs`](../board/nokia-beatles/handset/rootfs), [`units`](../board/nokia-beatles/units), [`update`](../board/nokia-beatles/update) |
| Web engine | A folder from the web build. Without one the phone has no web tools |

[`handset-root.py`](../scripts/handset-root.py) puts them together. It also
decides what does not go in: logins, consoles, systemd's generators, headers,
and everything that would write outside `/var` and `/run`. Packages also install
libraries that nothing here uses. [`unused-libraries.py`](../scripts/unused-libraries.py)
takes out each one whose name stands in no other file that stays: 65 with 11 MB
in January 2027.

The root has 109 MB, packed with [lz4](speed.md#the-browsers-first-opening). That's also about
what the phone downloads for an update.

It stops when a library, a program of a unit or an account is missing, when a
program is setuid, and when something looks like firmware or a key. **No image
holds the phone's firmware or calibration.** The phone reads its own.

## What starts

[One preset](../board/nokia-beatles/handset/rootfs/usr/lib/systemd/system-preset/30-openflip.preset)
lists it: the shell, the device service, compressed swap, the web socket, the
two sockets for [Files](media.md), the one for [Messages](messages.md), the
modem's processor for sound, and the erasing of data after a reset. Half a minute
later the browser's files are [read once](speed.md#the-browsers-first-opening). The phone
service and the message bus follow from those. The [mail service](mail.md) and
[Spotify's](spotify.md) start when the shell asks them something. Radios and the network start
when the owner turns them on.

`openflip.service` has no time limit on the phone and starts again after a
crash. `openflip-health.target` holds while the shell, the device service and the
phone service run. The [updater](updates.md) keeps a new release only if it does.

Numbers of accounts are fixed in `handset-root.py` and must never change, since
files in `/var` belong to numbers.

## A RAM test

```bash
make ram-test WEB=$WORK/web-layer      # without WEB: no web tools, and a quicker transfer
```

It makes the same system with a root shell on the USB cable and a
[time and battery limit](boot.md#a-test-system-in-ram), at most 120 MiB. The modem
stays off, and can only be started in an image that `handset-root.py` made with `--modem`
([how](hardware.md#5-modem-and-sound)). The kernel refuses every write to the phone's own storage. Then on Windows:

```powershell
py -B scripts/boot-ram.py --handset             # only checks the files
py -B scripts/boot-ram.py --handset --boot
py -B -u scripts/send-root.py out\nokia-beatles\handset\root.squashfs --send --report out\run-1.txt
```

`--report` asks the phone how it is, shortly after the start and a minute before
the end, and keeps all it says. Leave the window open. After the cable was out,
the same line without `--send` and with a new file name connects again.

## What is tested

    python3 -B tests/handset-image.py $WORK/handset
    python3 -B tests/handset-image.py --ram $WORK/handset     # after make ram-test

starts the complete root with the real kernel and early start in QEMU, on a
made-up disk with the phone's partitions. It checks that all services run, that
nothing listens on the network, that the screens come back after a crash while
the health target doesn't, and that erasing the phone keeps what it has to.
With a browser in the image, a page also has to come through the real socket, unit
and sandbox.

`--ram` sends the test system over Linux's own simulated USB port with the same
script as on the PC, collects its report, and waits for the end. It
compares the disk before and after: a RAM test may change nothing on it.
