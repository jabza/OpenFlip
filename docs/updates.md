# Signed A/B updates for OpenFlip

[OpenFlip](../README.md) · Proposed design. The TA-1168 storage map is verified. The [slot simulator](slot-store.md) exercises selection, trial confirmation and rollback on disposable storage. Physical installation and rollback remain untested.

## What the phone updates

Buildroot produces a matching set for each release. Install that set into the inactive slot, including the Linux kernel. Keep the running slot available for rollback.

| Area | Contents | During an ordinary update |
| --- | --- | --- |
| A and B | Each has a kernel, device tree, initramfs and read-only SquashFS root with matching modules and system apps | Replace only the inactive set |
| Shared data | Contacts, messages, settings, browser profiles and update status | Preserve across both boots. Keep data formats readable by the previous version during trial boots. |
| Boot state | Redundant records of the confirmed slot, trial slot and remaining tries | Update with power-loss recovery before each trial |
| Factory firmware, radio calibration, bootloader and independent recovery | Device-specific components | Leave untouched |

## Slot budgets

Run `python3 scripts/check-slot-budget.py` offline. The [calculator](../scripts/check-slot-budget.py) uses the [TA-1168 map](../board/nokia-beatles/ta-1168-22.01.17.02.csv) verified [on the phone](handset-boot.md#storage-tests). Dividing `system` and `cache` equally gives each slot at most 400 MiB for its root and 100 MiB for its boot files before reserves. The simulator reserves 2 MiB of cache for redundant boot state, leaving 99 MiB per boot set. Boot, recovery and factory partitions stay separate. The tool makes no changes.

The 9,043,968-byte QEMU development root excludes WPE. For a candidate check, supply all six byte counts listed by `--help`. Measure the larger complete root and boot set, allowances for both roots and both boot sets, the staged signed bundle and spare userdata space after protecting shared data. A fit only establishes capacity. Run `python3 scripts/slot_store.py` for the synthetic disk test. Complete images, real power failure and the boot selector still need validation.

## From GitHub to a trial boot

1. Package both boot files and root as one [signed RAUC bundle](https://rauc.readthedocs.io/en/latest/basic.html). Include a board/layout identifier and increasing release version. Keep the signing key outside the repository and include the trusted certificate in OpenFlip. [Buildroot provides RAUC](https://github.com/buildroot/buildroot/blob/master/package/rauc/Config.in).
2. Test the signed bundle locally. For over-the-air updates, use [GitHub Releases](https://docs.github.com/en/rest/releases/releases#get-the-latest-release) in a private repository with [immutable releases](https://docs.github.com/en/code-security/supply-chain-security/understanding-your-software-supply-chain/immutable-releases) enabled. Plan read-only access for the test handset before enabling the systemd timer or **Check for updates**. Default to stable releases and Wi-Fi. Let the user choose when to restart.
3. Check available space, power and call state. Download to staging storage. Require RAUC signature verification and check the signed target, layout and version before installation. Reject older or repeated releases. GitHub metadata only helps discover candidates. If staging space is too tight, test RAUC streaming with HTTP range requests through the real release redirects.
4. With A running, write and verify B completely before making it eligible for a trial. The boot selector records an attempt **before** entering B's kernel. Use a tested hardware watchdog to reset a hung boot. After two unsuccessful trials, boot A and suppress automatic retries of the failed release.
5. A systemd health check confirms B with [RAUC mark-good](https://rauc.readthedocs.io/en/latest/using.html) only after the expected kernel and root, writable data, keypad, display and phone service respond. A missing SIM, poor signal or unavailable Wi-Fi must not trigger rollback.

## The part to prove first

[lk2nd's documented extlinux support](https://github.com/msm8916-mainline/lk2nd/blob/main/Documentation/boot.md#extlinuxconf) selects the default label. Two menu entries alone cannot recover from a kernel hang. Prototype a boot selector with persistent attempts and a [custom RAUC backend](https://rauc.readthedocs.io/en/latest/integration.html). Keep an independent recovery path if either boot record is damaged.

Before shipping, interrupt power during each write and boot-state change, try a corrupted or wrong-board download, and boot a deliberately failing test kernel. Require automatic return to the confirmed slot with contacts and messages intact. Bundle verification protects the update process. Verified boot would require separate work on the device's boot chain.
