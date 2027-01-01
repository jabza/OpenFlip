"""Compare pinned shared ARM32 fixtures on native Node and OpenFlip's ARMv7 JSC."""
from hashlib import sha256
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory

if len(sys.argv) != 4:
    sys.exit("Usage: compare-arm32.py WORK BUILD ARM32_TEST_DIR")
work, build, reference = (Path(p).resolve() for p in sys.argv[1:])
arm = ["qemu-arm", "-cpu", "cortex-a7", "-L", work / "rootfs/staging",
       "-E", f"LD_LIBRARY_PATH={build}/lib:/usr/lib:/lib", build / "bin/jsc"]


def run(command):
    result = subprocess.run(command, timeout=240, stdout=subprocess.PIPE, check=True, text=True)
    return result.stdout.splitlines()


def compare(case, expected, actual):
    if expected == actual:
        print(f"PASS  {case}")
        return
    for line, (x, y) in enumerate(zip(expected, actual), 1):
        if x != y:
            raise SystemExit(f"{case} differs at line {line}: {x[:100]!r} vs {y[:100]!r}")
    raise SystemExit(f"{case} produced {len(actual)} lines, expected {len(expected)}")


def fixture(name, digest):
    original = reference / name
    if original.is_symlink() or not original.is_file():
        raise SystemExit(f"Missing shared ARM32 fixture {name}")
    content = original.read_bytes()
    if sha256(content).hexdigest() != digest:
        raise SystemExit(f"Unexpected pinned ARM32 fixture {name}")
    path = Path(folder) / name
    path.write_bytes(content)
    return path


# JSC's 32-bit stat can fail on a Windows mount. Use the Linux work volume.
with TemporaryDirectory(dir=work) as folder:
    regex = fixture("regexp-random.js", "738f107f973c9205f4d7c87b20440eaf8b82d2c161e7c2f53a00f65c4fddb3fc")
    wasm = fixture("wasm-random.js", "a57b4b5b390382e995ea9d84d1bab7d65d4e4074a62504bdbb744e4f8a6d6ef4")
    cases = ["105", "1500"]
    expected = run(["node", regex, *cases])
    if len(expected) != 1501 or not expected[-1].startswith("made 1500 of 1500, "):
        raise SystemExit("Use a current Node with regular expression modifier support")
    for mode in ("true", "false"):
        compare(f"1500 regular expressions, seed 105, JIT={mode}", expected,
                run([*arm, f"--useRegExpJIT={mode}", regex, "--", *cases]))
    cases = ["1", "300"]
    expected = run(["node", wasm, *cases])
    if len(expected) != 300 or any(not re.fullmatch(rf"{i} [0-9a-f]+ [0-9]+", line)
                                   for i, line in enumerate(expected, 1)):
        raise SystemExit("Node could not run all 300 WebAssembly programs")
    compare("300 generated WebAssembly programs", expected,
            run([*arm, "--useConcurrentJIT=false", wasm, "--", *cases]))
    print("OPENFLIP_ARM32_COMPARE_OK")
