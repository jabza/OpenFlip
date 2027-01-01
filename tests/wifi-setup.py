"""Cross-compile and run the private Wi-Fi screen with no network or device."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

repo = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--frames", type=Path, help="new directory for synthetic RGB565 previews")
args = parser.parse_args()
if args.frames:
    args.frames.mkdir(parents=True)
work = Path(os.environ.get("WORK", "/mnt/wsl/openflip-build/work"))
tools = work / "tools/usr"
triplet = subprocess.check_output(["gcc", "-dumpmachine"], text=True).strip()
with tempfile.TemporaryDirectory(prefix="openflip-wifi-ui-") as tmp:
    binary = Path(tmp) / "wifi-setup"
    (Path(tmp) / "brand.h").write_bytes(subprocess.check_output(
        ["python3", "-B", "scripts/brand-header.py"], cwd=repo))
    compile_cmd = [
        work / "rootfs/host/bin/arm-linux-gcc", "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror",
        "-DLV_CONF_INCLUDE_SIMPLE", "-DLV_LVGL_H_INCLUDE_SIMPLE",
        "-I", tmp, "-I", work / "lvgl-9.4.0", "-I", work, "-I", repo / "native",
        repo / "tests/wifi-setup.c", repo / "native/ink_16.c", work / "lvgl-arm/lib/liblvgl.a",
        "-lm", "-o", binary,
    ]
    for variant, flags in (("ram", ["-DOPENFLIP_WEB_RAM"]), ("installed", [])):
        cwd = Path(tmp) / variant
        cwd.mkdir()
        subprocess.run(compile_cmd + flags, env=dict(os.environ, TMPDIR=tmp), check=True)
        env = dict(os.environ, LD_LIBRARY_PATH=str(tools / "lib" / triplet))
        if args.frames:
            env["OPENFLIP_TEST_FRAMES"] = "1"
        subprocess.run([tools / "bin/qemu-arm", "-cpu", "cortex-a7", "-L", work / "rootfs/staging", binary],
                       cwd=cwd, env=env,
                       timeout=30, check=True)
        if args.frames:
            for screen in ("welcome", "networks", "password", "connected"):
                name = screen + ".rgb565"
                shutil.copyfile(cwd / name, args.frames / (variant + "-" + name))
