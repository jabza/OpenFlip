"""Read-only TA-1168 capacity model. See docs/updates.md.

Hypothesis only: two equal root budgets in system, two matching boot budgets
in cache, and one signed bundle staged in measured spare userdata space.
No partition boundaries, boot entries or filesystems are created.
"""
import argparse
import csv
from pathlib import Path

MAP = Path(__file__).resolve().parents[1] / "board/nokia-beatles/ta-1168-22.01.17.02.csv"
SECTOR = 512
MIB = 1 << 20


def capacities():
    sizes = {}
    end = 0
    with MAP.open(encoding="ascii", newline="") as table:
        for row in csv.DictReader(table):
            name, start, count = row["name"], int(row["start"]), int(row["sectors"])
            if not name or name in sizes or start < end or count <= 0:
                raise ValueError("Invalid or overlapping partition in public TA-1168 map")
            sizes[name] = count * SECTOR
            end = start + count
    return sizes


def aligned(n):
    return (n + SECTOR - 1) // SECTOR * SECTOR


def describe(n):
    unit = "byte" if n == 1 else "bytes"
    return f"{n:,} {unit} ({n / MIB:,.3f} MiB)"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    inputs = {
        "root": "larger complete slot SquashFS, including WPE, apps and matching modules",
        "boot": "larger complete kernel, DTB and initramfs set, including packaging",
        "bundle": "staged signed RAUC bundle allocation, including download overhead",
        "staging-free": "measured available userdata space after protecting shared data",
        "system-reserve": "total system overhead and growth allowance for both roots",
        "cache-reserve": "total cache overhead, growth and redundant boot-state records",
    }
    for name, help_text in inputs.items():
        parser.add_argument(f"--{name}-bytes", type=int, help=help_text)
    args = parser.parse_args()
    sizes = capacities()
    print("TA-1168 22.01.17.02 reference only. Boot, recovery and factory partitions excluded.")
    print("Raw per-slot ceilings before reserves, assuming equal budgets")
    for part in ("system", "cache"):
        print(f"  {part}  {describe(sizes[part] // (2 * SECTOR) * SECTOR)}")
    print("Two 413 MiB reference roots exceed system by", describe(2 * 413 * MIB - sizes["system"]))
    print("The default extlinux label cannot count failed boots or roll back automatically.")
    print("This calculation cannot validate the loader, signatures or the physical layout.")
    values = vars(args)
    if all(v is None for v in values.values()):
        print("MEASUREMENTS_REQUIRED  Supply all six byte counts for a candidate check.")
        return 0
    if any(v is None or v < 0 for v in values.values()):
        parser.error("supply all six non-negative byte counts")
    if not (args.root_bytes and args.boot_bytes and args.bundle_bytes):
        parser.error("root, boot and bundle sizes must be positive")
    if args.staging_free_bytes > sizes["userdata"]:
        parser.error("free staging space exceeds the entire userdata partition")
    margins = {
        "system": sizes["system"] - 2 * aligned(args.root_bytes) - aligned(args.system_reserve_bytes),
        "cache": sizes["cache"] - 2 * aligned(args.boot_bytes) - aligned(args.cache_reserve_bytes),
        "staging": args.staging_free_bytes - aligned(args.bundle_bytes),
    }
    for name, margin in margins.items():
        print(f"{name} {'short by' if margin < 0 else 'spare'} {describe(abs(margin))}")
    if min(margins.values()) < 0:
        print("CAPACITY_EXCEEDED")
        return 1
    print("WITHIN_SUPPLIED_BUDGETS  Capacity only. No boot or update approval.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
