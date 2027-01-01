"""Check the pinned reference board against a Linux source tree, without booting it."""
from pathlib import Path
import hashlib
import re
import subprocess
import sys
import tempfile

kernel, source = map(Path, sys.argv[1:])
expected = "6da2ce8b52af63a43a7b9de2269c0a04ef7b2a6e4d9f406e26a0d4f2c6d1634d"
if hashlib.sha256(source.read_bytes()).hexdigest() != expected:
    sys.exit("Reference DTS changed. Review its provenance and mapping before proceeding.")

with tempfile.TemporaryDirectory() as tmp:
    blob = Path(tmp) / "reference.dtb"
    subprocess.run(["dtc", "-q", "-I", "dts", "-O", "dtb", "-o", blob, source], check=True)

    def prop(node, name, kind="s"):
        return subprocess.check_output(["fdtget", "-t", kind, blob, node, name], text=True).strip()

    if prop("/", "compatible").split()[0] != "nokia,beatles":
        sys.exit("Unexpected board")
    print(prop("/", "model"), prop("/", "compatible"))
    for node in ("hall-lid-closed", "hall-lid-open"):
        path = "/gpio-keys/" + node
        print(node, "GPIO", prop(path, "gpios", "u").split()[1],
              "input code", prop(path, "linux,code", "u"))
    print("Keypad entries:", len(prop("/keypad", "linux,keymap", "u").split()))

# Deliberately distinguish compatible strings from full driver or board support.
matches = {
    "qcom,msm8909-smp": "arch/arm/mach-qcom/platsmp.c",
    "qcom,gcc-msm8909": "drivers/clk/qcom/gcc-msm8909.c",
    "qcom,msm8909-tlmm": "drivers/pinctrl/qcom/pinctrl-msm8909.c",
    "qcom,rpm-pm8909-regulators": "drivers/regulator/qcom_smd-regulator.c",
    "qcom,rpm-msm8909": "drivers/soc/qcom/smd-rpm.c",
    "qcom,msm8909-bimc": "drivers/interconnect/qcom/msm8909.c",
    "qcom,msm8909-mss-pil": "drivers/remoteproc/qcom_q6v5_mss.c",
    "qcom,pm8916-lbc": "drivers/power/supply/pm8916_lbc.c",
    "qcom,pm8916-pwm": "drivers/leds/rgb/leds-qcom-lpg.c",
    "qcom,usb-hs-phy": "drivers/phy/qualcomm/phy-qcom-usb-hs.c",
    "panel-mipi-dbi-spi": "drivers/gpu/drm/tiny/panel-mipi-dbi.c",
    "gpio-matrix-keypad": "drivers/input/keyboard/matrix_keypad.c",
}
tree = source.read_text()
print("\nSource checks only. A matching string does not prove the driver probes.")
for binding, filename in matches.items():
    driver = kernel / filename
    literal = f'"{binding}"'
    if literal not in tree:
        sys.exit(f"Missing binding in reference: {binding}")
    found = driver.is_file() and literal in driver.read_text()
    print(f"{'match' if found else 'review':7} {binding:30} {filename}")

boards = kernel / "arch/arm/boot/dts/qcom/Makefile"
catalog = kernel / "drivers/gpu/drm/msm/adreno/a3xx_catalog.c"
print("2720 DTB in upstream build:", "msm8905-nokia-beatles.dtb" in boards.read_text())
print("Adreno 304.0 ID in A3xx catalog:", bool(re.search(r"0x03000400\b", catalog.read_text())))
print("This check produces no flashable files.")
