"""The device service puts the real handset kernel to sleep in QEMU.

    python3 -B tests/device-sleep.py --kernel zImage --root DIR [--cc arm-linux-gcc]

DIR is an unpacked ARM root with busybox, dbus-daemon, libsystemd and its
headers, such as Buildroot's staging or target. The machine is QEMU's, so
this proves the use of wakeup_count, the alarm and the wake source, not the
Nokia's own wake lines. Screen and battery are plain files."""
import argparse
import gzip
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

repo = Path(__file__).resolve().parents[1]
source = repo / "native/device"
INIT = r"""#!/bin/busybox sh
/bin/busybox --install -s /bin
export PATH=/bin DBUS_SYSTEM_BUS_ADDRESS=unix:path=/run/bus
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev 2>/dev/null
say() { echo "[$(cut -d. -f1 /proc/uptime) s] $*"; }
screen() { echo $1 > /tree/class/backlight/backlight/bl_power; }
poke() { openflip-device inhibit x >/dev/null & /bin/sleep 1; kill $!; }
screen 0
dbus-daemon --config-file=/etc/bus.conf --nofork 2>/dev/null &
/bin/sleep 1
openflip-device daemon --sysfs /tree --state /var/device --hurry 10 2>/dev/console &
/bin/sleep 12
# A kernel event, from the kernel: the card is seen without waiting for the tick.
mkdir -p /tree/bus/mmc/devices/a; echo SD > /tree/bus/mmc/devices/a/type
echo change > /sys/block/loop0/uevent; /bin/sleep 0.3
openflip-device status | grep '^card '
say "ONE two callers, in 30 s and in 10 s"
openflip-device wake-at +30; openflip-device wake-at +10
screen 4; poke
/bin/sleep 3; screen 0
say "TWO awake"
/bin/sleep 1
openflip-device status | grep wake_source
echo openflip_test > /sys/power/wake_lock; screen 4; poke
/bin/sleep 6; openflip-device set brightness 5
say "THREE slept $(cat /sys/power/suspend_stats/success) times"
openflip-device wake-at +22
echo openflip_test > /sys/power/wake_unlock
/bin/sleep 12; screen 0
say "FOUR awake"
device-client live
say "slept $(cat /sys/power/suspend_stats/success) times, failed $(cat /sys/power/suspend_stats/fail)"
echo GUEST_DONE
poweroff -f
"""
BUS = """<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-BUS Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig><type>session</type><listen>unix:path=/run/bus</listen><auth>EXTERNAL</auth>
<policy context="default"><allow send_destination="*"/><allow own="*"/>
<allow receive_type="method_call"/><allow receive_type="method_return"/>
<allow receive_type="error"/><allow receive_type="signal"/></policy></busconfig>"""
TREE = {"class/backlight/backlight/brightness": 9, "class/backlight/backlight/max_brightness": 14,
        "class/power_supply/b/type": "Battery", "class/power_supply/b/status": "Discharging",
        "class/power_supply/b/capacity": 50, "class/power_supply/b/voltage_now": 3900000,
        "class/power_supply/u/type": "USB", "class/power_supply/u/online": 0}


def find(root, name):
    return next(p for p in sorted(root.rglob(name)) if p.exists() and not p.is_dir())


def guest(args, temp):
    top = temp / "guest"
    for name in "bin lib etc proc sys dev run var tree/class".split():
        (top / name).mkdir(parents=True)
    libs = find(args.root, "libsystemd.so.0").parent
    flags = ["-std=c11", "-D_FILE_OFFSET_BITS=64", "-Wall", "-Wextra", "-Werror", "-Os", "-isystem", args.root / "usr/include",
             "-I", source, f"-L{libs}", f"-Wl,-rpath-link,{libs}"]
    daemon = [source / f"{name}.c" for name in "main state battery lights power storage vpn location gps nearby load netlink cli".split()]
    daemon.append(repo / "native/spotify/json.c")
    # Everything in /sys/power is the real kernel's here.
    subprocess.run([args.cc, "-D__real_attr_write=attr_write", "-D__wrap_attr_write=unused_attr_write",
                    *daemon, repo / "tests/device-stubs.c", *flags, "-Wl,--wrap=ioctl", "-lsystemd", "-lm",
                    "-o", top / "bin/openflip-device"], check=True)
    subprocess.run([args.cc, source / "client.c", repo / "tests/device-client.c", *flags, "-lsystemd",
                    "-o", top / "bin/device-client"], check=True)
    for name in "busybox", "dbus-daemon":
        shutil.copy(find(args.root, name), top / "bin" / name)
    for directory in {libs, find(args.root, "libc.so.6").parent}:
        for lib in directory.glob("*.so.*"):
            shutil.copy(lib, top / "lib" / lib.name)
    shutil.copy(find(args.root, "ld-linux-armhf.so.3"), top / "lib")
    (top / "init").write_text(INIT)
    (top / "init").chmod(0o755)
    (top / "etc/bus.conf").write_text(BUS)
    (top / "etc/passwd").write_text("root:x:0:0::/:/bin/sh\n")
    for path, value in TREE.items():
        (top / "tree" / path).parent.mkdir(parents=True, exist_ok=True)
        (top / "tree" / path).write_text(f"{value}\n")
    for name in "power", "kernel", "class/rtc", "class/wakeup":
        (top / "tree" / name).symlink_to("/sys/" + name)
    names = subprocess.run(["find", "."], cwd=top, stdout=subprocess.PIPE, check=True).stdout
    archive = subprocess.run(["cpio", "-o", "-H", "newc", "--quiet"], cwd=top, input=names,
                             stdout=subprocess.PIPE, check=True).stdout
    (temp / "initrd").write_bytes(gzip.compress(archive, 1))


parser = argparse.ArgumentParser()
parser.add_argument("--kernel", type=Path, required=True)
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", default="arm-linux-gnueabihf-gcc")
args = parser.parse_args()
with tempfile.TemporaryDirectory(prefix="openflip-device-sleep-") as scratch:
    guest(args, Path(scratch))
    run = subprocess.run(["qemu-system-arm", "-M", "virt", "-cpu", "cortex-a7", "-smp", "2", "-m", "512",
                          "-nographic", "-no-reboot", "-kernel", args.kernel, "-initrd", Path(scratch) / "initrd",
                          "-append", "console=ttyAMA0 rdinit=/init no_console_suspend quiet panic=5"],
                         stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=240)
log = run.stdout
try:
    assert "GUEST_DONE" in log, "the guest did not get to the end"
    assert re.search(r"^card 1\r?$", log, re.M), "no kernel event arrived"
    one, two = (int(re.search(rf"\[(\d+) s\] {word}", log)[1]) for word in ("ONE", "TWO"))
    assert 10 <= two - one <= 16, f"woken after {two - one} s"
    assert re.search(r"wake_source .*(rtc|pl031)", log), "the alarm is not named as the wake source"
    assert "THREE slept 1 times" in log, "slept although a wakeup source was active"
    assert re.search(r"slept [23] times, failed 0", log), "the second alarm did not wake it"
    assert log.count("wake time reached") >= 2 and "OPENFLIP_DEVICE_CLIENT_OK" in log
except AssertionError:
    print(log)
    raise
print("OPENFLIP_DEVICE_SLEEP_OK")
