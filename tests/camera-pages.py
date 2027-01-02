"""Run the shell's camera and scanner pages on this PC, with a made-up camera.

Needs the PC build of the shell in $WORK (make pc). No phone and no camera."""
import os
from pathlib import Path
import subprocess
import tempfile

repo = Path(__file__).resolve().parents[1]
work = Path(os.environ.get("WORK", "/mnt/wsl/openflip-build/work"))
built, lvgl = work / "pc", work / "lvgl-9.4.0"
objects = [path for path in sorted((built / "obj").rglob("*.o")) if path.name not in ("shell.o", "handset.o")]
assert objects, "Run make pc first"
with tempfile.TemporaryDirectory(prefix="openflip-camera-pages-") as tmp:
    subprocess.run([
        "cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", "-g", "-fsanitize=address,undefined",
        "-DOPENFLIP_PC", "-DOPENFLIP_WIFI", "-DLV_CONF_INCLUDE_SIMPLE", "-DLV_LVGL_H_INCLUDE_SIMPLE",
        "-I", lvgl, "-I", built, "-I", repo / "native", repo / "tests/camera-pages.c", repo / "native/wifi-setup.c",
        *objects, built / "lvgl/lib/liblvgl.a", "-lm", "-lsystemd", "-o", Path(tmp) / "pages"], check=True)
    subprocess.run([Path(tmp) / "pages"], cwd=tmp, timeout=60, check=True)
