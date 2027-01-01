#!/usr/bin/env python3
"""Add exactly two verified GPIO properties to a pinned Nokia DTB copy."""
from hashlib import sha256
from pathlib import Path
import subprocess
import sys
import tempfile

BOARD = Path(__file__).resolve().parents[1] / "board/nokia-beatles"
INPUTS = ("qcom-msm8905-nokia-beatles.dtb", "nokia,beatles-gc9305-panel.bin",
          "nokia,beatles-gc9305-ext-panel.bin")
TLMM = "/soc@0/pinctrl@1000000"
PANEL = "/soc@0/spi@78b9000/display@0"
PROPERTIES = {"nokia,cover-select-gpios": "39 13 0", "nokia,cover-reset-gpios": "39 23 1"}


def require(dtb, node, key, value, fmt="u"):
    actual = subprocess.check_output(["fdtget", "-t", fmt, dtb, node, key], text=True).strip()
    if actual != value:
        raise SystemExit(f"Unexpected {node} {key}")


def canonical(dtb):
    return subprocess.check_output(["dtc", "-qq", "-s", "-I", "dtb", "-O", "dts", dtb],
                                   text=True).splitlines()


def apply(source, output):
    pins = {name: digest for digest, name in
            (line.split() for line in (BOARD / "inputs.sha256").read_text().splitlines())}
    for name in INPUTS:
        if sha256((source / name).read_bytes()).hexdigest() != pins[name]:
            raise SystemExit(f"Wrong board input: {name}")
    base = source / INPUTS[0]
    require(base, TLMM, "compatible", "qcom,msm8909-tlmm", "s")
    require(base, TLMM, "phandle", "39")
    require(base, TLMM + "/cover-panel-gpios-default-state", "pins", "gpio21 gpio23 gpio13", "s")
    require(base, PANEL, "dc-gpios", "39 110 0")
    require(base, PANEL, "reset-gpios", "39 25 0")
    require(base, PANEL, "spi-max-frequency", "25000000")
    for name, pin, code in (("closed", 92, 0), ("open", 36, 10)):
        node = "/gpio-keys/hall-lid-" + name
        require(base, node, "gpios", f"39 {pin} 1")
        require(base, node, "linux,input-type", "5")
        require(base, node, "linux,code", str(code))
    with tempfile.TemporaryDirectory(dir=output.parent) as scratch:
        overlay = Path(scratch) / "cover.dtbo"
        merged = Path(scratch) / "merged.dtb"
        # dtc cannot resolve literal phandles until the pinned DTB is merged.
        subprocess.run(["dtc", "-Wno-gpios_property", "-I", "dts", "-O", "dtb", "-o", overlay,
                        BOARD / "cover-driver/ta-1168.dtso"], check=True)
        subprocess.run(["fdtoverlay", "-i", base, "-o", merged, overlay], check=True)
        for key, value in PROPERTIES.items():
            require(merged, PANEL, key, value)
        before, after = canonical(base), canonical(merged)
        stripped = [line for line in after if line.strip().split(" = ", 1)[0] not in PROPERTIES]
        if stripped != before or len(after) != len(before) + 2:
            raise SystemExit("Unexpected device tree changes")
        with output.open("xb") as stream:
            stream.write(merged.read_bytes())
    print("OPENFLIP_COVER_DT_OK")


if __name__ == "__main__":
    apply(*(Path(arg) for arg in sys.argv[1:]))
