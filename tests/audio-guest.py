"""The phone's sound in an emulator: its kernel and sound drivers, the sound part
of its device tree, alsa-lib with the phone's asound.conf, and audio.c. Only the
DSP and the codec's registers are made up, by tests/audio-dsp.c.

    python3 -B scripts/handset-kernel.py --work WORK --out OUT
    python3 -B tests/audio-guest.py --handset OUT --alsa DIR

DIR holds alsa-lib for the phone with its headers, such as Buildroot's staging
directory. Needs qemu-system-arm, dtc, kmod, xz and the cross compiler.
It proves that the parts fit together. It says nothing about how it sounds."""
import argparse
import gzip
import lzma
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

REPO = Path(__file__).resolve().parents[1]
CROSS = "arm-linux-gnueabihf-"


def tree(path):
    return subprocess.run(["dtc", "-q", "-I", "dtb", "-O", "dts", path], capture_output=True, text=True, check=True).stdout


def device_tree(phone, virt, out):
    """Moves the phone's sound nodes into the emulated machine, unchanged but for
    register addresses, with stand-ins for the clock, supplies and interrupts.
    Returns what each of them is compatible with."""
    source = tree(phone)

    def node(name):
        at = re.search(r"^\t+" + re.escape(name) + r" \{$", source, re.M)
        depth, i = 1, at.end()
        while depth:
            depth += {"{": 1, "}": -1}.get(source[i], 0)
            i += 1
        return source[at.start():i] + ";\n"

    sound = re.sub(r"\n\t+pinctrl-\d = .*?;", "", node("sound@7702000"))
    sound = sound.replace("0x7702000", "0x4f002000").replace("0x7702004", "0x4f002004")
    digital, analog = node("audio-codec@771c000").replace("0x771c000", "0x4f01c000"), node("audio-codec@f000")
    clock = re.search(r"clocks = <(0x\w+) ", digital)[1]
    parent = re.search(r"interrupt-parent = <(0x\w+)>", analog)[1]
    supplies = "".join(f'supply{i} {{ compatible = "regulator-fixed"; regulator-name = "supply{i}"; phandle = <{p}>; }};\n'
                       for i, p in enumerate(re.findall(r"-supply = <(0x\w+)>", analog)))
    dsp = node("apr")
    buffers = re.sub(r"reg = <0x9fa00000 (\w+)>", r"reg = <0 0x4f200000 0 \1>", node("sound@9fa00000"))
    text = tree(virt).rstrip().replace('compatible = "linux,dummy-virt";', 'compatible = "nokia,beatles", "linux,dummy-virt";', 1)
    assert text.endswith("};")
    subprocess.run(["dtc", "-q", "-I", "dts", "-O", "dtb", "-o", out], text=True, check=True, input=text[:-2] + f"""
        reserved-memory {{ #address-cells = <2>; #size-cells = <2>; ranges;
            registers@4f000000 {{ reg = <0 0x4f000000 0 0x100000>; no-map; }};
            {buffers} }};
        xo {{ compatible = "fixed-clock"; #clock-cells = <0>; clock-frequency = <19200000>; phandle = <{clock}>; }};
        {supplies}
        pmic {{ compatible = "test,pmic"; interrupt-controller; #interrupt-cells = <4>; phandle = <{parent}>;
            #address-cells = <1>; #size-cells = <0>; {analog} }};
        dsp {{ compatible = "test,dsp"; {dsp} }};
        soc@0 {{ compatible = "simple-bus"; #address-cells = <1>; #size-cells = <1>; ranges = <0 0 0 0x80000000>;
            {sound} {digital} }};
    }};""")
    return re.findall(r'compatible = "([^"\\]+)', sound + digital + analog + dsp)


