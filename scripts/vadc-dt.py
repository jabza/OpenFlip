#!/usr/bin/env python3
"""Build a separate, offline TA-1168 VADC diagnostic DTB. No image or device I/O."""
import argparse
from hashlib import sha256
from pathlib import Path
import subprocess
import tempfile

# Two-core 6.18.71 cover-driver tree, identical to the boot-ram.py input.
# This diagnostic output must never replace the ordinary profile's pin.
BASE_SHA256 = "35344fc2059ad86f8ff79e1634f1e6ba547c7b5bac6dbc98c4095c1fc5339bc8"
PMIC = "/soc@0/spmi@200f000/pmic@0"
ADC = PMIC + "/adc@3100"
BMS = PMIC + "/vm-bms@4000"
# Unused in the pinned input. The driver checks the provider and channel order.
ADC_HANDLE = 0x3100
CAPTURE = (ADC_HANDLE, 9, ADC_HANDLE, 6, ADC_HANDLE, 10)
REQUIRED = ("OF", "SYSFS", "SPMI", "SPMI_MSM_PMIC_ARB", "REGMAP_SPMI",
            "MFD_SPMI_PMIC", "IIO", "QCOM_VADC_COMMON", "QCOM_SPMI_VADC")

# Linux 6.18.71 qcom-spmi-vadc.c needs both absolute and ratiometric
# reference pairs even for raw VBAT_SNS. No IRQ selects polling. VBAT_SNS
# has no processed sysfs attribute. A 1:3 divider does not scale _raw.
NODES = {
    ADC: {"compatible": "qcom,spmi-vadc", "reg": (0x3100,),
          "#address-cells": (1,), "#size-cells": (0,), "#io-channel-cells": (1,)},
    ADC + "/channel@6": {"reg": (6,), "qcom,pre-scaling": (1, 3)},
    ADC + "/channel@9": {"reg": (9,)},    # REF_625MV
    ADC + "/channel@a": {"reg": (10,)},   # REF_1250MV
    ADC + "/channel@e": {"reg": (14,)},   # GND_REF
    ADC + "/channel@f": {"reg": (15,)},   # VDD_VADC
}


def check_config(config):
    lines = config.read_text().splitlines()
    if ("# Linux/arm 6.18.71 Kernel Configuration" not in lines or
            'CONFIG_LOCALVERSION="-openflip"' not in lines):
        raise ValueError("Expected the generated Linux/arm 6.18.71-openflip configuration")
    for key in REQUIRED:
        if f"CONFIG_{key}=y" not in lines:
            raise ValueError(f"Missing built-in CONFIG_{key}")


def listing(tree, option, node):
    return subprocess.check_output(["fdtget", option, tree, node], text=True).splitlines()


def check_value(tree, node, key, value):
    fmt, expected = ("s", value) if isinstance(value, str) else ("u", " ".join(map(str, value)))
    actual = subprocess.check_output(["fdtget", "-t", fmt, tree, node, key], text=True)
    if actual != expected + "\n":
        raise ValueError(f"Unexpected {node} {key}")


def canonical(tree):
    # Re-encode without sorting to compare node order, properties and the
    # memory reservation map independently of FDT string table offsets.
    return subprocess.check_output(["dtc", "-qq", "-I", "dtb", "-O", "dtb", tree])


def verify(base, tree, scratch, capture=False):
    for node, properties in NODES.items():
        if capture and node == ADC:
            properties = dict(properties, phandle=(ADC_HANDLE,))
        children = {name.rsplit("/", 1)[1] for name in NODES if name.rsplit("/", 1)[0] == node}
        if set(listing(tree, "-l", node)) != children or set(listing(tree, "-p", node)) != set(properties):
            raise ValueError(f"Unexpected VADC contents at {node}")
        for key, value in properties.items():
            check_value(tree, node, key, value)
    stripped = scratch / "without-adc.dtb"
    stripped.write_bytes(tree.read_bytes())
    if capture:
        check_value(tree, BMS, "io-channels", CAPTURE)
        subprocess.run(["fdtput", "-d", stripped, BMS, "io-channels"], check=True)
    subprocess.run(["fdtput", "-r", stripped, ADC], check=True)
    if canonical(stripped) != canonical(base):
        raise ValueError("A node outside the diagnostic ADC changed")


def build(config, source, output, capture=False):
    check_config(config)
    data = source.read_bytes()
    if sha256(data).hexdigest() != BASE_SHA256:
        raise ValueError("Expected the pinned TA-1168 two-core cover DTB")
    with tempfile.TemporaryDirectory(dir=output.parent) as directory:
        scratch = Path(directory)
        base, tree = scratch / "base.dtb", scratch / "vadc.dtb"
        base.write_bytes(data)
        check_value(base, PMIC, "compatible", "qcom,pm8909 qcom,spmi-pmic")
        check_value(base, PMIC, "reg", (0, 0))
        check_value(base, PMIC, "#address-cells", (1,))
        check_value(base, PMIC, "#size-cells", (0,))
        tree.write_bytes(data)
        for node, properties in NODES.items():
            subprocess.run(["fdtput", "-c", tree, node], check=True)
            for key, value in properties.items():
                fmt, args = ("s", [value]) if isinstance(value, str) else ("u", map(str, value))
                subprocess.run(["fdtput", "-t", fmt, tree, node, key, *args], check=True)
        if capture:
            check_value(base, BMS, "compatible", "qcom,pm8916-bms-vm")
            check_value(base, BMS, "reg", (0x4000,))
            if "io-channels" in listing(base, "-p", BMS):
                raise ValueError("Unexpected existing BMS channels")
            subprocess.run(["fdtput", "-t", "u", tree, ADC, "phandle", str(ADC_HANDLE)], check=True)
            subprocess.run(["fdtput", "-t", "u", tree, BMS, "io-channels", *map(str, CAPTURE)], check=True)
        verify(base, tree, scratch, capture)
        result = tree.read_bytes()
        with output.open("xb") as stream:
            stream.write(result)
    return sha256(result).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--config", type=Path, required=True, help="Generated cover kernel .config")
    parser.add_argument("--capture", action="store_true", help="Connect the diagnostic BMS reader to VADC")
    parser.add_argument("source", type=Path, help="Unmodified two-core cover DTB")
    parser.add_argument("output", type=Path, help="New diagnostic DTB path")
    args = parser.parse_args()
    try:
        print("OPENFLIP_VADC_DT_OK", build(args.config, args.source, args.output, args.capture))
    except (ValueError, OSError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"VADC DT build failed. {exc}\n")


if __name__ == "__main__":
    main()
