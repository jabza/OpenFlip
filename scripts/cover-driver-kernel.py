#!/usr/bin/env python3
"""Build a private, debugfs-free Beatles kernel. No image or device access."""
import argparse
from hashlib import sha256
import os
from pathlib import Path
import runpy
import subprocess
import tempfile

check = runpy.run_path(str(Path(__file__).with_name("cover-driver-check.py")))
ROOT, BOARD, VOL, WORK = (check[key] for key in ("ROOT", "BOARD", "VOL", "WORK"))
INPUTS = [
    ROOT / "board/armv7/linux.config", BOARD / "linux-6.18.fragment",
    BOARD / "cover-driver/beatles-cover.inc", BOARD / "cover-driver/beatles-hall.inc",
    BOARD / "cover-driver/openflip-cover.h", ROOT / "scripts/cover-driver-check.py",
    *(BOARD / "cover-driver" / name for name in check["BMS_FILES"]),
    Path(__file__).resolve(),
]
WIFI_FRAGMENT = BOARD / "wifi-6.18.fragment"
WIFI_MODULES = (
    "drivers/remoteproc/qcom_common.ko", "drivers/remoteproc/qcom_pil_info.ko",
    "drivers/soc/qcom/mdt_loader.ko", "drivers/soc/qcom/wcnss_ctrl.ko",
    "drivers/net/wireless/ath/wcn36xx/wcn36xx.ko", "drivers/remoteproc/qcom_wcnss_pil.ko",
)


def fingerprint(work):
    kernel = work / "kernel"
    paths = [*INPUTS, kernel / ".config", kernel / "arch/arm/boot/zImage", kernel / "System.map"]
    if (work / "wifi.private").is_file():
        paths.extend([WIFI_FRAGMENT, *(kernel / name for name in WIFI_MODULES)])
    return "".join(sha256(path.read_bytes()).hexdigest() + "\n" for path in paths)


def verify_volume():
    check["verify"]()
    if not os.getuid() or VOL.stat().st_uid != os.getuid() or WORK.resolve() != WORK:
        raise SystemExit("Expected the user's dedicated OpenFlip build volume")


def build(wifi=False):
    verify_volume()
    work = Path(tempfile.mkdtemp(prefix="cover-ram.", dir=VOL))
    print("Building isolated kernel in", work, flush=True)
    src, kernel = work / "src", work / "kernel"
    check["overlay"](src)
    kernel.mkdir()
    requested = kernel / "requested.config"
    requested.write_text("\n".join(path.read_text() for path in INPUTS[:2]) +
                         "\n# CONFIG_DEBUG_FS is not set\n")
    (kernel / ".config").write_bytes(requested.read_bytes())
    if wifi:
        subprocess.run(["bash", src / "scripts/kconfig/merge_config.sh", "-m", "-O", kernel,
                        requested, WIFI_FRAGMENT], cwd=work, check=True)
        requested.write_bytes((kernel / ".config").read_bytes())
        (work / "wifi.private").touch()
    env = dict(PATH="/usr/bin:/bin", WORK=str(WORK), HOME=os.environ["HOME"], TMPDIR=str(work),
               LC_ALL="C", KBUILD_BUILD_USER="openflip", KBUILD_BUILD_HOST="builder")
    jobs = min(8 if wifi else 3, len(os.sched_getaffinity(0)))
    make = ["bash", ROOT / "scripts/dev.sh", "-s", "-C", src, f"O={kernel}", f"-j{jobs}",
            "ARCH=arm", "CROSS_COMPILE=arm-linux-gnueabihf-"]
    # The private Ubuntu headers can ship a dangling libcrypto.so symlink.
    # Use the host's shared OpenSSL 3 for Kbuild's regulatory key extractor.
    if wifi and Path("/usr/lib/x86_64-linux-gnu/libcrypto.so.3").is_file():
        make.append("HOSTLDLIBS_extract-cert=-l:libcrypto.so.3")
    subprocess.run([*make, "olddefconfig"], env=env, cwd=work, check=True)
    subprocess.run(["python3", "-B", ROOT / "scripts/check-config.py", requested, kernel / ".config"],
                   env=env, cwd=work, check=True)
    subprocess.run([*make, "zImage", *(["modules"] if wifi else [])], env=env, cwd=work, check=True)
    if wifi and {str(p.relative_to(kernel)) for p in kernel.rglob("*.ko")} != set(WIFI_MODULES):
        raise SystemExit("Unexpected Wi-Fi module set")
    verify_volume()
    for name in check["BMS_FILES"]:
        if (src / check["BMS"].parent / name).read_bytes() != (BOARD / "cover-driver" / name).read_bytes():
            raise SystemExit(f"Battery source changed during kernel build: {name}")
    for name in ("beatles-cover.inc", "beatles-hall.inc", "openflip-cover.h"):
        parent = check["KEYS" if name == "beatles-hall.inc" else "PANEL"].parent
        if (src / parent / name).read_bytes() != (BOARD / "cover-driver" / name).read_bytes():
            raise SystemExit(f"Source changed during kernel build: {name}")
    if (kernel / "include/config/kernel.release").read_text().strip() != "6.18.71-openflip":
        raise SystemExit("Unexpected kernel release")
    symbols = (kernel / "System.map").read_text()
    for name in ("openflip_beatles_hall", "beats_write", "beats_ioctl", "beats_release", "openflip_sample_show"):
        if f" {name}\n" not in symbols:
            raise SystemExit(f"Driver symbol missing: {name}")
    (work / "cover-build.sha256").write_text(fingerprint(work))
    print("OPENFLIP_COVER_KERNEL_OK", work)
    return work


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--wifi", action="store_true", help="build the isolated Pronto/WLAN module set")
    build(parser.parse_args().wifi)
