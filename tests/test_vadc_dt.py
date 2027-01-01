"""Offline tests for the PM8909 diagnostic DTB, using dtc/fdtput/fdtget."""
from hashlib import sha256
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

spec = spec_from_file_location("vadc", Path(__file__).resolve().parents[1] / "scripts/vadc-dt.py")
vadc = module_from_spec(spec)
spec.loader.exec_module(vadc)

DTS = b"""/dts-v1/;
/memreserve/ 0x87a00000 0x1000;
/ {
    compatible = "nokia,beatles";
    battery { voltage-max-design-microvolt = <4400000>; };
    soc@0 {
        spmi@200f000 {
            pmic@0 {
                compatible = "qcom,pm8909", "qcom,spmi-pmic";
                reg = <0 0>;
                #address-cells = <1>;
                #size-cells = <0>;
                charger@1000 {
                    reg = <0x1000>;
                    qcom,fast-charge-safe-voltage = <4375000>;
                };
                vm-bms@4000 { compatible = "qcom,pm8916-bms-vm"; reg = <0x4000>; };
            };
        };
    };
};
"""


class VadcTree(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.source = self.root / "two-core.dtb"
        self.target = self.root / "candidate.dtb"
        self.config = self.root / ".config"
        self.config.write_text('# Linux/arm 6.18.71 Kernel Configuration\n'
                               'CONFIG_LOCALVERSION="-openflip"\n' +
                               ''.join(f'CONFIG_{key}=y\n' for key in vadc.REQUIRED))
        subprocess.run(["dtc", "-qq", "-I", "dts", "-O", "dtb", "-o", self.source],
                       input=DTS, check=True)
        self.original = self.source.read_bytes()
        pin = patch.object(vadc, "BASE_SHA256", sha256(self.original).hexdigest())
        pin.start()
        self.addCleanup(pin.stop)

    def build(self):
        return vadc.build(self.config, self.source, self.target)

    def test_adds_only_selected_polling_channels(self):
        digest = self.build()
        self.assertEqual(self.source.read_bytes(), self.original)
        self.assertEqual(digest, sha256(self.target.read_bytes()).hexdigest())
        self.assertEqual(set(vadc.listing(self.target, "-l", vadc.ADC)),
                         {"channel@6", "channel@9", "channel@a", "channel@e", "channel@f"})
        self.assertNotIn("interrupts", vadc.listing(self.target, "-p", vadc.ADC))
        for channel in (6, 9, 10, 14, 15):
            vadc.check_value(self.target, vadc.ADC + f"/channel@{channel:x}", "reg", (channel,))
        vadc.check_value(self.target, vadc.ADC + "/channel@6", "qcom,pre-scaling", (1, 3))
        vadc.check_value(self.target, vadc.PMIC + "/charger@1000",
                         "qcom,fast-charge-safe-voltage", (4375000,))
        vadc.check_value(self.target, "/battery", "voltage-max-design-microvolt", (4400000,))
        self.assertEqual(digest, vadc.build(self.config, self.source, self.root / "second.dtb"))

    def test_optional_reference_capture(self):
        self.build()
        self.assertNotIn("io-channels", vadc.listing(self.target, "-p", vadc.BMS))
        other = self.root / "capture.dtb"
        vadc.build(self.config, self.source, other, capture=True)
        vadc.check_value(other, vadc.ADC, "phandle", (0x3100,))
        vadc.check_value(other, vadc.BMS, "io-channels", (0x3100, 9, 0x3100, 6, 0x3100, 10))
        subprocess.run(["fdtput", "-t", "u", other, vadc.BMS, "io-channels",
                        "12544", "6", "12544", "9", "12544", "10"], check=True)
        with self.assertRaisesRegex(ValueError, "io-channels"):
            vadc.verify(self.source, other, self.root, capture=True)

    def test_wrong_digest(self):
        self.source.write_bytes(self.original + b"\0")
        with self.assertRaisesRegex(ValueError, "pinned"):
            self.build()
        self.assertFalse(self.target.exists())

    def test_wrong_pmic_even_if_pinned(self):
        subprocess.run(["fdtput", "-t", "s", self.source, vadc.PMIC, "compatible",
                        "qcom,pm8916", "qcom,spmi-pmic"], check=True)
        with patch.object(vadc, "BASE_SHA256", sha256(self.source.read_bytes()).hexdigest()):
            with self.assertRaisesRegex(ValueError, "compatible"):
                self.build()
        self.assertFalse(self.target.exists())

    def test_wrong_kernel_or_missing_builtins(self):
        original = self.config.read_text()
        for token in ("6.18.71", "CONFIG_QCOM_SPMI_VADC=y", "CONFIG_IIO=y", "CONFIG_SYSFS=y"):
            with self.subTest(token=token), self.assertRaises(ValueError):
                self.config.write_text(original.replace(token, "unavailable"))
                self.build()
        self.assertFalse(self.target.exists())

    def test_never_replaces_an_existing_tree(self):
        self.target.write_bytes(b"keep me")
        with self.assertRaises(FileExistsError):
            self.build()
        self.assertEqual(self.target.read_bytes(), b"keep me")

    def test_rejects_extra_channel_and_irq(self):
        self.build()
        subprocess.run(["fdtput", "-c", self.target, vadc.ADC + "/channel@c"], check=True)
        with self.assertRaisesRegex(ValueError, "VADC contents"):
            vadc.verify(self.source, self.target, self.root)
        subprocess.run(["fdtput", "-r", self.target, vadc.ADC + "/channel@c"], check=True)
        subprocess.run(["fdtput", "-t", "u", self.target, vadc.ADC, "interrupts", "1"], check=True)
        with self.assertRaisesRegex(ValueError, "VADC contents"):
            vadc.verify(self.source, self.target, self.root)

    def test_rejects_changed_charger(self):
        self.build()
        subprocess.run(["fdtput", "-d", self.target, vadc.PMIC + "/charger@1000",
                        "qcom,fast-charge-safe-voltage"], check=True)
        with self.assertRaisesRegex(ValueError, "outside"):
            vadc.verify(self.source, self.target, self.root)


if __name__ == "__main__":
    unittest.main()
