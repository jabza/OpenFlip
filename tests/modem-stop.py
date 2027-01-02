"""The real handset kernel lets go of the modem's channels in QEMU.

    python3 -B tests/modem-stop.py --kernel zImage --root DIR

DIR is an unpacked ARM root with busybox, such as Buildroot's target. The
shared memory of the processors is made up and holds no channels. So this
proves that the edge with its wakeup source goes and comes back, as at every
power off and after a crash of the modem, not that the modem itself stops."""
import argparse
import gzip
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

INIT = """#!/bin/busybox sh
/bin/busybox --install -s /bin
export PATH=/bin
mount -t proc proc /proc; mount -t sysfs sys /sys
cd /sys/bus/platform/drivers/qcom-smd
for turn in 1 2 3; do
    echo "TURN $turn: wakeup $(cat smd/smd:modem/power/wakeup), sources $(ls -d smd/smd:modem/wakeup/wakeup* | wc -l)"
    [ $turn = 2 ] && echo disabled > smd/smd:modem/power/wakeup
    echo smd > unbind
    [ -e /sys/devices/platform/smd/smd:modem ] && echo "STILL THERE"
    echo smd > bind
done
sleep 1
echo GUEST_DONE
poweroff -f
"""
NODES = """
/ {
	reserved-memory {
		#address-cells = <2>; #size-cells = <2>; ranges;
		smem@5f000000 {
			compatible = "qcom,smem"; reg = <0 0x5f000000 0 0x100000>; no-map;
			hwlocks = <&tcsr_mutex 3>;
		};
		registers@5f100000 { reg = <0 0x5f100000 0 0x40000>; no-map; };
	};
	tcsr_mutex: hwlock@5f100000 {
		compatible = "qcom,tcsr-mutex"; reg = <0 0x5f100000 0 0x20000>; #hwlock-cells = <1>;
	};
	apcs: syscon@5f120000 { compatible = "syscon"; reg = <0 0x5f120000 0 0x1000>; };
	smd {
		compatible = "qcom,smd";
		modem {
			interrupts = <0 100 1>; qcom,ipc = <&apcs 8 12>; qcom,smd-edge = <0>; wakeup-source;
		};
	};
};
"""


def smem():
    """As the boot loader leaves it: version 11, set up, nothing allocated."""
    version = [0] * 32
    version[7] = 11 << 16
    start = 64 + 128 + 16 + 512 * 16
    return (bytes(64) + struct.pack("<32I4I", *version, 1, start, 0x100000 - 4096 - start, 0)).ljust(0x100000, b"\0")


parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--kernel", required=True)
parser.add_argument("--root", required=True, type=Path)
args = parser.parse_args()
machine = ["qemu-system-arm", "-M", "virt", "-cpu", "cortex-a7", "-smp", "2", "-m", "512", "-nographic"]
with tempfile.TemporaryDirectory() as scratch:
    scratch = Path(scratch)
    root = scratch / "root"
    for name in ("bin", "lib", "proc", "sys", "dev"):
        (root / name).mkdir(parents=True)
    shutil.copy(args.root / "bin/busybox", root / "bin")
    for name in ("ld-linux-armhf.so.3", "libc.so.6", "libm.so.6", "libresolv.so.2", "libcrypt.so.1", "libcrypt.so.2"):
        if (args.root / "lib" / name).exists():
            shutil.copy(args.root / "lib" / name, root / "lib")
    (root / "init").write_text(INIT)
    (root / "init").chmod(0o755)
    names = subprocess.run(["find", "."], cwd=root, check=True, capture_output=True).stdout
    initrd = subprocess.run(["cpio", "-o", "-H", "newc", "-R", "0:0", "--quiet"], cwd=root, input=names,
                            check=True, capture_output=True).stdout
    (scratch / "initrd").write_bytes(gzip.compress(initrd, 1))
    (scratch / "smem").write_bytes(smem())
    subprocess.run([*machine[:2], f"virt,dumpdtb={scratch}/virt.dtb", *machine[3:]], check=True, capture_output=True)
    text = subprocess.run(["dtc", "-q", "-I", "dtb", "-O", "dts", scratch / "virt.dtb"], check=True,
                          capture_output=True, text=True).stdout
    subprocess.run(["dtc", "-q", "-I", "dts", "-O", "dtb", "-o", scratch / "dtb"], input=text + NODES, text=True, check=True)
    log = subprocess.run([*machine, "-no-reboot", "-kernel", args.kernel, "-initrd", scratch / "initrd",
                          "-dtb", scratch / "dtb",
                          "-device", f"loader,file={scratch}/smem,addr=0x5f000000,force-raw=on",
                          "-append", "console=ttyAMA0 rdinit=/init panic=-1"],
                         stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=120).stdout
wanted = ["TURN 1: wakeup enabled, sources 1", "TURN 2: wakeup enabled, sources 1", "TURN 3: wakeup enabled, sources 1",
          "GUEST_DONE"]
if not all(line in log for line in wanted) or any(bad in log for bad in ("STILL THERE", "WARNING:", "Oops", "BUG:")):
    raise SystemExit(log + "\nOPENFLIP_MODEM_STOP_FAILED")
print("OPENFLIP_MODEM_STOP_OK")
