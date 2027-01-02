# Slots and boot records

Where the two systems and the boot records lie on the eMMC, and a simulation of both. [Signed updates](updates.md) describes how they are used.

[Updates](updates.md) · [Public TA-1168 layout](../board/nokia-beatles/ta-1168-22.01.17.02.csv) · [Simulator](../scripts/slot_store.py) · [Tests](../tests/test_slot_store.py)

Run from the repository root on Linux or WSL.

```sh
python3 scripts/slot_store.py
python3 -B -m unittest discover -s tests -p 'test_slot_*.py'
```

`OPENFLIP_SLOT_SIM_OK` means the simulated selections and preservation checks passed. The CLI takes no file names, payloads or device arguments. Linux uses a new sparse regular temporary file with 7,634,944 logical sectors of 512 bytes. Windows maps the same logical offsets to compact 64 KiB pages in a temporary file. Both discard the file on exit.

## Where the data goes

The simulator builds matching synthetic primary and backup GPTs using all 33 public partition ranges. Only the existing `system` and `cache` ranges contain slot data. These offsets are relative to the start of each partition. The contents of both partitions would need replacement in a real conversion.

| Existing partition | Offset in MiB | Capacity in MiB | Proposed contents |
| --- | ---: | ---: | --- |
| system | 0 | 400 | A SquashFS root |
| system | 400 | 400 | B SquashFS root |
| cache | 0 | 1 | First state record |
| cache | 1 | 1 | Second state record |
| cache | 2 | 99 | A kernel, DTB and initramfs |
| cache | 101 | 99 | B kernel, DTB and initramfs |

Payloads are synthetic byte patterns with format markers. The simulator checks both declared lengths before staging and validates each range before accessing it. State writes use only the first 512 bytes of each reserve. The physical `boot` partition, independent `recovery`, factory firmware, calibration and user partitions stay outside the writable ranges. The simulator compares both GPTs and boundary markers in every excluded partition with their starting values. The Linux test also parses both tables with the project's GPT checker.

## Slot budgets

Each root has 400 MiB and each boot set 99 MiB, of which the release tool allows 24 MiB. [`check-slot-budget.py`](../scripts/check-slot-budget.py) works offline. Give it the six byte counts listed by `--help` to see whether a candidate, its bundle and the owner's data fit together. The bundle is stored on userdata while it is fetched.

## What survives a reset

1. A starts confirmed. Stage a strictly newer release in the inactive pair. Flush the two payloads and read back their SHA-256 digests before scheduling a trial. A pending trial blocks another install.
2. Each 512-byte record carries a format identifier, generation, highest scheduled release, confirmed and pending selections, remaining attempts, payload lengths and hashes, and CRC32. Choose the newest valid generation. Write the invalid or older copy first, flush and check it, then mirror and check it. Conflicting records of the same generation or two invalid records require independent recovery.
3. Charge each of two attempts to both records **before handoff**. Losing power after the first durable state change can consume an attempt even if the kernel never starts. Losing one copy after handoff cannot restore an attempt.
4. A corrupt trial pair or two unconfirmed attempts selects the confirmed pair again. Keep the highest scheduled release so the same failed version cannot be retried automatically. A damaged confirmed pair requires independent recovery.
5. Only the current trial can be confirmed. The simulation requires an explicit healthy result and rechecks the payloads. Confirmation makes the pair active and the previous pair available for the next update.

The tests interrupt boot and root writes, trial scheduling, attempt charging, confirmation and rollback. They model a torn write by persisting a prefix, then discarding the running trial token and rereading the records. They also corrupt payloads and state copies and exercise invalid offsets.

This is a host-side model with synthetic contents. The [loader](../tests/test_loader_slot.py) and [`openflip-slot`](../tests/test_slotctl.py) have their own tests against the same records, and the [update test](updates.md#what-is-tested) runs all of it in QEMU. CRC32 and hashes detect accidental changes. The signature is checked before an update is written. How the phone's eMMC behaves in a power cut is unproven.

## Read-only C selection policy

The [C planner](../native/boot/slot.c) takes two in-memory records and a required payload verification callback. It has no storage access. It decodes the simulator's `OFSlot1` bytes explicitly, including unaligned little-endian fields. It rejects nonzero reserved bytes, impossible lengths and inconsistent trial metadata before comparing generations. Conflicting copies of the same generation, a failed confirmed pair or a required increment past the generation limit all request recovery.

| [Result](../native/boot/slot.h) | Meaning |
| --- | --- |
| `SLOT_RECOVERY` | No automatic choice. |
| `SLOT_CONFIRMED` | The verified confirmed pair needs no record change. |
| `SLOT_PUBLISH_ATTEMPT` | The proposed record charges one try. The pending pair must wait for durable publication. |
| `SLOT_PUBLISH_ROLLBACK` | The proposed record clears the failed or exhausted trial and retains the highest release. |

The [cross-language tests](../tests/test_slot_reader.py) compare proposed record fields and both payload digests with the Python model on disposable files. These checks passed with a host C compiler and with the ARMv7 Buildroot compiler under Cortex-A7 user-mode QEMU. To repeat the ARM run with the OpenFlip SDK and `qemu-arm` on PATH, run

```sh
sdk="${WORK:-$HOME/.cache/openflip}/wpe-sdk"
CC="$sdk/host/bin/arm-linux-gcc" SLOT_RUNNER="qemu-arm -cpu cortex-a7 -L $sdk/staging" \
  python3 -B tests/test_slot_reader.py
```

The test callback uses synthetic payload results. The [loader](../board/nokia-beatles/normal-loader/openflip-slot.c) hashes the real boot image and writes both record copies, with a readback of each, before it starts a trial. The [same file](../native/boot/slot.c) also writes records for Linux.
