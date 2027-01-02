"""Erase everything: what goes, what stays, and what a power cut leaves."""
import os
import signal
import subprocess
import tempfile
import time
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "board/nokia-beatles/handset/rootfs/usr/libexec/openflip/erase.sh"
OWNERS = ("lib/openflip/shell/settings", "lib/openflip/shell/.hidden", "lib/openflip/device/settings", "lib/openflip/wifi/networks.conf",
          "lib/openflip-phone/records.db", "lib/openflip-phone/records.db-journal", "lib/openflip-web/maps/cookies", "lib/bluetooth/a b/info",
          "lib/.odd", "lib/..odder", "lib/-r", "log/journal/system.journal", "cache/fonts", "tmp/x")
SYSTEMS = ("lib/rauc/central.raucs", "lib/openflip-update/settings", "lib/openflip/firmware/venus.mbn", "lib/openflip/machine-id")
MARK = "lib/openflip/factory-reset"


def fill(var, files):
    for name in files:
        (var / name).parent.mkdir(parents=True, exist_ok=True)
        (var / name).write_text(name)


def left(var): return {str(p.relative_to(var)) for p in var.rglob("*") if not p.is_dir() or p.is_symlink()}


def run(var, shell): subprocess.run([*shell, SCRIPT, var], check=True, timeout=10)


for shell in (["dash"], ["bash", "--posix"], ["busybox", "sh"]):
    if subprocess.run(["which", shell[0]], capture_output=True).returncode:
        print(f"Skipped {shell[0]}. It isn't here.")
        continue
    with tempfile.TemporaryDirectory(prefix="openflip-erase-") as scratch:
        var, outside = Path(scratch) / "var", Path(scratch) / "outside"
        fill(var, OWNERS + SYSTEMS)
        fill(outside, ("kept",))
        (var / "lib/openflip/link").symlink_to(outside)
        (var / "run").symlink_to("../run")
        before = left(var)
        run(var, shell)
        assert left(var) == before, "It erased without being asked"
        # Killed anywhere in the middle, the mark is still there and the next start goes on.
        fill(var, (MARK,))
        for delay in (.002, .004, .006, .01):
            fill(var, OWNERS)
            going = subprocess.Popen([*shell, SCRIPT, var], start_new_session=True)
            time.sleep(delay)
            if going.poll() is None:
                os.killpg(going.pid, signal.SIGKILL)
                assert (var / MARK).exists() or left(var) == {*SYSTEMS, "run"}
            going.wait()
            fill(var, (MARK,))
        run(var, shell)
        assert left(var) == {*SYSTEMS, "run"}, left(var)
        assert (outside / "kept").exists() and (var / "lib/openflip").is_dir()
        # Somebody else's file in place of the mark doesn't count.
        (var / MARK).symlink_to(outside / "kept")
        fill(var, ("lib/openflip-phone/records.db",))
        run(var, shell)
        assert (var / "lib/openflip-phone/records.db").exists()
    print(f"{shell[0]} ok")
print("OPENFLIP_ERASE_OK")
