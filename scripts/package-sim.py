"""Assemble private, local OpenFlip simulation kits. Never flash or publish them."""
import argparse
import hashlib
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "out"
INSTRUCTIONS = ROOT / "docs/testing-kit.md"
KERNEL = "kernel/arch/arm/boot/zImage"
PROBE = "kernel/probe.cpio"
ROOTFS = "rootfs/images/rootfs.ext4"


def checked(base, name):
    path = (base / name).resolve(strict=True)
    if not path.is_relative_to(base) or not path.is_file() or not path.stat().st_size:
        raise ValueError(f"Invalid kit input: {name}")
    return path


def simulator_files():
    base = ROOT / "simulator"
    names = {"index.html", "style.css", "model.js", "ui.js", "browser.js",
             "brand.js", "GPL-3.0.txt", "fonts/VT323-Regular.ttf", "fonts/OFL.txt",
             "fonts/ink.js", "fonts/INK-OFL.txt"}
    # Include additional UI modules, font assets and their notices only.
    for pattern in ("*.js", "*.css", "*.svg", "fonts/**/*.js", "fonts/**/*.ttf",
                    "fonts/**/*.woff", "fonts/**/*.woff2",
                    "fonts/**/*.txt", "fonts/**/LICENSE*", "fonts/**/OFL*"):
        names.update(p.relative_to(base).as_posix() for p in base.glob(pattern)
                     if p.is_file() and not p.name.startswith("."))
    return {name: checked(base, name) for name in sorted(names)}


def guest_files(work):
    base = work.resolve(strict=True)
    files = {name: checked(base, name) for name in (KERNEL, PROBE, ROOTFS)}
    for mode, image, markers in (
        ("early", PROBE, ("OPENFLIP_EARLY_OK",)),
        ("systemd", ROOTFS, ("OPENFLIP_LVGL_OK", "OPENFLIP_SMOKE_OK")),
    ):
        log = checked(base, f"qemu-{mode}.log")
        text = log.read_text(errors="replace")
        if any(log.stat().st_mtime_ns < files[f].stat().st_mtime_ns for f in (KERNEL, image)):
            raise ValueError(f"{mode} log predates the image. Rerun the boot test.")
        if (not all(token in text for token in (*markers, "reboot: Power down")) or
                any(token in text for token in ("Kernel panic", "Oops:", "BUG:", "Out of memory:", "FAILED"))):
            raise ValueError(f"{mode} guest did not pass. Rerun the boot test.")
    files["scripts/qemu.sh"] = ROOT / "scripts/qemu.sh"
    return files


def package(name, files):
    OUT.mkdir(exist_ok=True)
    destination = OUT / f"OpenFlip-{name}.zip"
    # Fixed entry names and timestamps, with no host paths or logs in the archive.
    with tempfile.TemporaryDirectory(dir=OUT) as tmp:
        archive = Path(tmp) / destination.name
        sums = []
        with zipfile.ZipFile(archive, "w") as kit:
            for relative, source in {**files, "README.md": INSTRUCTIONS}.items():
                entry = zipfile.ZipInfo(relative)
                entry.compress_type = zipfile.ZIP_DEFLATED
                sha = hashlib.sha256()
                with source.open("rb") as src, kit.open(entry, "w") as dst:
                    for block in iter(lambda: src.read(1024 * 1024), b""):
                        dst.write(block)
                        sha.update(block)
                sums.append(f"{sha.hexdigest()}  {relative}\n")
            kit.writestr(zipfile.ZipInfo("SHA256SUMS"), "".join(sums))
        archive.replace(destination)
    print(destination.name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, help="also package the tested QEMU images in this Linux build cache")
    args = parser.parse_args()
    try:
        package("simulator", simulator_files())
        if args.work:
            package("armv7-qemu", guest_files(args.work))
    except (OSError, ValueError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
