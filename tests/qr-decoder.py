"""Exercise ARM QR capture and decoding with a fake V4L2 camera and generated symbols."""
import os
from pathlib import Path
import subprocess
import tempfile

repo = Path(__file__).resolve().parents[1]
work = Path(os.environ.get("WORK", "/mnt/wsl/openflip-build/work")).resolve()
tools = work / "tools/usr"
triplet = subprocess.check_output(["gcc", "-dumpmachine"], text=True).strip()
lvgl = work / "lvgl-9.4.0"
with tempfile.TemporaryDirectory(prefix="openflip-qr-") as tmp:
    out = Path(tmp)
    env = dict(os.environ, TMPDIR=tmp, LD_LIBRARY_PATH=str(tools / "lib" / triplet))
    subprocess.run(["bash", repo / "scripts/qr-build.sh", work, tmp], env=env, check=True)
    cc = [work / "rootfs/host/bin/arm-linux-gcc", "-std=c11", "-Os", "-I", tmp,
          "-I", lvgl, "-DLV_CONF_SKIP=1", "-DLV_USE_QRCODE=1"]
    subprocess.run(cc + ["-c", lvgl / "src/libs/qrcode/qrcodegen.c", "-o", out / "generator.o"],
                   env=env, check=True)
    binary = out / "qr-decoder"
    subprocess.run(cc + ["-Wall", "-Wextra", "-Werror", repo / "tests/qr-decoder.c",
                         repo / "native/qr/decoder.c", out / "generator.o", out / "libquirc.a",
                         "-lm", "-o", binary], env=env, check=True)
    # All discovery, including the negative path, stays inside this temporary tree.
    (out / "fake-dev").mkdir()
    for index, (driver, subindex) in enumerate((
        ("qcom-venus", 0), ("uvcvideo", 1), ("uvcvideo", 0), ("qcom-camss", 0)
    )):
        node = out / "fake-class" / f"video{index}"
        (node / "device").mkdir(parents=True)
        (node / "device/driver").symlink_to("../../drivers/" + driver)
        (node / "index").write_text(f"{subindex}\n")
        (node / "name").write_text("msm_vfe0_video0\n")
        (node / "dev").write_text(f"81:{index}\n")
    result = subprocess.run([tools / "bin/qemu-arm", "-cpu", "cortex-a7", "-L",
                             work / "rootfs/staging", binary], env=env, cwd=tmp, check=True,
                            timeout=30, capture_output=True)
    if result.stdout != b"OPENFLIP_QR_DECODER_OK\n" or result.stderr:
        raise RuntimeError("Unexpected QR test output")
    print("OPENFLIP_QR_DECODER_OK")
