"""Fail if Kconfig dropped a requested selection or changed a value."""
import sys
from pathlib import Path

requested, resolved = map(Path, sys.argv[1:])
actual = set(resolved.read_text().splitlines())
missing = [line for line in requested.read_text().splitlines()
           if line.startswith(("CONFIG_", "BR2_")) and line not in actual]
for line in requested.read_text().splitlines():
    if line.startswith(("# CONFIG_", "# BR2_")) and line.endswith(" is not set"):
        name = line.split()[1]
        if any(value.startswith(name + "=") for value in actual):
            missing.append(line)
if missing:
    sys.exit(f"{resolved} did not select:\n" + "\n".join(missing))
