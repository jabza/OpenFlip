#!/usr/bin/env python3
"""Offline preflight and opt-in staging for a private, radio-free FD304 RAM test."""
import argparse
from hashlib import sha256
import os
from pathlib import Path
import runpy
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BOARD = ROOT / "board/nokia-beatles/gpu"
audit = runpy.run_path(str(ROOT / "scripts/web-runtime-audit.py"))
elf, target_file = audit["elf"], audit["target_file"]
GALLIUM = "libgallium-26.2.8.so"
BACKEND = "usr/lib/gbm/dri_gbm.so"
FIRMWARE = ("a300_pm4.fw", "a300_pfp.fw")
PROBE, SMOKE = "openflip-gpu-probe", "openflip-web-smoke"
GRAPHICS = {"libgbm.so.1", "libEGL.so.1", "libGLESv2.so.2", "libdrm.so.2"}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_kernel(kernel):
    config = set((kernel / ".config").read_text().splitlines())
    fragment = (BOARD / "fd304.fragment").read_text().splitlines()
    required = {line for line in fragment if line.startswith("CONFIG_")}
    required.update(("CONFIG_FW_LOADER=y", "CONFIG_THERMAL_OF=y", "CONFIG_QCOM_TSENS=y"))
    forbidden = {line.split()[1] for line in fragment if line.startswith("# CONFIG_")}
    forbidden.update(("CONFIG_WCN36XX", "CONFIG_BT", "CONFIG_QCOM_Q6V5_MSS", "CONFIG_CMDLINE_FORCE"))
    conflicts = [line for line in config if line.partition("=")[0] in forbidden]
    require(not conflicts, "incompatible profile: " + " ".join(sorted(conflicts)))
    require(required <= config, "missing: " + " ".join(sorted(required - config)))
    boot = kernel / "arch/arm/boot"
    require((boot / "zImage").stat().st_size, "empty kernel")
    catalog = (kernel / "drivers/gpu/drm/msm/adreno/a3xx_catalog.o").read_bytes()
    image = (boot / "Image").read_bytes()
    for token in (b"\x00\x04\x00\x03", b"a300_pm4.fw\0", b"a300_pfp.fw\0"):
        require(token in catalog and token in image, "missing linked A304 catalogue or firmware names")
    require(b"msm.separate_gpu_kms=1" in image, "missing standalone GPU probe flag")


def check_tree(dtb):
    def read(node, prop=None, fmt="u"):
        cmd = ["fdtget", "-l", dtb, node] if prop is None else [
            "fdtget", "-d", "", "-t", fmt, dtb, node, prop]
        return subprocess.check_output(cmd, text=True).split()

    gpu, iommu = "/soc@0/gpu@1c00000", "/soc@0/iommu@1f08000"
    require(read("/", "compatible", "s")[:1] == ["nokia,beatles"] and
            read(gpu, "compatible", "s")[:2] == ["qcom,adreno-304.0", "qcom,adreno"],
            "expected Nokia Beatles Adreno 304")
    for node in (gpu, iommu, iommu + "/iommu-ctx@1000", iommu + "/iommu-ctx@2000"):
        require(read(node, "status", "s") in ([], ["okay"], ["ok"]), "disabled " + node)
        if "iommu-ctx@" in node:
            require("qcom,msm-iommu-v1-ns" in read(node, "compatible", "s"),
                    "expected non-secure IOMMU context")
    handle = read(iommu, "phandle")
    require(len(handle) == 1 and read(gpu, "iommus") == handle + ["1"] + handle + ["2"],
            "expected IOMMU contexts 1 and 2")
    for prop in ("clocks", "operating-points-v2", "power-domains", "interconnects"):
        require(read(gpu, prop), "missing GPU " + prop)
    zone = "/thermal-zones/gpu-thermal"
    trips = zone + "/trips"
    passive = set()
    critical = False
    for name in read(trips):
        trip = trips + "/" + name
        kind = read(trip, "type", "s")
        if kind == ["passive"]:
            passive.update(read(trip, "phandle"))
        if kind == ["critical"]:
            critical = True
    require(critical and passive and "cooling-maps" in read(zone),
            "GPU needs a passive cooling map and a critical trip")
    device = read(gpu, "phandle")
    for name in read(zone + "/cooling-maps"):
        node = zone + "/cooling-maps/" + name
        if (device and set(read(node, "trip")) & passive and
                read(node, "cooling-device")[:1] == device):
            return
    raise ValueError("no passive trip mapped to the GPU")


def graphics(sdk):
    root = sdk / "target"
    files = {}
    for name in sorted(GRAPHICS | {GALLIUM}):
        data = target_file(root, "usr/lib/" + name).read_bytes()
        elf(data, False, name)
        if name == GALLIUM:
            require(b"FD304\0" in data, "Mesa lacks FD304")
        files[name] = sha256(data).digest()
    backend = target_file(root, BACKEND).read_bytes()
    require(GALLIUM in elf(backend, False, "dri_gbm.so"), "GBM does not use pinned Gallium")
    return files, backend


def firmware(directory, pins):
    files = {}
    for name in FIRMWARE:
        path = directory / name
        require(path.is_file() and not path.is_symlink(), "missing regular " + name)
        size = path.stat().st_size
        require(8 <= size <= 256 * 1024 and size % 4 == 0, "invalid " + name)
        files["lib/firmware/qcom/" + name] = path.read_bytes()
    require(pins is not None, "supply an independently pinned SHA256SUMS for both A300 files")
    expected = {sha256(data).hexdigest() + "  " + Path(name).name for name, data in files.items()}
    require(sorted(pins.read_text().splitlines()) == sorted(expected), "A300 firmware hash mismatch")
    return files


