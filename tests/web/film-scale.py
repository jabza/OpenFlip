"""The film's scaler: the same pictures with NEON as in plain C, and nothing read or written outside them."""
from pathlib import Path
import shutil
import subprocess
import tempfile

repo = Path(__file__).resolve().parents[2]
sources = [repo / "tests/web/film-scale.c", repo / "native/web/film-scale.c"]
flags = ["-std=gnu11", "-Wall", "-Wextra", "-Werror"]
with tempfile.TemporaryDirectory(prefix="openflip-film-") as tmp:
    plain, neon = Path(tmp) / "plain", Path(tmp) / "neon"
    subprocess.run(["cc", *flags, "-O1", "-g", "-fsanitize=address,undefined", *sources, "-lm", "-o", plain], check=True)
    expected = subprocess.check_output([plain], text=True)
    if shutil.which("arm-linux-gnueabihf-gcc") and shutil.which("qemu-arm"):
        subprocess.run(["arm-linux-gnueabihf-gcc", *flags, "-O2", "-static", "-mcpu=cortex-a7", "-mfpu=neon-vfpv4",
                        "-mfloat-abi=hard", "-mthumb", *sources, "-lm", "-o", neon], check=True)
        got = subprocess.check_output(["qemu-arm", "-cpu", "cortex-a7", neon], text=True)
        assert got == expected, "\n".join(f"{a}   {b}" for a, b in zip(expected.splitlines(), got.splitlines()) if a != b)
        print("OPENFLIP_FILM_SCALE_OK")
    else:
        print("OPENFLIP_FILM_SCALE_PLAIN_OK (no ARM compiler or qemu-arm for the other half)")
