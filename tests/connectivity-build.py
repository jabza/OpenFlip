"""Exercise the package guard on a disposable copy of a verified build."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def check(stage, expected=None):
    script = Path(__file__).resolve().parents[1] / "scripts/connectivity-build.sh"
    result = subprocess.run(["bash", script, "--check", stage], capture_output=True, text=True)
    if expected is None:
        if result.returncode or "OPENFLIP_CONNECTIVITY_BUILD_OK" not in result.stdout:
            raise SystemExit(result.stderr or "Missing package check result")
    elif not result.returncode or expected not in result.stderr:
        raise SystemExit(f"Expected rejection for {expected}, got {result.stderr}")


def test_copy(source, stage):
    for name in ("tmp", "dl", "output/host/bin"):
        (stage / name).mkdir(parents=True)
    for name in ("inputs.sha256", "profile.sha256", "profile.defconfig", "output/.config"):
        shutil.copyfile(source / name, stage / name)
    for name in ("openflip", "output/target"):
        shutil.copytree(source / name, stage / name, symlinks=True)
    readelf = "output/host/bin/arm-linux-readelf"
    (stage / readelf).symlink_to(source / readelf)
    target = stage / "output/target"

    def fixture(name):
        path = target / name
        if path.parent.resolve() != path.parent:
            raise SystemExit("Unexpected fixture symlink")
        return path

    check(stage)
    for name, reason in (
        ("etc/systemd/system/ModemManager.service", "missing mask"),
        ("usr/bin/qmicli", "missing ARM artifact"),
        ("usr/lib/ModemManager/libmm-plugin-qcom-soc.so", "missing ARM artifact"),
    ):
        path = fixture(name)
        held = path.rename(stage / "held")
        check(stage, reason)
        if path.is_symlink() or path.exists():
            raise SystemExit("Check unexpectedly repaired fixture")
        held.rename(path)
    for name, text, reason in (
        ("usr/share/dbus-1/system-services/mock.service", "Exec=/usr/bin/ModemManager\n", "unexpected D-Bus launcher"),
        ("etc/wpa_supplicant.conf", "network={}\n", "unexpected output"),
        ("usr/lib/firmware/test.dat", "fixture\n", "unexpected module or firmware"),
    ):
        path = fixture(name)
        with path.open("x") as stream:
            stream.write(text)
        check(stage, reason)
        if path.read_text() != text:
            raise SystemExit("Check changed fixture")
        path.unlink()
    check(stage)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("Usage: python3 tests/connectivity-build.py OUTPUT")
    source = Path(sys.argv[1])
    check(source)  # Validates the mount and private output before creating a sibling.
    with tempfile.TemporaryDirectory(prefix="connectivity.", dir=source.parent) as temp:
        test_copy(source, Path(temp))
    print("OPENFLIP_CONNECTIVITY_TEST_OK 6 invalid package trees rejected")
