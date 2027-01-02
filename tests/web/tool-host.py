"""Offline Linux socketpair, origin and private-directory checks for the tool host."""
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

repo = Path(__file__).resolve().parents[2]
flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "glib-2.0"],
                                            text=True))
with tempfile.TemporaryDirectory(prefix="openflip-tool-host-") as tmp:
    target = Path(tmp) / "test"
    manifest = subprocess.check_output([sys.executable, "-B", "scripts/web-tools-header.py"], cwd=repo)
    (Path(tmp) / "web-tools.h").write_bytes(manifest)
    subprocess.run(["cc", "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror", "-I", tmp,
                    repo / "tests/web/tool-host.c", *flags, "-o", target], check=True)
    subprocess.run([target, tmp], check=True, timeout=10)
    subprocess.run(["cc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                    repo / "tests/web/film.c", repo / "native/web/film.c", "-lm", "-o", target], check=True)
    subprocess.run([target, tmp], check=True, timeout=10)
