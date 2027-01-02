#!/usr/bin/env python3
"""Build and verify a standalone, timed cover-driver RAM session. Never uses USB."""
import argparse
import gzip
from hashlib import sha256
import os
from pathlib import Path
import runpy
import shutil
import struct
import subprocess
import tempfile

SCRIPTS = Path(__file__).resolve().parent
engine = runpy.run_path(str(SCRIPTS / "cover-driver-kernel.py"))
ROOT, VOL, WORK = (engine[key] for key in ("ROOT", "VOL", "WORK"))
BOARD_FILES = runpy.run_path(str(SCRIPTS / "cover-driver-dt.py"))["INPUTS"]
IMAGE = "OpenFlip-nokia-beatles-ram-test.img"
OUTPUT = Path("out/nokia-beatles/cover-driver")


def verify(work):
    engine["verify_volume"]()
    if (work.parent != VOL or not work.name.startswith("cover-ram.") or work.resolve() != work
            or work.stat().st_uid != os.getuid() or (work / "kernel").is_symlink()):
        raise SystemExit("Expected a private cover-ram directory on OPENFLIP_BUILD")
    if (work / "cover-build.sha256").read_text() != engine["fingerprint"](work):
        raise SystemExit("Cover kernel or input changed. Rebuild without --kernel-work.")


def snapshot(project):
    names = subprocess.check_output(
        ["git", "ls-files", "--cached", "--others", "--exclude-standard", "-z", "--",
         "board/nokia-beatles", "board/armv7/overlay/etc/machine-info", "native", "scripts", "simulator", "tests", "webkit/revision", "webkit/lean.cmake"], cwd=ROOT)
    for name in filter(None, names.split(b"\0")):
        rel = Path(os.fsdecode(name))
        # The installed system has a build of its own, with links that only make
        # sense in its root.
        if rel.is_relative_to("board/nokia-beatles/handset"):
            continue
        src = ROOT / rel
        if not src.exists():
            continue
        if src.is_symlink() or not src.is_file() or src.resolve() != src:
            raise SystemExit(f"Unexpected build input: {rel}")
        (project / rel).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, project / rel)


