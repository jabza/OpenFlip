#!/usr/bin/env python3
"""Put the program of the GPU's own small processor, and its licence, into a browser layer.

    python3 scripts/gpu-firmware.py LAYER

Qualcomm lets everybody pass these three files on together. They come from linux-firmware, are kept
in $WORK/downloads and are checked each time. They are the same for every phone with this kind of
GPU and hold nothing of one phone."""
import hashlib
import os
from pathlib import Path
import sys
import urllib.request

SOURCES = ("https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/{}?h=20241210",
           "https://gitlab.com/kernel-firmware/linux-firmware/-/raw/20241210/{}")
FILES = {
    "qcom/a300_pm4.fw": ("usr/lib/firmware/qcom/a300_pm4.fw", "f78c57e879e96a2c0ceeea31dbd30f7f1d4526f9c876e80481c654f08daaecd3"),
    "qcom/a300_pfp.fw": ("usr/lib/firmware/qcom/a300_pfp.fw", "b6e66400d46d52dc343d370b94362d564a765994bda47dc026961dd47a9ca7a9"),
    "LICENSE.qcom": ("usr/share/licenses/linux-firmware/LICENSE.qcom", "be904cd28cb292b80cdb6cf412ab0d9159d431671e987ad433c1f62e0988a9bc"),
}


def fetch(name, digest, downloads, sources=SOURCES):
    path = downloads / ("linux-firmware-" + Path(name).name)
    if path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest() == digest:
        return path.read_bytes()
    problems = []
    for source in sources:
        address = source.format(name)
        try:
            # kernel.org turns away Python's own name.
            request = urllib.request.Request(address, headers={"User-Agent": "build-script"})
            with urllib.request.urlopen(request, timeout=60) as answer:
                data = answer.read(1 << 20)
        except OSError as error:
            problems.append(f"{address}: {error}")
            continue
        if hashlib.sha256(data).hexdigest() == digest:
            downloads.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
            return data
        problems.append(f"{address}: another file than expected")
    raise SystemExit("gpu-firmware: " + "\n".join(problems))


def main():
    if len(sys.argv) != 2 or not (Path(sys.argv[1]) / "usr").is_dir():
        raise SystemExit("Usage: gpu-firmware.py LAYER")
    downloads = Path(os.environ.get("WORK", Path.home() / ".cache/openflip")) / "downloads"
    for name, (place, digest) in FILES.items():
        target = Path(sys.argv[1]) / place
        data = fetch(name, digest, downloads)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        target.chmod(0o644)
    print("OPENFLIP_GPU_FIRMWARE_OK")


if __name__ == "__main__":
    main()
