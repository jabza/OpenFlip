#!/usr/bin/env python3
"""Build the OpenFlip handset kernel, its modules and board description.

No USB, image or phone access. Usage, from the repository root:
  python3 scripts/handset-kernel.py [--work DIR] [--out DIR] [--source-only | --dtb-only]

The kernel is Linux 6.18.71 plus the ordered patches in
board/nokia-beatles/handset/patches. Each patch keeps its author and says
where it came from. The board description is the DTB already proven on the
TA-1168, with the small overlays in board/nokia-beatles/handset/dt on top.
"""
import argparse
from hashlib import sha256
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BOARD = ROOT / "board/nokia-beatles"
HANDSET = BOARD / "handset"
RELEASE = "6.18.71-openflip"
CONFIGS = (ROOT / "board/armv7/linux.config", BOARD / "linux-6.18.fragment", HANDSET / "kernel.config")
# Reviewed board code shared with the RAM test kernels. The first patch adds the calls into it.
BOARD_SOURCES = {
    "beatles-cover.inc": "drivers/gpu/drm/tiny", "openflip-cover.h": "drivers/gpu/drm/tiny",
    "beatles-hall.inc": "drivers/input/keyboard",
    "openflip-bms.h": "drivers/power/supply", "openflip-bms.inc": "drivers/power/supply",
}
DTB = "qcom-msm8905-nokia-beatles.dtb"
CHOICE = re.compile(r"^(?:# )?(CONFIG_\w+)(?:=| is not set)")


def merged_config():
    """Later files win, so a request can be checked line by line afterwards."""
    lines = {}
    for path in CONFIGS:
        for line in path.read_text().splitlines():
            match = CHOICE.match(line)
            if match:
                lines.pop(match[1], None)
                lines[match[1]] = line
    return "\n".join(lines.values()) + "\n"


def patches():
    return sorted((HANDSET / "patches").glob("[0-9][0-9][0-9][0-9]-*.patch"))


def source_key():
    digest = sha256()
    for path in [*patches(), *(BOARD / "cover-driver" / name for name in BOARD_SOURCES)]:
        digest.update(path.name.encode() + b"\0" + path.read_bytes() + b"\0")
    return digest.hexdigest()


def prepare(pristine, dest):
    """A private patched tree, made again only when a patch changes."""
    stamp = dest / ".openflip-series"
    if stamp.is_file() and stamp.read_text() == source_key():
        return
    if dest.exists():
        if not stamp.is_file():
            raise SystemExit(f"{dest} is not a tree made by this script")
        shutil.rmtree(dest)
    dest.parent.mkdir(parents=True, exist_ok=True)
    stage = Path(tempfile.mkdtemp(prefix=".linux.", dir=dest.parent))
    subprocess.run(["cp", "-a", "--reflink=auto", f"{pristine}/.", stage], check=True)
    for name, folder in BOARD_SOURCES.items():
        shutil.copyfile(BOARD / "cover-driver" / name, stage / folder / name)
    for patch in patches():
        result = subprocess.run(["patch", "-p1", "-F0", "-N", "--batch", "--no-backup-if-mismatch",
                                 "-d", stage, "-i", patch], text=True, capture_output=True)
        if result.returncode:
            raise SystemExit(f"{patch.name} does not apply\n{result.stdout}{result.stderr}")
    (stage / stamp.name).write_text(source_key())
    stage.rename(dest)


def board_dtb(source, output):
    """Merge every overlay into a copy of the pinned tree. The chip has two cores."""
    pins = dict(reversed(line.split()) for line in (BOARD / "inputs.sha256").read_text().splitlines())
    if sha256(source.read_bytes()).hexdigest() != pins[DTB]:
        raise SystemExit(f"Wrong board input {source}")
    with tempfile.TemporaryDirectory(dir=output.parent) as scratch:
        overlays = []
        for text in [BOARD / "cover-driver/ta-1168.dtso", *sorted((HANDSET / "dt").glob("*.dtso"))]:
            blob = Path(scratch) / f"{len(overlays)}.dtbo"
            subprocess.run(["dtc", "-q", "-@", "-I", "dts", "-O", "dtb", "-o", blob, text], check=True)
            overlays.append(blob)
        tree = Path(scratch) / "tree.dtb"
        subprocess.run(["fdtoverlay", "-i", source, "-o", tree, *overlays], check=True)
        for cpu in (2, 3):
            subprocess.run(["fdtput", "-t", "s", tree, f"/cpus/cpu@{cpu}", "status", "fail"], check=True)
        # Round trip so a malformed merge fails here and not in the loader.
        subprocess.run(["dtc", "-q", "-I", "dtb", "-O", "dtb", "-o", output, tree], check=True)


def board_inputs(work):
    source = work / "phone" / DTB
    if not source.is_file():
        subprocess.run(["python3", ROOT / "scripts/phone-sources.py", work / "phone"], check=True)
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--work", type=Path, default=Path(os.environ.get("WORK", Path.home() / ".cache/openflip")))
    parser.add_argument("--out", type=Path, help="default WORK/handset")
    parser.add_argument("--jobs", type=int, default=len(os.sched_getaffinity(0)))
    only = parser.add_mutually_exclusive_group()
    only.add_argument("--source-only", action="store_true", help="patch the source and stop")
    only.add_argument("--dtb-only", action="store_true", help="build just the board description")
    args = parser.parse_args()
    work = args.work.resolve()
    out = (args.out or work / "handset").resolve()
    out.mkdir(parents=True, exist_ok=True)
    board_dtb(board_inputs(work), out / "openflip-beatles.dtb")
    print("OPENFLIP_HANDSET_DTB_OK", sha256((out / "openflip-beatles.dtb").read_bytes()).hexdigest(), flush=True)
    if args.dtb_only:
        return
    pristine = work / "linux-6.18.71"
    if not pristine.is_dir():
        subprocess.run(["bash", ROOT / "scripts/fetch.sh", "linux", work], check=True)
    source, build = out / "linux", out / "kernel"
    prepare(pristine, source)
    print(f"Applied {len(patches())} patches in {source}", flush=True)
    if args.source_only:
        return
    build.mkdir(exist_ok=True)
    requested = build / "requested.config"
    requested.write_text(merged_config())
    shutil.copyfile(requested, build / ".config")
    compiler = os.environ.get("CROSS_COMPILE", "arm-linux-gnueabihf-")
    env = dict(os.environ, KBUILD_BUILD_USER="openflip", KBUILD_BUILD_HOST="builder", LC_ALL="C")
    make = ["make", "-s", "-C", source, f"O={build}", "ARCH=arm", f"CROSS_COMPILE={compiler}", f"-j{args.jobs}"]
    subprocess.run([*make, "olddefconfig"], env=env, check=True)
    subprocess.run(["python3", ROOT / "scripts/check-config.py", requested, build / ".config"], check=True)
    subprocess.run([*make, "zImage", "modules"], env=env, check=True)
    if (build / "include/config/kernel.release").read_text().strip() != RELEASE:
        raise SystemExit("Unexpected kernel release")
    modules = out / "modules"
    if modules.exists():
        shutil.rmtree(modules)
    subprocess.run([*make, f"INSTALL_MOD_PATH={modules}", "INSTALL_MOD_STRIP=1", "modules_install"], env=env, check=True)
    shutil.copyfile(build / "arch/arm/boot/zImage", out / "zImage")
    size = sum(path.stat().st_size for path in modules.rglob("*.ko*"))
    print(f"OPENFLIP_HANDSET_KERNEL_OK zImage {(out / 'zImage').stat().st_size} bytes, modules {size} bytes")


if __name__ == "__main__":
    main()
