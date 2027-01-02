"""Run the handset's rear camera driver, as the kernel patches leave it, on a simulated phone."""
from pathlib import Path
import re
import subprocess
import tempfile

repo = Path(__file__).resolve().parents[1]
patches = repo / "board/nokia-beatles/handset/patches"
folder = "drivers/media/platform/qcom/msm8905-cam"
with tempfile.TemporaryDirectory(prefix="openflip-camera-") as tmp:
    out = Path(tmp)
    for name in ("0330-nokia-2720-rear-camera.patch", "0501-nokia-2720-camera-without-stops.patch"):
        subprocess.run(["git", "apply", f"--include={folder}/*", patches / name], cwd=out, check=True)
    driver = out / folder / "msm8905-cam.c"
    # Empty stand-ins for the kernel's headers. videodev2.h is the real one.
    for header in re.findall(r"^#include <((?:linux|media)/\S+)>", driver.read_text(), re.M):
        if header != "linux/videodev2.h":
            (out / "fake" / header).parent.mkdir(parents=True, exist_ok=True)
            (out / "fake" / header).touch()
    binary = out / "camera-driver"
    subprocess.run(["gcc", "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused", "-Wno-sign-compare",
                    "-Wno-pointer-sign", "-Wno-int-to-pointer-cast", "-Wno-pointer-to-int-cast", "-fsanitize=undefined",
                    "-fno-sanitize=alignment", "-fno-sanitize-recover=all", "-pthread", "-I", out / "fake",
                    "-I", driver.parent, "-I", repo / "tests", repo / "tests/camera-driver.c", "-o", binary], check=True)
    subprocess.run([binary], check=True, timeout=300)
