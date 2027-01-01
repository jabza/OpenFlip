#!/usr/bin/env python3
"""Check camera, GPU and video decoder in a built handset kernel. No phone.

  python3 tests/handset-video.py OUT     (the --out folder of scripts/handset-kernel.py)

The overlay names its neighbours by number, because the pinned tree has no
symbols. A wrong number would still build, so compare each with what it should
be, and each node with what its driver asks for in the patched source.
"""
from pathlib import Path
import re
import subprocess
import sys

OUT = Path(sys.argv[1])
SOURCE = OUT / "linux"


def parse(dtb):
    """{path: {property: text}} from dtc's own listing."""
    text = subprocess.run(["dtc", "-q", "-I", "dtb", "-O", "dts", dtb], check=True, capture_output=True, text=True).stdout
    nodes, path = {}, []
    for line in map(str.strip, text.splitlines()):
        if line.endswith("{"):
            path.append(line[:-1].strip().strip("/"))
            nodes["/".join(path) or "/"] = {}
        elif line == "};":
            path.pop()
        elif path and line.endswith(";"):
            name, _, value = line[:-1].partition(" = ")
            nodes["/".join(path) or "/"][name] = value
    return nodes


def cells(value):
    return [int(number, 16) for number in re.findall(r"0x[0-9a-f]+", value)]


def strings(value):
    return value.strip('"').split("\\0")


def c_strings(code):
    return re.findall(r'"([^"]+)"', code)


def check(ok, what):
    if not ok:
        raise SystemExit(f"FAILED: {what}")
    print("ok", what)


tree = parse(OUT / "openflip-beatles.dtb")
by_phandle = {cells(node["phandle"])[0]: path for path, node in tree.items() if "phandle" in node}
soc = "/soc@0/"
camera, gpu, venus = tree[soc + "camera@1b00000"], tree[soc + "gpu@1c00000"], tree[soc + "video-codec@1d00000"]
iommu, context = tree[soc + "iommu@1e20000"], tree[soc + "iommu@1e20000/iommu-ctx@5000"]
memory = tree["/reserved-memory/venus"]

# Numbers that the overlay uses, and what they have to be.
for phandle, name in {0x04: "qcom,msm8909-rpmpd", 0x14: "qcom,gcc-msm8909", 0xa0: "qcom,msm8909-bimc",
                      0xa1: "qcom,msm8909-pcnoc", 0xa2: "qcom,msm8909-snoc"}.items():
    check(name in strings(tree[by_phandle[phandle]]["compatible"]), f"{phandle:#x} is {name}")
check(by_phandle[0x6d].endswith("/l6") and by_phandle[0x6c].endswith("/l17"), "camera supplies are LDO6 and LDO17")
check(cells(tree[by_phandle[0x12]]["opp-level"]) == [4], "the core rail's level is nominal")

header = (SOURCE / "include/dt-bindings/clock/qcom,gcc-msm8909.h").read_text()
gcc = {name: int(number) for name, number in re.findall(r"#define (\w+)\s+(\d+)", header)}
bus = (SOURCE / "include/dt-bindings/interconnect/qcom,msm8909.h").read_text()
icc = {name: int(number) for name, number in re.findall(r"#define (\w+)\s+(\d+)", bus)}
rail = (SOURCE / "include/dt-bindings/power/qcom-rpmpd.h").read_text()
check(re.search(r"#define MSM8909_VDDCX\s+0\b|#define RPMPD_VDDCX\s+0\b", rail), "power domain 0 is VDDCX")


def clocks(node, *names):
    return cells(node["clocks"]) == [n for name in names for n in (0x14, gcc[name])]


def domains(node, *names):
    return cells(node["power-domains"]) == [0x04, 0] + [n for name in names for n in (0x14, gcc[name])]


check(clocks(camera, "GPLL0", "GCC_APSS_TCU_CLK", "GCC_VFE_TBU_CLK", "GCC_SMMU_CFG_CLK", "GCC_GTCU_AHB_CLK")
      and domains(camera, "VFE_GDSC"), "camera clocks and power")
check(cells(camera["interconnects"]) == [0xa2, icc["MAS_VFE"], 0xa0, icc["SLV_EBI"]], "camera bus path")
check(domains(gpu, "OXILI_GDSC"), "GPU power")
check(clocks(venus, "GCC_VENUS0_VCODEC0_CLK", "GCC_VENUS0_AHB_CLK", "GCC_VENUS0_AXI_CLK", "GCC_VENUS0_CORE0_VCODEC0_CLK")
      and domains(venus, "VENUS_GDSC", "VENUS_CORE0_GDSC"), "Venus clocks and power")
