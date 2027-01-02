# Signed updates

[OpenFlip](../README.md) · [Slots and boot records](slot-store.md) · [Making a release](releases.md)

The phone keeps two complete systems. An update goes into the one that isn't running, gets two tries to start, and stays only if it works. Otherwise the phone goes back to the old one by itself. Contacts, messages and settings live apart from both.

**Tested in QEMU, not on the phone yet.** See [what is tested](#what-is-tested).

## What the owner sees

While it charges on Wi-Fi, the phone looks about once a day for a newer release, fetches it and installs it in the background. It never restarts by itself. Settings shows the state in one row and can start each step by hand. Automatic updates can be switched off there. On mobile data nothing is fetched.

## From GitHub to a confirmed system

1. **Look.** `openflip-update` reads a small text file from the [newest release](https://github.com/jabza/OpenFlip/releases/latest). The file is unsigned. It only says which version to fetch.
2. **Fetch.** `curl` runs as its own user with no privileges. It continues an interrupted download. The repository is public, so the phone holds no token. A bundle that was refused isn't fetched again unless the owner asks.
3. **Check and write.** [RAUC](https://rauc.readthedocs.io) checks the signature against the certificate in the running system and refuses another phone or layout. It then writes the root and the boot image to the idle slot. Every block it reads from the bundle is checked.
4. **Schedule.** [`openflip-slot`](../native/boot/slotctl.c) reads both images back from the eMMC, compares them with the bundle and refuses a version that isn't higher than every version tried before. Only then does it change the boot records.
5. **Try.** The [boot loader](../board/nokia-beatles/normal-loader/openflip-slot.c) checks the boot image, records the attempt and only then starts it. It also starts a 60 second watchdog in the power chip. systemd takes it over and keeps feeding it, so a phone that hangs restarts. The kernel checks each block of the root with dm-verity when it is first read after a start. Later reads of it aren't checked again, which saves time when memory is short.
6. **Confirm.** When `openflip-health.target` has been reached for a minute, the system is confirmed. A missing SIM, signal or Wi-Fi must not count as unhealthy. If the system isn't confirmed five minutes after the start, the phone restarts, even from emergency mode. Switching the phone off during the trial uses up one of the two tries.

After two failed tries the loader starts the old system. That version is never offered again, so the fix needs a higher number.

## If something is damaged

| What | What happens |
| --- | --- |
| The bundle, its signature or its target | Refused. The idle slot may be half written, and nothing starts from it. |
| The new kernel, root or health check | Two tries, then the old system |
| The power, at any moment | The running system starts again, or the new one if it was already scheduled |
| One boot record | The other one is used, and Linux repairs the first |
| A block of the confirmed root | That read fails, and the rest keeps working |
| The health check of a confirmed system | Nothing restarts. The phone runs with what works |
| Both records, or the confirmed boot image | The loader waits in Fastboot. [Installing again over USB](releases.md#first-install) with `--keep-data` keeps the owner's data. |

Updates never write to the boot loader, the recovery partition, the radio firmware or its calibration.

## Who is trusted

One certificate is built into the system. Its private key exists only as a secret of this repository on GitHub, and only the release workflow on `main` can read it. Whoever can push to `main` can therefore sign an update. If the key is lost, phones need one installation over USB with a new certificate.

This protects the update, not the phone in someone else's hands. The factory boot chain of an unlocked phone starts any loader.

## The parts

| Part | Where |
| --- | --- |
| Service, `org.openflip.Update1` on D-Bus | [`native/update/service.c`](../native/update/service.c) |
| The shell's side | [`native/update/client.h`](../native/update/client.h) |
| Boot records and the checked root | [`native/boot/`](../native/boot) |
| RAUC settings and systemd units | [`board/nokia-beatles/update/`](../board/nokia-beatles/update) |
| Adding all of it to a root | [`scripts/stage-update.py`](../scripts/stage-update.py) |

The settings in `system.conf` that aren't obvious: `check-purpose=codesign` accepts only a certificate made for signing code, `use-bundle-signing-time` lets RAUC accept a good signature when the clock is wrong (curl still needs about the right time for TLS), and the `custom` boot loader backend is `openflip-slot`.

## What is tested

`python3 -B tests/update-qemu.py WORK` needs a kernel and root from the [development build](development.md). It starts a disk with the phone's partition map and runs the real kernel, RAUC, curl over TLS, systemd and the loader's slot code. The release server and the keys are made for the run. Name scenarios to run only those.

| Scenario | Shows |
| --- | --- |
| `good` | Download cut by a power loss and continued, install, trial, switching off during it, confirmation, no restart afterwards |
| `rejected` | Changed, cut short, wrongly signed, wrong-phone and older bundles, each fetched once, then a good one. Another account can't control RAUC |
| `unhealthy` | A system that starts but never becomes healthy, two tries, return. The phone then installs the next release by itself |
| `emergency` | A trial stuck in emergency mode, two tries, return. A confirmed but unhealthy system keeps running |
| `panics` | A kernel crash and a damaged root, each with two tries and return |
| `cuts` | Power cuts from half a second to 15 seconds into an installation |

`python3 -B -m unittest discover -s tests` covers the records, the loader code with torn writes, and the USB installer.

The test shortens the minutes of a trial and brings its own health check. A cut stops QEMU but keeps every write the kernel has sent.

Not tested yet, because only the phone can show it: the power chip's watchdog and its takeover by systemd, real power cuts on the eMMC, and the time and heat of an installation.
