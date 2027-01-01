"""Run OpenFlip's offline ARM fixtures in a private temporary directory over ADB."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import secrets
import shutil
from statistics import median
import subprocess

repo = Path(__file__).resolve().parents[1]
kit = repo / "out/nokia-beatles/stock-test"
adb_default = repo / "out/android-sdk/platform-tools/adb.exe"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--adb")
parser.add_argument("--print-jsc-profile", action="store_true",
                    help="Validate and print the staged ARM32 profile locally, then exit.")
parser.add_argument("--jsc", action="store_true", help="Also run the stripped ARM JavaScriptCore kit.")
parser.add_argument("--benchmark", action="store_true", help="Compare four ARM JavaScriptCore configurations.")
parser.add_argument("--wasmops", type=Path, nargs="?", const=kit / "wasmops.js",
                    help="Run the pinned ARM32 numeric WebAssembly fixture.")
parser.add_argument("--arm32-bench", "--ox62-bench", type=Path, nargs="?", const=kit / "bench.js",
                    help="Compare the pinned ARM32 bench.js workloads.")
args = parser.parse_args()
args.jsc = args.jsc or args.benchmark or args.wasmops is not None or args.arm32_bench is not None


def kit_profile():
    # Never execute the staged env as shell code. Accept exactly one of each
    # assignment used by the msm8905 profile and check the matching source pin.
    staged = kit / "arm32-revision"
    profile_file = kit / "msm8905.env"
    if any(path.is_symlink() or not path.is_file() for path in (staged, profile_file)):
        raise SystemExit("Missing ARM32 profile. Rebuild the stock JSC kit.")
    pin = (repo / "webkit/revision").read_text(encoding="ascii")
    if not re.fullmatch(r"[0-9a-f]{40}\n", pin) or staged.read_text(encoding="ascii") != pin:
        raise SystemExit("Outdated ARM32 source revision. Rebuild the stock JSC kit.")
    lines = profile_file.read_text(encoding="utf-8").splitlines()
    settings = [s for s in lines if s and not s.startswith("#")]
    if sorted(settings) != ["JSC_largeHeapSize=8388608", "JSC_useRegExpJIT=true"]:
        raise SystemExit("Unexpected msm8905 profile entries.")
    return pin.strip(), settings


revision, options = kit_profile() if args.jsc or args.print_jsc_profile else (None, [])
profile = " ".join(options)
if args.print_jsc_profile:
    print(profile)
    raise SystemExit(0)

for source, name, digest in (
    (args.wasmops, "wasmops.js", "edaa854008719fd2160fe7d4a650bd4ae9ca665acb23adcde08c33bb3e8843de"),
    (args.arm32_bench, "bench.js", "4f52a0683e4228b6c74e1a5832438f071d03f17f99f7e4ed7a616535bc8e31f9"),
):
    if source:
        target = kit / name
        if target.is_symlink() or source.is_symlink() or not source.is_file():
            raise SystemExit(f"Missing or unsafe ARM32 fixture {name}. Rebuild the stock JSC kit.")
        data = source.read_bytes()
        if hashlib.sha256(data).hexdigest() != digest:
            raise SystemExit(f"Unexpected pinned ARM32 fixture {name}.")
        if source.resolve() != target.resolve():
            target.write_bytes(data)

if args.adb is None:
    args.adb = str(adb_default) if adb_default.exists() else shutil.which("adb")
if not args.adb:
    parser.error("Specify --adb with the path to Android platform-tools adb.")

# Transport IDs expire on reconnection. Never fall back to another connected phone.
def adb(*command, timeout=20):
    result = subprocess.run([args.adb, *command], timeout=timeout, capture_output=True)
    if result.returncode:
        raise SystemExit("ADB operation failed. Check the cable and device state.")
    return result.stdout.decode("utf-8", "replace").replace("\r", "").strip()


devices = [line for line in adb("devices", "-l").splitlines()
           if re.match(r"^\S+\s+device\s+.*\busb:", line)]
if not devices:  # Windows ADB may omit the usb: path.
    devices = [line for line in adb("devices", "-l").splitlines() if re.match(r"^\S+\s+device\s", line)]
if len(devices) != 1 or not re.search(r"\btransport_id:(\d+)\b", devices[0]):
    raise SystemExit("Connect exactly one authorised Nokia via USB.")
transport = re.search(r"\btransport_id:(\d+)\b", devices[0])[1]
selector = ("-t", transport)
if adb(*selector, "get-serialno") != adb("-d", "get-serialno"):
    raise SystemExit("Expected a single USB phone.")


def shell(command, timeout=20):
    return adb(*selector, "shell", command, timeout=timeout)


identity = shell("getprop ro.product.device; getprop ro.fih.ver_info; "
                 "getprop ro.build.version.incremental; cat /sys/devices/soc0/soc_id")
if identity.splitlines() != ["Nokia 2720 Flip", "TA-1168", "22.01.17.02", "331"]:
    raise SystemExit("Expected the tested TA-1168, firmware 22.01.17.02. Wait for KaiOS to finish booting.")
files = ["measure", "lvgl"]
if args.jsc:
    files += ["jsc", "engine.js", "ld-linux-armhf.so.3", "libJavaScriptCore.so.1",
              "libc.so.6", "libm.so.6", "libgcc_s.so.1", "libatomic.so.1", "libstdc++.so.6",
              "libicuuc.so.78", "libicui18n.so.78", "libicudata.so.78"]
if args.benchmark:
    files.append("handset.js")
if args.wasmops:
    files.append("wasmops.js")
if args.arm32_bench:
    files.append("bench.js")
for name in [*files, "expected.txt"]:
    if not (kit / name).is_file():
        raise SystemExit("Missing " + name + ". Build the stock test kit first.")
for fixture in ("engine.js", "handset.js"):
    if fixture in files and (kit / fixture).read_bytes() != (repo / "tests/web" / fixture).read_bytes():
        raise SystemExit("Outdated engine fixture. Rebuild the stock test kit.")
expected = (kit / "expected.txt").read_text().splitlines()
if not expected or expected[-1] != "OPENFLIP_LVGL_OK":
    raise SystemExit("Incomplete QEMU reference.")

def compare_profiles(folder):
    # Balanced order. Each profile occupies each position once and runs in a new process.
    profiles = {"default": "", "heap8": "JSC_largeHeapSize=8388608",
                "heap6": "JSC_largeHeapSize=6291456", "heap4": "JSC_largeHeapSize=4194304"}
    samples = {name: [] for name in profiles}
    for order in ("0132", "1203", "2310", "3021"):
        for n in order:
            name = list(profiles)[int(n)]
            output = shell(f"cd {folder} && {profiles[name]} ./measure list 2>&1", timeout=80)
            result = re.fullmatch(r"OPENFLIP_LIST_RESULT 993519680\nOPENFLIP_MEASURE list elapsed_ms=(\d+) peak_rss_kib=(\d+)", output)
            if not result:
                raise SystemExit("Bad list fixture result for " + name + ": " + output[-250:])
            samples[name].append(tuple(map(int, result.groups())))
    for name, runs in samples.items():
        duration, rss = map(median, zip(*runs))
        yield f"{name} median_ms={duration} median_peak_rss_kib={rss} samples={runs}"


def fixed_work(folder):
    # Node and qemu-arm give the same result for every case on revision 3b4d007.
    answers = dict(empty=0, objects=-89752117, shapes=25494671, floats=-4.987124146572053,
                   typed=8519680, strings=121339, arrays=20195920, maps=-1346568020,
                   closures=450045000, generators=1485000, json=198000, regexp=52000,
                   exceptions=44000, calls=46368, wasm=-991300544)
    cases = " && ".join("./measure bench " + case for case in answers)
    samples = []
    for index, name in enumerate(["default", "nokia", "nokia", "default", "default", "nokia"]):
        env = f"export {profile} && " if name == "nokia" else ""
        rows = shell(f"cd {folder} && {env}{cases} 2>&1", timeout=160).splitlines()
        if len(rows) != 2 * len(answers):
            raise SystemExit(f"Incomplete ARM32 run {index + 1}: {rows[-3:]}")
        for i, (case, expected) in enumerate(answers.items()):
            result = rows[2*i].split()
            metrics = re.fullmatch(r"OPENFLIP_MEASURE bench elapsed_ms=(\d+) peak_rss_kib=(\d+)", rows[2*i+1])
            if len(result) != 2 or result[0] != case or float(result[1]) != expected or not metrics:
                raise SystemExit(f"Unexpected ARM32 result for {case}: {rows[2*i:2*i+2]}")
            samples.append(dict(case=case, profile=name, run=index+1, elapsed_ms=int(metrics[1]),
                                peak_rss_kib=int(metrics[2]), result=result[1]))
        print(f"ARM32 round {index + 1}/6 {name} passed")
    record = dict(arm32_revision=revision, options=options,
                  library_sha256=hashlib.sha256((kit / "libJavaScriptCore.so.1").read_bytes()).hexdigest(),
                  samples=samples)
    (kit.parent / "arm32-bench.json").write_text(json.dumps(record, indent=2) + "\n")


def read_options(folder):
    # Query a separate normally scheduled instance. The tier test forces synchronous JIT.
    dump = shell(f"cd {folder} && {profile} ./ld-linux-armhf.so.3 --library-path . "
                 "./jsc --dumpOptions=2 -e 0 2>&1")
    actual = dict(re.findall(r"^\s*([A-Za-z0-9]+)=(true|false|[0-9]+)\b", dump, re.M))
    expected = dict(useJIT="true", useDFGJIT="true", useWasm="true", useBBQJIT="true",
                    useRegExpJIT="true", largeHeapSize="8388608")
    for key, value in expected.items():
        if actual.get(key) != value:
            raise SystemExit(f"Unexpected JSC option {key}: {actual.get(key)}")
    names = [*expected, "useConcurrentJIT", "useConcurrentGC", "numberOfGCMarkers",
             "maxNumberOfWorklistThreads", "useFTLJIT", "useWasmFastMemory",
             "useWasmMemory64", "useWasmSIMD", "useWasmRelaxedSIMD", "useWasmIPInt",
             "useWasmWideArithmetic"]
    return [key + "=" + actual[key] for key in names if key in actual]


folder = "/data/local/tmp/openflip-" + secrets.token_hex(8)
if shell("mkdir -m 700 " + folder + " && echo OK") != "OK":
    raise SystemExit("Cannot create private test directory.")
sent = []
try:
    for name in files:
        sent.append(name)
        adb(*selector, "push", str(kit / name), folder + "/" + name, timeout=90)
    binaries = "measure lvgl" + (" ld-linux-armhf.so.3 jsc" if args.jsc else "")
    if shell(f"cd {folder} && chmod 700 {binaries} && echo OK") != "OK":
        raise SystemExit("Cannot prepare test files.")
    lines = ["Nokia TA-1168 stock kernel 22.01.17.02"]
    if args.jsc:
        lines.extend(["ARM32 revision " + revision, profile, "JSC library SHA256 " + hashlib.sha256((kit / "libJavaScriptCore.so.1").read_bytes()).hexdigest()])
        lines.extend(read_options(folder))
        lines.append("JS fixture SHA256 " + hashlib.sha256((kit / "engine.js").read_bytes()).hexdigest())
    log = "stock-engine.log" if args.benchmark or args.wasmops else ("stock-jsc.log" if args.jsc else "stock-lvgl.log")
    for test in (["lvgl", "jsc"] if args.jsc else ["lvgl"]):
        env = profile if test == "jsc" else ""
        output = shell(f"cd {folder} && {env} ./measure {test} 2>&1", timeout=80)
        metrics = re.findall(rf"^OPENFLIP_MEASURE {test} elapsed_ms=\d+ peak_rss_kib=\d+$", output, re.M)
        if len(metrics) != 1:
            print(output[-550:])
            raise SystemExit(test + " did not finish normally.")
        if test == "lvgl":
            if output.splitlines()[:-1] != expected:
                raise SystemExit("LVGL render differs from QEMU.")
            print(f"OPENFLIP_LVGL_OK  {len(expected)-1} matching frames")
            lines.extend(expected)
        else:
            if "OPENFLIP_WEB_ENGINE_OK" not in output.splitlines() or "FAIL  " in output:
                raise SystemExit("Engine fixture failed.")
            for tier in ("using Baseline", "using DFG", "Generated BBQ"):
                count = output.count(tier)
                if not count:
                    raise SystemExit("Missing compiler evidence for " + tier)
                lines.append(f"{tier} records={count}")
                print(lines[-1])
            lines.extend(line for line in output.splitlines() if line.startswith("PASS  "))
            for function in ("iterated", "visited", "truncate"):
                if not any(function + "#" in row and "using DFG" in row for row in output.splitlines()):
                    raise SystemExit("Missing targeted DFG compilation for " + function)
                lines.append("DFG " + function)
            lines.append("OPENFLIP_WEB_ENGINE_OK")
            print(lines[-1])
        lines.extend(metrics)
        print(metrics[0])
    if args.benchmark:
        for line in compare_profiles(folder):
            lines.append(line)
            print(line)
    if args.arm32_bench:
        fixed_work(folder)
    if args.wasmops:
        (kit.parent / log).write_text("\n".join(lines) + "\n")
        output = shell(f"cd {folder} && {profile} ./measure wasm 2>&1", timeout=200)
        if ("done 0 wrong, 0 operands changed" not in output.splitlines() or
                "WRONG" in output or "OPENFLIP_MEASURE wasm " not in output):
            for row in output.splitlines():
                if row.startswith("WRONG"):
                    print(row[:250])
            print(output[-500:])
            raise SystemExit("ARM32 numeric WebAssembly check failed.")
        lines.extend(output.splitlines()[-2:])
        print(*lines[-2:], sep="\n")
    (kit.parent / log).write_text("\n".join(lines) + "\n")
finally:
    # Remove only our fixed list of uploads. rmdir fails if anything else exists.
    cleanup = " && ".join([f"rm -f {name}" for name in sent] + ["cd ..", "rmdir " + folder, "echo OK"])
    if shell("cd " + folder + " && " + cleanup) != "OK":
        raise SystemExit("Test directory cleanup failed at " + folder)
    print("OPENFLIP_STOCK_CLEAN")