def modules(handset, root, devices):
    """Copies the modules that udev would load for these devices, and what they
    need, in an order that loads. A device without a module stops the test."""
    found = {p.name.split(".")[0].replace("_", "-"): p for p in (handset / "modules").rglob("*.ko*")}
    info = lambda name, field: subprocess.check_output(["modinfo", "-F", field, found[name]], text=True).split()
    alias = {text: name for name in found for text in info(name, "alias")}
    order = []

    def add(name):
        name = name.replace("_", "-")
        if name in order:
            return
        for need in ",".join(info(name, "depends")).split(","):
            if need:
                add(need)
        order.append(name)
        data = found[name].read_bytes()
        (root / f"{name}.ko").write_bytes(lzma.decompress(data) if found[name].suffix == ".xz" else data)

    for device in devices:
        add(alias["of:N*T*C" + device])
    add(alias["net-pf-42"])  # the kernel asks for it by itself when the DSP appears
    return order


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--handset", type=Path, required=True, help="output directory of scripts/handset-kernel.py")
    parser.add_argument("--alsa", type=Path, required=True, help="root with usr/include/alsa, usr/lib and usr/share/alsa")
    args = parser.parse_args()
    handset, alsa = args.handset.resolve(), args.alsa.resolve()
    with tempfile.TemporaryDirectory(prefix="openflip-audio-") as tmp:
        tmp = Path(tmp)
        root, build = tmp / "root", tmp / "module"
        for folder in ("dev", "proc", "sys", "tmp", "lib", "etc", "usr/share"):
            (root / folder).mkdir(parents=True)
        build.mkdir()

        shutil.copy(REPO / "tests/audio-dsp.c", build)
        (build / "Kbuild").write_text("obj-m := audio-dsp.o\nccflags-y := -I$(srctree)/drivers/rpmsg\n")
        subprocess.run(["make", "-s", "-C", handset / "kernel", f"M={build}", "ARCH=arm",
                        "CROSS_COMPILE=" + os.environ.get("CROSS_COMPILE", CROSS), "modules"], check=True)
        machine = ["qemu-system-arm", "-cpu", "cortex-a7", "-smp", "1", "-m", "256", "-nographic"]
        subprocess.run([*machine, "-M", f"virt,dumpdtb={tmp / 'virt.dtb'}"], check=True, capture_output=True)
        devices = device_tree(handset / "openflip-beatles.dtb", tmp / "virt.dtb", tmp / "guest.dtb")
        order = modules(handset, root, devices)
        shutil.copy(build / "audio-dsp.ko", root)
        (root / "modules").write_text("".join(f"/{name}.ko\n" for name in [*order, "audio-dsp"]))

        # Only the headers of libsystemd: the guest has an event loop of its own.
        (tmp / "include").mkdir()
        (tmp / "include/systemd").symlink_to("/usr/include/systemd")
        subprocess.run([CROSS + "gcc", "-std=c11", "-O1", "-Wall", "-Wextra", "-Werror", "-I", tmp / "include",
                        "-I", alsa / "usr/include", REPO / "tests/audio-guest.c", "-L", alsa / "usr/lib",
                        "-lasound", "-lm", "-o", root / "init"], check=True)
        for library in ("ld-linux-armhf.so.3", "libc.so.6", "libm.so.6"):
            path = subprocess.check_output([CROSS + "gcc", f"-print-file-name={library}"], text=True).strip()
            shutil.copy(path, root / "lib" / library)
        shutil.copy(alsa / "usr/lib/libasound.so.2", root / "lib")
        shutil.copytree(alsa / "usr/share/alsa", root / "usr/share/alsa")
        shutil.copy(REPO / "board/nokia-beatles/handset/rootfs/etc/asound.conf", root / "etc")
        (root / "etc/group").write_text("root:x:0:\naudio:x:29:\n")
        (root / "etc/passwd").write_text("root:x:0:0::/:/bin/false\n")

        names = "\n".join(str(p.relative_to(root)) for p in sorted(root.rglob("*")))
        archive = subprocess.run(["cpio", "-o", "-H", "newc", "--quiet"], cwd=root, input=names.encode(),
                                 capture_output=True, check=True).stdout
        (tmp / "initrd").write_bytes(gzip.compress(archive, 1))

        # The emulated clock counts instructions, so a busy computer can't cause a dropout.
        guest = subprocess.Popen([*machine, "-M", "virt", "-no-reboot", "-icount", "shift=1,sleep=off",
                                  "-kernel", handset / "zImage", "-initrd", tmp / "initrd", "-dtb", tmp / "guest.dtb",
                                  "-append", "console=ttyAMA0 rdinit=/init quiet loglevel=4 log_buf_len=1M printk.devkmsg=on panic=-1"],
                                 stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, text=True, errors="replace")
        text = ""
        for line in guest.stdout:
            print(line.rstrip())
            text += line
        guest.wait()
    if "OPENFLIP_GUEST_AUDIO_OK" not in text or "FAIL" in text:
        raise SystemExit("OPENFLIP_AUDIO_GUEST_FAIL")
    print("OPENFLIP_AUDIO_GUEST_OK")


if __name__ == "__main__":
    main()
