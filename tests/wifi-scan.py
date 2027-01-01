"""Exercise the handset scanner with an in-process replacement for execve.

All access points are synthetic. The test binary cannot launch iw.
"""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r"""
#define _GNU_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static const char *mode;
static int fake_exec(const char *path, char *const args[], char *const env[])
{
    if (strcmp(path, "/usr/bin/iw") || strcmp(args[0], "iw") || strcmp(args[1], "dev") ||
        strcmp(args[2], "wlan0") || strcmp(args[3], "scan") || args[4] ||
        strcmp(env[0], "LC_ALL=C") || env[1]) _exit(90);
    assert(write(2, "suppressed", 10) == 10);
    if (!strcmp(mode, "execerror")) return -1;
    int in = open("fake-scan", O_RDONLY);
    assert(in >= 0);
    char block[4096];
    ssize_t n;
    while ((n = read(in, block, !strcmp(mode, "short") ? 1 : sizeof block)) > 0)
        if (write(1, block, n) != n) _exit(91);
    close(in);
    if (!strcmp(mode, "sleep")) sleep(10);
    if (!strcmp(mode, "closed")) { close(1); sleep(10); }
    _exit(!strcmp(mode, "failure") ? 2 : 0);
}
#define execve fake_exec
#include "wifi-scan.c"
int main(int argc, char **argv)
{
    assert(argc == 3);
    mode = argv[1];
    char names[12][33];
    memset(names, 0x55, sizeof names);
    int count = wifi_scan(names);
    assert(count == atoi(argv[2]));
    assert(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
    FILE *wanted = fopen("expected", "r");
    assert(wanted);
    for (int i = 0; i < 12; ++i) {
        char expected[34] = {0};
        if (i < count) {
            assert(fgets(expected, sizeof expected, wanted));
            expected[strcspn(expected, "\n")] = 0;
        }
        assert(!memcmp(names[i], expected, sizeof names[i]));
    }
    assert(fgetc(wanted) == EOF);
    fclose(wanted);
    return 0;
}
"""


def ap(name, signal="-40.00 dBm", auth="PSK", pair="CCMP", group="CCMP"):
    return (f"BSS fixture(on wlan0)\n\tcapability: ESS Privacy (0x0011)\n"
            f"\tsignal: {signal}\n\tSSID: {name}\n\tRSN:\t * Version: 1\n"
            f"\t\t * Group cipher: {group}\n\t\t * Pairwise ciphers: {pair}\n"
            f"\t\t * Authentication suites: {auth}\n")


class WifiScan(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory(prefix="wifi-scan-")
        cls.addClassCleanup(temp.cleanup)
        cls.tmp = Path(temp.name)
        source = cls.tmp / "fixture.c"
        source.write_text(HARNESS)
        cls.exe = cls.tmp / "scan"
        subprocess.run(["cc", "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror",
                        "-DWIFI_SCAN_TIMEOUT_MS=250", "-I", ROOT / "native",
                        source, "-o", cls.exe], check=True)

    def check(self, rows, expected, mode="ok"):
        (self.tmp / "fake-scan").write_bytes(rows.encode("utf-8"))
        (self.tmp / "expected").write_text("".join(name + "\n" for name in expected or []))
        count = -1 if expected is None else len(expected)
        result = subprocess.run([self.exe, mode, str(count)], cwd=self.tmp,
                                capture_output=True, timeout=2)
        self.assertEqual((result.returncode, result.stdout, result.stderr), (0, b"", b""))

    def test_dedup_and_signal(self):
        self.check(ap("One", "-84.00 dBm") + ap("Two", "-50.14 dBm") +
                   ap("Three", "-50.12 dBm") + ap("One", "-38.03 dBm") +
                   ap("Two", "-91.00 dBm"), ["One", "Three", "Two"], "short")

    def test_limit_and_late_replacement(self):
        rows = "".join(ap(f"Lab {i}", f"-{90-i}.00 dBm") for i in range(20))
        self.check(rows + ap("Lab 0", "-28 dBm"), ["Lab 0"] + [f"Lab {i}" for i in range(19, 8, -1)])

    def test_only_compatible_profiles(self):
        rows = ("BSS a\n\tSSID: Open\n\tcapability: ESS\n"
                "BSS b\n\tcapability: ESS Privacy\n\tSSID: Legacy\n\tWPA:\n"
                "\t * Authentication suites: PSK\n")
        for auth in ("SAE", "802.1X", "FT/PSK", "PSK/SHA-256", "OWE", ""):
            rows += ap("Unsupported", auth=auth)
        rows += ap("Other", pair="CCMP-256") + ap("Other", group="TKIP")
        rows += ap("Mixed", auth="PSK SAE", pair="CCMP GCMP")
        rows += ap("Enterprise", auth="802.1X") + "\tWPA:\n\t * Authentication suites: PSK\n"
        self.check(rows, ["Mixed"])

    def test_hidden_or_unsafe(self):
        rows = "".join(ap(name) for name in ("", " ", " edge", "edge ", r"a\x20b", "x" * 33,
                                             "tab\tx", "a\x1bb", "a\x7fb", "étude", "x" * 600))
        self.check(rows + ap("My Home-5G") + ap("Z" * 32), ["My Home-5G", "Z" * 32])

    def test_missing_capabilities(self):
        rows = ("BSS fixture\n\tSSID: Sparse\n\tsignal: 87/100\n"
                "BSS fixture\n\tSSID: Basic\n\tRSN:\n\t * Group cipher: CCMP\n")
        self.check(rows + ap("Known", "-82.00 dBm"), ["Known", "Sparse", "Basic"])
        self.check("", [])

    def test_errors_do_not_return_partial_data(self):
        for mode in ("execerror", "failure", "sleep", "closed"):
            with self.subTest(mode=mode):
                self.check(ap("Example"), None, mode)
        self.check(ap("Example") + "\0\n", None)
        self.check(ap("Example") + "unfinished", None)
        self.check(ap("Example") + "t" * (512 * 1024) + "\n", None)


if __name__ == "__main__":
    unittest.main()
