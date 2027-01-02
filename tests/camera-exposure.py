"""Run the rear camera's exposure and tone code from the kernel patches on a made-up sensor.

With quirc and LVGL in WORK (scripts/qr-build.sh WORK --fetch, scripts/fetch.sh)
it also reads a QR code from the pictures, as the scanner would.
"""
from hashlib import sha256
import os
from pathlib import Path
import re
import subprocess
import tarfile
import tempfile

repo = Path(__file__).resolve().parents[1]
work = Path(os.environ.get("WORK", "/mnt/wsl/openflip-build/work")).resolve()
name = "msm8905-cam-tone.h"


def header(patch):
    """The whole new file, as the patch adds it."""
    text = (repo / "board/nokia-beatles" / patch).read_text()
    hunk = re.search(rf"^--- /dev/null\n\+\+\+ b/\S*{re.escape(name)}\n@@ -0,0 \+1,(\d+) @@\n((?:\+.*\n)+)", text, re.M)
    lines = hunk[2].splitlines()
    if len(lines) != int(hunk[1]):
        raise SystemExit(f"{patch}: {name} is cut short")
    return "".join(line[1:] + "\n" for line in lines)


# The module for the RAM tests and the handset's first patch must behave the same.
# The handset's second one then adds the sensor's amplifier.
source = header("camera/beatles.patch")
if source != header("handset/patches/0330-nokia-2720-rear-camera.patch"):
    raise SystemExit(f"{name} differs between the two camera patches")


def handset(out):
    """The file as both of the handset's patches leave it."""
    for patch in ("0330-nokia-2720-rear-camera.patch", "0501-nokia-2720-camera-without-stops.patch"):
        subprocess.run(["git", "apply", f"--include=*/{name}", repo / "board/nokia-beatles/handset/patches" / patch],
                       cwd=out, check=True)
    return next(out.rglob(name)).read_text()


script = (repo / "scripts/qr-build.sh").read_text()
pin, digest = (re.search(rf"^{key}=(\w+)$", script, re.M)[1] for key in ("pin", "digest"))
archive = work / f"quirc-{pin}.tar.gz"
generator = work / "lvgl-9.4.0/src/libs/qrcode"
with tempfile.TemporaryDirectory(prefix="openflip-camera-") as tmp:
    out = Path(tmp)
    cc = ["gcc", "-std=gnu11", "-O2", "-fsanitize=undefined", "-fno-sanitize-recover=all", "-I", out]
    extra = []
    if archive.is_file() and generator.is_dir():
        if sha256(archive.read_bytes()).hexdigest() != digest:
            raise SystemExit("Wrong pinned quirc source digest")
        with tarfile.open(archive) as tar:
            for part in ("quirc.h", "quirc_internal.h", "quirc.c", "identify.c", "decode.c", "version_db.c"):
                (out / part).write_bytes(tar.extractfile(f"quirc-{pin}/lib/{part}").read())
        cc += ["-DWITH_QR", "-DLV_CONF_SKIP=1", "-DLV_USE_QRCODE=1", "-I", repo / "native/qr", "-isystem", generator]
        # Other people's code is built without our warnings and checks.
        for part in (out / "quirc.c", out / "identify.c", out / "decode.c", out / "version_db.c", generator / "qrcodegen.c"):
            extra.append(out / f"{part.stem}.o")
            subprocess.run([*cc, "-w", "-fno-sanitize=all", "-c", part, "-o", extra[-1]], check=True)
        extra.append(repo / "native/qr/decoder.c")
    else:
        print("No quirc or LVGL in WORK, so the QR code isn't read")
    with tempfile.TemporaryDirectory(prefix="openflip-camera-") as tree:
        kinds = {"RAM tests": source, "handset": handset(Path(tree))}
    for kind, text in kinds.items():
        print(kind, flush=True)
        (out / name).write_text(text)
        binary = out / "camera-exposure"
        subprocess.run([*cc, "-Wall", "-Wextra", "-Werror", repo / "tests/camera-exposure.c", *extra,
                        "-lm", "-o", binary], check=True)
        subprocess.run([binary], check=True, timeout=300)
