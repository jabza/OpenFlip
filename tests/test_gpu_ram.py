"""Offline ARM fixtures for the separate FD304 preflight and staging step."""
from hashlib import sha256
from importlib.util import module_from_spec, spec_from_file_location
import os
from pathlib import Path
import runpy
import tempfile
import unittest
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
spec = spec_from_file_location("gpu", HERE.parent / "scripts/gpu-ram.py")
gpu = module_from_spec(spec)
spec.loader.exec_module(gpu)
image = runpy.run_path(str(HERE / "test_web_runtime_audit.py"))["image"]


@unittest.skipUnless(os.name == "posix", "Linux permissions and symlinks required")
class GpuRam(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        self.sdk, self.ram = self.root / "sdk", self.root / "ram"
        self.fw, self.pins = self.root / "fw", self.root / "SHA256SUMS"
        self.fw.mkdir()
        hashes = []
        for i, name in enumerate(gpu.FIRMWARE):
            data = bytes([i + 1]) * 16
            (self.fw / name).write_bytes(data)
            hashes.append(sha256(data).hexdigest() + "  " + name)
        self.pins.write_text("\n".join(hashes) + "\n")
        for lib in (self.sdk / "target/usr/lib", self.ram / "usr/lib"):
            lib.mkdir(parents=True)
            for name in gpu.GRAPHICS | {gpu.GALLIUM}:
                (lib / name).write_bytes(image(soname=name) +
                                         (b"FD304\0" if name == gpu.GALLIUM else b""))
        self.backend = self.sdk / "target" / gpu.BACKEND
        self.backend.parent.mkdir()
        self.backend.write_bytes(image(gpu.GALLIUM, soname="dri_gbm.so"))
        (self.ram / "lib/firmware").mkdir(parents=True)
        (self.ram / "usr/bin").mkdir()
        (self.ram / "etc").mkdir()
        self.env = self.ram / "etc/openflip-web.env"
        self.env.write_text("OPENFLIP_OFFLINE_TRIAL=1\n")
        loader = gpu.audit["LOADER"]
        (self.ram / "usr" / loader.lstrip("/")).write_bytes(image())
        (self.ram / loader.lstrip("/")).symlink_to("../usr" + loader)
        engine = gpu.audit["ENGINE"]
        (self.ram / "usr/lib" / engine).write_bytes(image(soname=engine))
        self.probes = {
            gpu.PROBE: image(*sorted(gpu.GRAPHICS), interpreter=loader),
            gpu.SMOKE: image(engine, interpreter=loader) + b"OPENFLIP_WPE_DMABUF_OK\0",
        }

    def stage(self):
        gpu.stage(self.ram, gpu.graphics(self.sdk), gpu.firmware(self.fw, self.pins), self.probes)

    def snapshot(self):
        return {str(p.relative_to(self.ram)): p.read_bytes() for p in self.ram.rglob("*") if p.is_file()}

    def reject(self, message):
        before = self.snapshot()
        with self.assertRaisesRegex((ValueError, OSError), message):
            self.stage()
        self.assertEqual(self.snapshot(), before)

    def test_limited_install_leaves_software_default(self):
        before = self.snapshot()
        self.stage()
        after = self.snapshot()
        self.assertTrue(before.items() <= after.items())
        self.assertEqual(after.keys() - before.keys(),
                         {gpu.BACKEND, "usr/bin/" + gpu.PROBE, "usr/bin/" + gpu.SMOKE,
                          "lib/firmware/qcom/a300_pm4.fw", "lib/firmware/qcom/a300_pfp.fw"})
        self.assertEqual(after[gpu.BACKEND], self.backend.read_bytes())
        self.reject("occupied destination")

    def test_mismatched_sdk_or_unpatched_mesa(self):
        (self.ram / "usr/lib/libgbm.so.1").write_bytes(b"other")
        self.reject("mismatched staged")
        (self.sdk / "target/usr/lib" / gpu.GALLIUM).write_bytes(image(soname=gpu.GALLIUM))
        self.reject("lacks FD304")

    def test_bad_module_and_missing_dependency(self):
        self.backend.write_bytes(image(gpu.GALLIUM, machine=62, soname="dri_gbm.so"))
        self.reject("ARM EABI5")
        self.backend.write_bytes(image(gpu.GALLIUM, "libmissing.so", soname="dri_gbm.so"))
        self.reject("libmissing.so")

    def test_missing_pin_wrong_hash_or_unexpected_destination(self):
        with self.assertRaisesRegex(ValueError, "independently pinned"):
            gpu.firmware(self.fw, None)
        (self.ram / "lib/firmware/qcom").symlink_to(self.root)
        self.reject("unsafe")
        (self.fw / gpu.FIRMWARE[0]).write_bytes(b"x" * 16)
        self.reject("hash mismatch")

    def test_radio_and_preenabled_gpu_rejected(self):
        (self.ram / "usr/lib/openflip-wifi").mkdir()
        self.reject("Wi-Fi")
        self.env.write_text("OPENFLIP_OFFLINE_TRIAL=1\nOPENFLIP_WEB_RENDER_NODE=/dev/dri/renderD128\n")
        self.reject("offline software default")

    def test_kernel_requires_standalone_driver_and_linked_catalogue(self):
        kernel = self.root / "kernel"
        (kernel / "arch/arm/boot").mkdir(parents=True)
        catalog = kernel / "drivers/gpu/drm/msm/adreno/a3xx_catalog.o"
        catalog.parent.mkdir(parents=True)
        catalog.write_bytes(b"\x00\x04\x00\x03a300_pm4.fw\0a300_pfp.fw\0")
        (kernel / "arch/arm/boot/zImage").write_bytes(b"fixture")
        (kernel / "arch/arm/boot/Image").write_bytes(catalog.read_bytes() + b"msm.separate_gpu_kms=1")
        config = (gpu.BOARD / "fd304.fragment").read_text()
        config += "\nCONFIG_FW_LOADER=y\nCONFIG_THERMAL_OF=y\nCONFIG_QCOM_TSENS=y\n"
        (kernel / ".config").write_text(config)
        gpu.check_kernel(kernel)
        (kernel / ".config").write_text(config.replace("CONFIG_CMDLINE_EXTEND=y", ""))
        with self.assertRaisesRegex(ValueError, "CMDLINE_EXTEND"):
            gpu.check_kernel(kernel)
        (kernel / ".config").write_text(config)
        catalog.write_bytes(b"a300_pm4.fw\0a300_pfp.fw\0")
        with self.assertRaisesRegex(ValueError, "catalogue"):
            gpu.check_kernel(kernel)

    def test_board_thermal_and_iommu_checks(self):
        nodes = {
            ("", "compatible"): "nokia,beatles",
            ("gpu@1c00000", "compatible"): "qcom,adreno-304.0 qcom,adreno",
            ("iommu-ctx@1000", "compatible"): "qcom,msm-iommu-v1-ns",
            ("iommu-ctx@2000", "compatible"): "qcom,msm-iommu-v1-ns",
            ("iommu@1f08000", "phandle"): "140",
            ("gpu@1c00000", "iommus"): "140 1 140 2",
            ("gpu@1c00000", "phandle"): "99",
            ("trips", None): "limit stop", ("limit", "type"): "passive",
            ("limit", "phandle"): "10", ("stop", "type"): "critical",
            ("gpu-thermal", None): "trips cooling-maps", ("cooling-maps", None): "map0",
            ("map0", "trip"): "10", ("map0", "cooling-device"): "99 0 1",
        }

        def fake(cmd, **kwargs):
            node, prop = (cmd[-1], None) if "-l" in cmd else cmd[-2:]
            return nodes.get((node.rsplit("/", 1)[-1], prop), "" if prop == "status" else "1")

        with patch.object(gpu.subprocess, "check_output", side_effect=fake):
            gpu.check_tree("fixture.dtb")
            nodes["stop", "type"] = "hot"
            with self.assertRaisesRegex(ValueError, "critical trip"):
                gpu.check_tree("fixture.dtb")
            nodes["gpu@1c00000", "iommus"] = "140 1"
            with self.assertRaisesRegex(ValueError, "IOMMU contexts"):
                gpu.check_tree("fixture.dtb")


if __name__ == "__main__":
    unittest.main()