check(cells(venus["interconnects"]) == [0xa2, icc["MAS_VENUS"], 0xa0, icc["SLV_EBI"],
                                        0xa0, icc["MAS_APPS_PROC"], 0xa1, icc["SLV_VENUS_CFG"]], "Venus bus paths")
check(clocks(iommu, "GCC_SMMU_CFG_CLK", "GCC_APSS_TCU_CLK"), "Venus IOMMU clocks")

# What the drivers ask for by name.
cam_source = (SOURCE / "drivers/media/platform/qcom/msm8905-cam/msm8905-cam.c").read_text()
for name in re.findall(r'\.supply = "(\w+)"', cam_source):
    check(f"{name}-supply" in camera, f"camera has {name}-supply")
check(len(cells(camera["reg"])) == 4, "camera has both register blocks")
venus_source = (SOURCE / "drivers/media/platform/qcom/venus/core.c").read_text()
resources = re.search(r"venus_resources msm8909_res = \{(.*?)\n\};", venus_source, re.S)[1]
wanted = c_strings(re.search(r"\.clks = \{(.*?)\}", resources)[1]) + c_strings(re.search(r"\.vcodec_clks = \{(.*?)\}", resources)[1])
check(strings(venus["clock-names"]) == wanted, "Venus clock names")
check(strings(venus["power-domain-names"]) == c_strings(re.search(r"msm8909_vcodec_pmdomains\[\] = \{(.*?)\}", venus_source)[1]),
      "Venus power domain names")
check(set(strings(venus["interconnect-names"])) == set(re.findall(r'devm_of_icc_get\(dev, "([\w-]+)"', venus_source)), "Venus bus path names")
check(by_phandle[cells(venus["iommus"])[0]] == soc + "iommu@1e20000" and cells(venus["iommus"])[1] * 0x1000 == cells(context["reg"])[0],
      "Venus uses context bank 5")
check(tree[by_phandle[cells(venus["memory-region"])[0]]] is memory and cells(memory["size"]) == [0x600000], "Venus firmware memory")
start, size = cells(memory["alloc-ranges"])
check(start + size <= 0x90000000 and all(start >= sum(cells(node["reg"])) or start + size <= cells(node["reg"])[0]
      for path, node in tree.items() if path.startswith("/reserved-memory/") and "reg" in node), "it is below 0x90000000 and free")
check("iface" in strings(iommu["clock-names"]) and "bus" in strings(iommu["clock-names"]), "IOMMU clock names")

# Off means off: nothing of Venus runs, and the camera's IOMMU context isn't ours.
check(all(node["status"] == '"disabled"' for node in (venus, iommu, memory)), "Venus, its IOMMU and its memory are off")
check([path for path in tree if path.startswith(soc + "iommu@1e20000/")] == [soc + "iommu@1e20000/iommu-ctx@5000"], "no camera context in the IOMMU")
check(all("status" not in node for node in (camera, gpu)), "camera and GPU are on")
trip = tree["/thermal-zones/gpu-thermal/trips/trip-point0"]
check(trip["type"] == '"passive"' and by_phandle[cells(tree["/thermal-zones/gpu-thermal/cooling-maps/map0"]["cooling-device"])[0]] == soc + "gpu@1c00000",
      "heat slows the GPU down")
check(tree["/thermal-zones/gpu-thermal/trips/gpu_crit"]["type"] == '"critical"', "and switches the phone off at the processor's limit")
fast = [path for path, node in tree.items() if path.startswith(soc + "gpu@1c00000/opp-table/") and "status" not in node]
check(max(int(path.rsplit("-", 1)[1]) for path in fast) == 307200000, "the GPU stops at 307.2 MHz")

# The camera loads by itself. The GPU's driver has no such entry, so it waits
# for modprobe: software drawing stays the default.
if (OUT / "modules").is_dir():
    aliases = next((OUT / "modules").rglob("modules.alias")).read_text()
    for compatible, module in {"nokia,beatles-camera": "msm8905_cam", "qcom,msm8909-venus": "venus_core",
                               "venus-decoder": "venus_dec"}.items():
        check(re.search(rf"^alias of:N\*T\*C{re.escape(compatible)} {module}$", aliases, re.M), f"{module} loads for {compatible}")
    check(not re.search(r" msm$", aliases, re.M) and list((OUT / "modules").rglob("msm.ko*")), "the GPU's module is there and only loads when asked")
print("OPENFLIP_HANDSET_VIDEO_OK")