def verify_image(work, project, kernel, env, variant):
    wifi = variant == "wifi"
    web = variant in ("web", "wifi")
    # Validate the image using the existing offline loader checks, then bind
    # the payloads to this invocation's tested files, including the merged DT.
    directory = project / OUTPUT
    image = (directory / IMAGE).read_bytes()
    runpy.run_path(str(SCRIPTS / "boot-ram.py"))["validate"](
        image, (directory / "SHA256SUMS").read_text(), variant)
    stage, = work.glob("probe-build.*")
    payload, _, ram_size = struct.unpack_from("<III", image, 8)
    ram_offset = 2048 + ((payload + 2047) // 2048) * 2048
    tree = (stage / "phone-2core" / BOARD_FILES[0]).read_bytes()
    zimage = (kernel / "arch/arm/boot/zImage").read_bytes()
    if (image[2048:2048+payload] != zimage + tree or
            image[ram_offset:ram_offset+ram_size] != (stage / "initramfs.gz").read_bytes()):
        raise SystemExit("Image does not contain the tested kernel, DT or initramfs")
    # Inspect the packed bytes, not just the trees used to generate them.
    archive = gzip.decompress(image[ram_offset:ram_offset+ram_size])

    def cpio(*args):
        return subprocess.check_output(["cpio", "--quiet", *args], cwd=work, env=env, input=archive)

    names = cpio("-it").decode().splitlines()
    firmware = sorted("lib/firmware/" + name for name in BOARD_FILES[1:])
    if wifi:
        firmware = sorted([*firmware, "lib/firmware/regulatory.db", "lib/firmware/regulatory.db.p7s"])
    if (any(name.endswith(".ko") for name in names) or
            sorted(name for name in names if name.startswith("lib/firmware/")) != firmware):
        raise SystemExit("Unexpected module or firmware in RAM image")
    usr = stage / ("usr.squashfs" if web else "initfs/usr.squashfs")
    if web:
        sha = sha256(usr.read_bytes()).hexdigest()
        if (sha.encode() + b"\0" not in cpio("--extract", "--to-stdout", "init") or
                (stage / "usr.squashfs.sha256").read_text() != f"{sha}  usr.squashfs\n"):
            raise SystemExit("Wrong web runtime digest")
        for name in ("usr.squashfs", "usr.squashfs.sha256"):
            shutil.copyfile(stage / name, directory / name)
    for name in firmware if web else [*firmware, "usr.squashfs"]:
        if cpio("--extract", "--to-stdout", name) != (stage / "initfs" / name).read_bytes():
            raise SystemExit(f"Packed input mismatch: {name}")
    init = cpio("--extract", "--to-stdout", "init")
    unsquash = WORK / "rootfs/host/bin/unsquashfs"

    def read_usr(path):
        return subprocess.check_output([unsquash, "-processors", "1", "-cat",
                                        usr, path], cwd=work, env=env)

    shell = read_usr("bin/openflip-shell")
    if wifi:
        if (work / "camera").is_dir():
            if (b"OPENFLIP_CAMERA " not in init or b"msm8905-cam" not in shell or
                    read_usr("lib/openflip-camera/msm8905-cam.ko") !=
                    (work / "camera/msm8905-cam.ko").read_bytes()):
                raise SystemExit("Missing camera startup, client or matching module")
        if (work / "video-test.private").is_file() and (
                b"OPENFLIP_VIDEO " not in init or
                not read_usr("bin/openflip-video-test").startswith(b"\x7fELF")):
            raise SystemExit("Missing ARM video test or result marker")
        # Check the executable paths in the packed consumer as well as their targets.
        connect = read_usr("bin/openflip-wifi-connect")
        for consumer, name in ((shell, "openflip-wifi-connect"), (shell, "iw"),
                               (connect, "openflip-lease"), (connect, "wpa_supplicant"),
                               (connect, "udhcpc")):
            if (f"/usr/bin/{name}".encode() + b"\0" not in consumer or
                    not read_usr(f"bin/{name}").startswith(b"\x7fELF")):
                raise SystemExit(f"Missing Wi-Fi helper or call site: {name}")
        for name in engine["WIFI_MODULES"]:
            if read_usr("lib/openflip-wifi/" + Path(name).name) != (kernel / name).read_bytes():
                raise SystemExit(f"Unexpected WLAN module {name}")
    unit = read_usr("lib/systemd/system/openflip.service").decode().splitlines()
    command = "--web-handset" if web else "--handset"
    voltage_tag = b"OPENFLIP_VADC_LIVE " if wifi else b"OPENFLIP_VADC "
    if web and not all(marker in shell for marker in
                       (b"OPENFLIP_WIKI", b"OPENFLIP_WEB_POWER_STOP ", voltage_tag)):
        raise SystemExit("Missing web RAM diagnostics")
    limit = 3615 if wifi else 75 if web else 315
    if wifi and (b"--first-run" not in shell or b"--first-run" not in init or
                 b"--wifi-setup" not in shell or b"OPENFLIP_BROWSER" not in shell):
        raise SystemExit("Missing Wi-Fi setup or Browser diagnostics")
    if (b"/sys/kernel/debug" in init + shell or b"/dev/gpiochip" in shell or
            b"/dev/openflip-cover\0" not in shell or
            f"ExecStart=/bin/openflip-shell {command}" not in unit or
            f"RuntimeMaxSec={limit}s" not in unit or "SuccessAction=poweroff-force" not in unit or
            "FailureAction=poweroff-force" not in unit):
        raise SystemExit("Unexpected backend or session policy")
    print("Verified merged DTB", len(tree), "bytes, SHA256", sha256(tree).hexdigest())
    return directory


def build(kernel_work, variant="cover-driver", connectivity=None, video_test=False,
          camera=False, playback=False):
    wifi = variant == "wifi"
    web = variant in ("web", "wifi")
    verify(kernel_work)
    if wifi != (kernel_work / "wifi.private").exists():
        raise SystemExit("The kernel must match the requested Wi-Fi profile")
    work = Path(tempfile.mkdtemp(prefix="session.", dir=kernel_work))
    project = work / "project"
    snapshot(project)
    (work / "kernel").symlink_to(kernel_work / "kernel")
    for name in ("rootfs", "lvgl-9.4.0", "lvgl-arm"):
        (work / name).symlink_to(WORK / name)
    (work / "phone").mkdir()
    for name in BOARD_FILES:
        shutil.copyfile(WORK / "phone" / name, work / "phone" / name)
    prefix = WORK / "tools/usr"
    shell = work / "openflip-shell"
    env = dict(HOME=os.environ["HOME"], PATH=f"{prefix}/bin:/usr/local/bin:/usr/bin:/bin",
               LD_LIBRARY_PATH=str(prefix / "lib/x86_64-linux-gnu"), LC_ALL="C",
               WORK=str(work), TMPDIR=str(work), PYTHONDONTWRITEBYTECODE="1",
               OPENFLIP_NATIVE_BINARY=str(shell))

    def run(*args, cwd=project):
        subprocess.run(args, cwd=cwd, env=env, check=True)

    makefile = work / "client.mk"
    makefile.write_text(("WIFI_SETUP := 1\n" if wifi else "") + ("WEB_RAM := 1\n" if web else "") +
                        "include scripts/native.mk\nFLAGS += -DOPENFLIP_COVER_DRIVER=1\n")
    run("make", "-s", "-f", makefile, "-j3")
    frames = project / "out/frames"
    frames.mkdir(parents=True)
    run("timeout", "30s", "qemu-arm", "-cpu", "cortex-a7", "-L", work / "rootfs/staging",
        str(shell) + "-test", "--frames", cwd=frames)
    run("node", "tests/frames.cjs")
    (work / "cover-driver.private").touch()
    if variant in ("vadc", "vadc-screen"):
        (work / "vadc.private").touch()
        if variant == "vadc-screen":
            (work / "vadc-screen.private").touch()
    if web:
        (work / "web.private").touch()
        env["OPENFLIP_WEB_WORK"] = str(WORK)
        env["WPE_PLAYBACK"] = "1" if playback else "0"
    if wifi:
        if not connectivity or connectivity.parent != VOL or not connectivity.name.startswith("connectivity.") or \
                connectivity.resolve(strict=True) != connectivity or connectivity.stat().st_uid != os.getuid():
            raise SystemExit("Expected a private OpenFlip connectivity build")
        target = connectivity / "output/target"
        (work / "wifi.private").touch()
        if video_test:
            (work / "video-test.private").touch()
        if camera:
            run("bash", "scripts/camera-module.sh", WORK, kernel_work / "kernel", work / "camera")
        (work / "wifi-modules").mkdir()
        for name in engine["WIFI_MODULES"]:
            shutil.copyfile(kernel_work / "kernel" / name, work / "wifi-modules" / Path(name).name)
        env["OPENFLIP_WIFI_TARGET"] = str(target)
    run("bash", "scripts/phone-probe.sh", work, "--system", "--squashfs", "cover-driver")
    source = verify_image(work, project, kernel_work / "kernel", env, variant)
    verify(kernel_work)
    out = ROOT / OUTPUT.with_name(variant)
    if out.resolve() != out:
        raise SystemExit("Unexpected output directory symlink")
    out.mkdir(parents=True, exist_ok=True)
    files = ["usr.squashfs", "usr.squashfs.sha256"] if web else []
    for name in [*files, IMAGE, "SHA256SUMS"]:
        with tempfile.NamedTemporaryFile(dir=out, delete=False) as f:
            f.write((source / name).read_bytes())
        Path(f.name).replace(out / name)
        if (out / name).read_bytes() != (source / name).read_bytes():
            raise SystemExit(f"Output copy mismatch: {name}")
    print("OPENFLIP_" + variant.upper().replace("-", "_").removesuffix("_DRIVER") + "_RAM_OK", out / IMAGE)
    print("Private session", work)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel-work", type=Path, help="reuse an unchanged private cover-ram kernel")
    choice = parser.add_mutually_exclusive_group()
    parser.set_defaults(variant="cover-driver")
    choice.add_argument("--vadc-screen", dest="variant", action="store_const", const="vadc-screen",
                        help="show readings on the inner display only after USB disconnection")
    choice.add_argument("--vadc", dest="variant", action="store_const", const="vadc", help="build the short dual-channel battery diagnostic")
    choice.add_argument("--web", dest="variant", action="store_const", const="web", help="build a timed browser RAM trial with separate USB runtime")
    choice.add_argument("--wifi", dest="connectivity", type=Path, metavar="CONNECTIVITY_DIR",
                        help="test only the WLAN radio with local firmware and a verified browser runtime")
    parser.add_argument("--video-test", action="store_true",
                        help="run a silent VP8 software test during Wi-Fi setup (requires playback SDK)")
    parser.add_argument("--camera", action="store_true",
                        help="include the Nokia rear camera module in the Wi-Fi RAM build")
    parser.add_argument("--playback", action="store_true",
                        help="use the separate media-enabled WPE engine and GStreamer SDK")
    args = parser.parse_args()
    if (args.video_test or args.camera or args.playback) and not args.connectivity:
        parser.error("--video-test, --camera and --playback require --wifi")
    variant = "wifi" if args.connectivity else args.variant
    build(args.kernel_work or engine["build"](wifi=bool(args.connectivity)), variant,
          args.connectivity, args.video_test, args.camera, args.playback)
