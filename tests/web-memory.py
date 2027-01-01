"""Synthetic cgroup v2 and meminfo fixtures. No service or device required."""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="openflip-memory-") as scratch:
    temp = Path(scratch)
    test = temp / "report"
    subprocess.run(["cc", "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-Os",
                    "-Wall", "-Wextra", "-Werror", "-I", root / "native/probe",
                    "-x", "c", "-", "-o", test], check=True, text=True, input=r"""
#define WEB_MEMORY_SLICE "system.slice"
#define WEB_MEMORY_INFO "meminfo"
#include "web-memory.h"
int main(void)
{
    char line[128];
    web_memory_report(line);
    return fputs(line, stdout) < 0;
}
""")

    def check(current=-1, peak=-1, available=-1, high=-1, kills=-1):
        p = subprocess.run([test], cwd=temp, capture_output=True, timeout=3, check=True)
        assert not p.stderr
        expected = f"OPENFLIP_MEMORY {current} {peak} {available} {high} {kills}\n"
        assert p.stdout == expected.encode("ascii")

    check()
    info = temp / "meminfo"
    info.write_text("MemTotal: 512000 kB\nMemFree: 123 kB\nMemAvailable:   160001 kB\n")
    base = temp / "system.slice"
    for name in ["other.service", "openflip-web@.service", "openflip-web@x.service.old",
                 "openflip-web@x.socket", "unrelated-openflip-web@0.service"]:
        (base / name).mkdir(parents=True)
        (base / name / "memory.current").write_text("12345678\n")
    (base / "openflip-web@link.service").symlink_to(base / "other.service")
    check(available=160001)
    service = base / "openflip-web@0-123-456.service"
    (service / "child").mkdir(parents=True)
    (service / "child/memory.current").write_text("300000\n")
    (service / "memory.current").write_text("204801\n")
    (service / "memory.peak").write_text("4294967296\n")
    events = service / "memory.events"
    events.write_text("low 3\nhigh 16\nmax 5\noom 7\noom_kill 2\noom_group_kill 0\n")
    check(200, 4194304, 160001, 16, 2)
    info.write_text("MemAvailable: 999 MB\n")
    events.write_text("higher 100\nhigh 0\noom_kill_total 3\noom_group_kill 1\n")
    (service / "memory.current").write_text("-2048\n")
    (service / "memory.peak").write_text("999999999999999999999\n")
    check(high=0)
    (service / "memory.peak").unlink()
    os.mkfifo(service / "memory.peak")
    (service / "memory.current").write_text("0\n")
    events.write_text("high unknown\noom_kill 0\n")
    check(current=0, kills=0)
    (base / "openflip-web@1.service").mkdir()
    check()
print("OPENFLIP_WEB_MEMORY_OK")
