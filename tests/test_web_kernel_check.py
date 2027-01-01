"""Offline fixtures for the pinned WPE sandbox configuration audit."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


SCRIPT = Path(__file__).resolve().parents[1] / "scripts/web-kernel-check.py"


class WebKernelCheck(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        self.kernel = self.root / ".config"
        symbols = """ARM CPU_V7 ARM_THUMB AEABI VFP NEON MMU BINFMT_ELF MULTIUSER FUTEX
            NAMESPACES USER_NS UTS_NS PID_NS NET_NS IPC_NS SYSVIPC
            HAVE_ARCH_SECCOMP_FILTER SECCOMP SECCOMP_FILTER NET BPF
            BLOCK SYSFS PROC_FS SHMEM TMPFS DEVTMPFS TTY UNIX98_PTYS
            MEMFD_CREATE UNIX EVENTFD INET CGROUPS MEMCG"""
        self.good = ("# Linux/arm 6.18.71 Kernel Configuration\n"
                     "# CONFIG_OABI_COMPAT is not set\n# CONFIG_CPU_BIG_ENDIAN is not set\n"
                     + "".join(f"CONFIG_{key}=y\n" for key in symbols.split()))
        self.kernel.write_text(self.good)
        self.sdk = self.root / "sdk.config"
        packages = """arm cortex_a7 ARM_EABIHF ARM_CPU_HAS_NEON USE_MMU USE_WCHAR TOOLCHAIN_HAS_THREADS
            PACKAGE_BUBBLEWRAP PACKAGE_LIBCAP PACKAGE_LIBSECCOMP PACKAGE_XDG_DBUS_PROXY PACKAGE_LIBGLIB2"""
        self.sdk.write_text("# Buildroot 2026.11 Configuration\n"
                            + "".join(f"BR2_{key}=y\n" for key in packages.split()))
        self.wpe = self.root / "build"
        version = self.wpe / "DerivedSources/WebKit/wpe/WebKitVersion.h"
        version.parent.mkdir(parents=True)
        version.write_text("#define WEBKIT_MAJOR_VERSION (2)\n#define WEBKIT_MINOR_VERSION (54)\n"
                           "#define WEBKIT_MICRO_VERSION (6)\n")
        self.header = self.wpe / "cmakeconfig.h"
        self.header.write_text("#define ENABLE_BUBBLEWRAP_SANDBOX 1\n#define ENABLE_WPE_PLATFORM 1\n"
                               "#define ENABLE_2022_GLIB_API 1\n#define ENABLE_DEVELOPER_MODE 0\n")
        self.cache = self.wpe / "CMakeCache.txt"
        self.cache.write_text("PORT:STRING=WPE\nBWRAP_EXECUTABLE:FILEPATH=/usr/bin/bwrap\n"
                              "DBUS_PROXY_EXECUTABLE:FILEPATH=/usr/bin/xdg-dbus-proxy\n"
                              "CMAKE_INSTALL_PREFIX:PATH=/usr\n")

    def check(self, code, *args):
        result = subprocess.run([sys.executable, SCRIPT, self.root, *args],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, code, result.stdout + result.stderr)
        return result.stdout + result.stderr

    def test_resolved_profile(self):
        report = self.check(0, "--sdk", self.sdk, "--wpe", self.wpe)
        self.assertIn("OK kernel\nOK sdk\nOK wpe", report)
        self.assertNotIn("WARN", report)
        self.assertIn("OPENFLIP_WEB_CONFIG_OK", report)

    def test_kernel_only_and_alternative_ipc(self):
        self.kernel.write_text(self.good.replace("CONFIG_SYSVIPC=y", "CONFIG_POSIX_MQUEUE=y"))
        report = self.check(0)
        self.assertIn("SKIP sdk", report)
        self.assertIn("SKIP wpe", report)

    def test_missing_and_module_only_options(self):
        bad = self.good.replace("CONFIG_SYSVIPC=y", "").replace("CONFIG_USER_NS=y", "")
        for key in ("SECCOMP_FILTER", "NET_NS", "UNIX", "MEMFD_CREATE", "EVENTFD", "TMPFS", "UNIX98_PTYS"):
            bad = bad.replace(f"CONFIG_{key}=y", f"CONFIG_{key}=m")
        self.kernel.write_text(bad)
        report = self.check(1)
        for key in ("SYSVIPC", "USER_NS", "SECCOMP_FILTER", "NET_NS", "UNIX", "MEMFD_CREATE",
                    "EVENTFD", "TMPFS", "UNIX98_PTYS"):
            self.assertIn(f"CONFIG_{key}=y", report)
        self.assertIn("OPENFLIP_WEB_CONFIG_FAIL", report)

    def test_reject_fragment_duplicate_and_wrong_version(self):
        for bad in ("CONFIG_USER_NS=y\n", self.good + "CONFIG_USER_NS=n\n",
                    self.good.replace("6.18.71", "6.12.1")):
            with self.subTest(first_line=bad.splitlines()[0]):
                self.kernel.write_text(bad)
                self.check(2)

    def test_arm_abi_and_service_advisories(self):
        self.kernel.write_text(self.good.replace("# CONFIG_OABI_COMPAT is not set", "CONFIG_OABI_COMPAT=y"))
        self.assertIn("CONFIG_OABI_COMPAT", self.check(1))
        self.kernel.write_text(self.good.replace("CONFIG_MEMCG=y", "").replace("CONFIG_INET=y", ""))
        report = self.check(0)
        self.assertIn("WARN CONFIG_MEMCG", report)
        self.assertIn("WARN CONFIG_INET", report)

    def test_sdk_selection_and_host_helpers(self):
        self.sdk.write_text(self.sdk.read_text().replace("BR2_PACKAGE_LIBSECCOMP=y", ""))
        self.cache.write_text(self.cache.read_text().replace("/usr/bin/bwrap", "/host/bin/bwrap")
                              .replace("PREFIX:PATH=/usr", "PREFIX:PATH=/usr/local"))
        report = self.check(1, "--sdk", self.sdk, "--wpe", self.wpe)
        self.assertIn("OK kernel", report)
        for message in ("BR2_PACKAGE_LIBSECCOMP", "BWRAP_EXECUTABLE", "CMAKE_INSTALL_PREFIX"):
            self.assertIn(message, report)

    def test_reject_conflicting_sandbox_flags_and_missing_build(self):
        self.header.write_text(self.header.read_text() + "#define ENABLE_BUBBLEWRAP_SANDBOX 0\n")
        self.assertIn("ENABLE_BUBBLEWRAP_SANDBOX", self.check(1, "--wpe", self.wpe))
        self.header.unlink()
        self.check(2, "--wpe", self.wpe)


if __name__ == "__main__":
    unittest.main()
