#!/usr/bin/env python3
"""Stage and boot a disposable Phone1-only RAM image on ARM QEMU."""
import argparse
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import tempfile

REPO = Path(__file__).resolve().parents[1]


def stage(root, work, env):
    for name in ("bin", "lib", "sys", "dev", "proc"):
        (root / name).mkdir(parents=True)
    runpy.run_path(str(REPO / "scripts/phone-system.py"))["stage"](work / "rootfs/target", root)
    (root / "etc/openflip-phone-test").touch()
    if any(root.rglob("*ModemManager*")) or any((root / "usr/share/dbus-1/system-services").iterdir()):
        raise RuntimeError("Unexpected modem or D-Bus activation files")
    with (root / "etc/passwd").open("a") as users:
        users.write("test-client:!:990:990:Restricted test client:/:/bin/false\n")
    with (root / "etc/group").open("a") as groups:
        groups.write("test-client:x:990:\n")
    cc = work / "rootfs/host/bin/arm-linux-gcc"
    subprocess.run(["make", "-f", "scripts/native.mk", f"WORK={work}", work / "openflip-phone"],
                   cwd=REPO, env=env, check=True)
    shutil.copy(work / "openflip-phone", root / "bin/openflip-phone")
    subprocess.run([cc, "-std=c11", "-Os", "-s", "-Wall", "-Wextra", "-Werror",
                    REPO / "tests/phone-service-guest.c", "-lsystemd", "-o", root / "bin/phone-check"],
                   env=env, check=True)
    # Leave the deployed daemon, unit and bus policy untouched. Test clients
    # run under separate real systemd identities on the guest's system bus.
    units = root / "usr/lib/systemd/system"
    for name, dependency, identity, mode in (
        ("phone-denied", "openflip-phone", "User=test-client\nGroup=test-client\nRemainAfterExit=yes", "denied"),
        ("phone-status", "phone-denied", "SupplementaryGroups=openflip-phone", "status"),
    ):
        success = "SuccessAction=poweroff-force" if mode == "status" else ""
        (units / f"{name}.service").write_text(f"""[Unit]
DefaultDependencies=no
Requires={dependency}.service
After={dependency}.service
FailureAction=poweroff-force
{success}

[Service]
Type=oneshot
{identity}
ExecStart=/bin/phone-check --{mode}
NoNewPrivileges=yes
CapabilityBoundingSet=
TimeoutStartSec=12s
StandardOutput=tty
StandardError=tty
""")


def check(work, kernel, scratch):
    env = dict(os.environ, TMPDIR=str(scratch))
    tools = work / "tools/usr"
    if (tools / "bin/qemu-system-arm").is_file():
        triplet = subprocess.check_output(["gcc", "-dumpmachine"], text=True).strip()
        env["PATH"] = f"{tools}/bin:" + env["PATH"]
        env["LD_LIBRARY_PATH"] = str(tools / "lib" / triplet)
    root = scratch / "initfs"
    stage(root, work, env)
    paths = [root, *sorted(root.rglob("*"))]
    for path in paths:
        os.utime(path, (0, 0), follow_symlinks=False)
    manifest = b"".join(os.fsencode(path.relative_to(root)) + b"\0" for path in paths)
    image = scratch / "phone-test.cpio"
    with image.open("wb") as output:
        subprocess.run(["cpio", "--null", "-o", "-H", "newc", "--owner=0:0", "--reproducible"],
                       cwd=root, input=manifest, stdout=output, env=env, check=True)
    log = scratch / "console.log"
    # This minimal image has no journald. Route guest diagnostics to its serial log.
    cmdline = ("console=ttyAMA0,115200 panic=1 rdinit=/usr/lib/systemd/systemd "
               "systemd.unit=phone-status.service systemd.log_target=console systemd.show_status=0 "
               "systemd.default_standard_output=tty systemd.default_standard_error=tty")
    with log.open("wb") as output:
        result = subprocess.run(["qemu-system-arm", "-M", "virt", "-cpu", "cortex-a7",
                                 "-smp", "1", "-m", "512M", "-nodefaults", "-nic", "none",
                                 "-display", "none", "-serial", "stdio", "-monitor", "none",
                                 "-no-reboot", "-kernel", kernel, "-initrd", image, "-append", cmdline],
                                stdin=subprocess.DEVNULL, stdout=output, stderr=subprocess.STDOUT,
                                timeout=75, env=env)
    lines = log.read_text(errors="replace").splitlines()
    evidence = [line for line in lines if line.startswith("OPENFLIP_PHONE_")]
    expected = ["OPENFLIP_PHONE_DENIED_OK", "OPENFLIP_PHONE_CREDENTIALS_OK", "OPENFLIP_PHONE_OFFLINE_OK",
                "OPENFLIP_PHONE_RECORDS_OK"]
    if (result.returncode or [line.split()[0] for line in evidence] != expected
            or any("Kernel panic" in line or "Oops:" in line for line in lines)
            or not any("reboot: Power down" in line for line in lines)):
        raise RuntimeError("Phone1 guest failed\n" + "\n".join(lines[-35:]))
    print("\n".join(evidence))
    print(f"OPENFLIP_PHONE_QEMU_OK kernel={kernel.parents[3].name} poweroff=1")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--volume", type=Path, default=Path("/mnt/wsl/openflip-build"))
    parser.add_argument("--kernel", choices=("kernel-beatles", "kernel"), default="kernel-beatles")
    parser.add_argument("--keep", action="store_true", help="keep the private image and console log")
    args = parser.parse_args()
    volume = args.volume.resolve(strict=True)
    work = volume / "work"
    kernel = work / args.kernel / "arch/arm/boot/zImage"
    if not kernel.is_file():
        parser.error(f"Missing prebuilt ARM kernel {kernel}")
    os.nice(12)
    if args.keep:
        scratch = Path(tempfile.mkdtemp(prefix="phone-test.", dir=volume))
        print(f"Retaining {scratch}", flush=True)
        check(work, kernel, scratch)
    else:
        with tempfile.TemporaryDirectory(prefix="phone-test.", dir=volume) as scratch:
            check(work, kernel, Path(scratch))


if __name__ == "__main__":
    main()