def build_probes(sdk, directory):
    tools = sdk / "host/bin"
    flags = subprocess.check_output([tools / "pkg-config", "--cflags", "--libs",
                                     "gbm", "egl", "glesv2", "libdrm"], text=True)
    subprocess.run([tools / "arm-linux-gcc", "-std=c11", "-Os", "-D_FILE_OFFSET_BITS=64",
                    "-mcpu=cortex-a7", "-mfpu=neon-vfpv4", "-Wall", "-Wextra", "-Werror", ROOT / "native/probe/gpu.c",
                    ROOT / "native/web/film-scale.c", *shlex.split(flags), "-lm", "-o", directory / PROBE], check=True)
    subprocess.run([sys.executable, "-B", ROOT / "scripts/web-host-check.py", "--sdk", sdk,
                    "--link", directory / SMOKE], check=True)
    return {name: (directory / name).read_bytes() for name in (PROBE, SMOKE)}


def stage(target, mesa, blobs, programs):
    """Validate the complete install plan before adding any files. No service activation."""
    require(target.is_absolute() and target.resolve() == target and target != Path("/"),
            "expected private absolute target path without symlinks")
    require(set(blobs) == {"lib/firmware/qcom/" + name for name in FIRMWARE} and
            set(programs) == {PROBE, SMOKE}, "unexpected GPU assets")
    for subdir in ("usr/lib", "usr/bin", "lib/firmware", "etc"):
        path = target / subdir
        require(path.resolve() == path and path.is_dir(), "invalid staging directory " + subdir)
    env = (target / "etc/openflip-web.env").read_text()
    require("OPENFLIP_OFFLINE_TRIAL=1" in env.splitlines() and "OPENFLIP_WEB_RENDER_NODE=" not in env,
            "expected offline software default")
    require(not any(os.path.lexists(target / p) for p in
                    ("usr/lib/openflip-wifi", "usr/bin/wpa_supplicant", "usr/bin/openflip-wifi-connect")),
            "unexpected Wi-Fi profile")
    signatures, backend = mesa
    require(target_file(target, audit["LOADER"]) ==
            target_file(target, "usr/lib/ld-linux-armhf.so.3"), "unexpected ARM loader")
    for name, digest in signatures.items():
        data = target_file(target, "usr/lib/" + name).read_bytes()
        require(sha256(data).digest() == digest, "mismatched staged " + name)
    require(GRAPHICS <= set(elf(programs[PROBE], True)), "incomplete graphics probe")
    require(audit["ENGINE"] in elf(programs[SMOKE], True) and
            b"OPENFLIP_WPE_DMABUF_OK" in programs[SMOKE], "missing WPE DMA-BUF test")
    pending = list(elf(backend, False))
    for binary in programs.values():
        pending.extend(elf(binary, True))
    visited = set()
    while pending:
        name = pending.pop()
        if name in visited:
            continue
        visited.add(name)
        path = target_file(target, "usr/lib/" + name)
        if os.path.lexists(target / "lib" / name):
            require(target_file(target, "lib/" + name) == path, "shadowed library " + name)
        require(path.stat().st_mode & 0o004, "unreadable library " + name)
        pending.extend(elf(path.read_bytes(), False))
    plan = {**blobs, BACKEND: backend, "usr/bin/" + PROBE: programs[PROBE],
            "usr/bin/" + SMOKE: programs[SMOKE]}
    for name in plan:
        path = target / name
        require(path.parent.resolve() == path.parent and not os.path.lexists(path),
                "unsafe or occupied destination " + name)
    for name, data in plan.items():
        path = target / name
        path.parent.mkdir(exist_ok=True)
        with path.open("xb") as stream:
            stream.write(data)
        path.chmod(0o644 if name in blobs else 0o755)


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--sdk", type=Path, required=True, help="matching wpe-sdk-playback")
    parser.add_argument("--kernel", type=Path, required=True, help="private ARM kernel output")
    parser.add_argument("--dtb", type=Path, required=True, help="final board DTB")
    parser.add_argument("--firmware", type=Path, help="default SDK target/lib/firmware/qcom")
    parser.add_argument("--pins", type=Path, help="reviewed SHA256SUMS containing only the A300 pair")
    parser.add_argument("--stage", type=Path, help="opt in to staging in an offline RAM root before compression")
    args = parser.parse_args()
    checks = {"MESA": lambda: graphics(args.sdk), "KERNEL": lambda: check_kernel(args.kernel),
              "DT": lambda: check_tree(args.dtb),
              "FIRMWARE": lambda: firmware(args.firmware or args.sdk / "target/lib/firmware/qcom", args.pins)}
    results = {}
    for name, check in checks.items():
        try:
            results[name] = check()
            print("OPENFLIP_GPU_" + name + "_OK")
        except (OSError, ValueError, subprocess.CalledProcessError) as error:
            print("OPENFLIP_GPU_" + name + "_FAIL", error)
    if len(results) != len(checks):
        return 1
    if args.stage:
        for source in (args.sdk, args.kernel):
            require(not args.stage.resolve().is_relative_to(source.resolve()), "target inside build tree")
        with tempfile.TemporaryDirectory() as tmp:
            programs = build_probes(args.sdk, Path(tmp))
        stage(args.stage, results["MESA"], results["FIRMWARE"], programs)
        print("OPENFLIP_GPU_STAGED")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"gpu-ram: {error}")
