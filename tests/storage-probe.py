"""Exercise the handset's C scanner on a synthetic Linux sysfs tree."""
import csv
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

binary = Path(sys.argv[1]).resolve()
reference = Path(__file__).resolve().parents[1] / "board/nokia-beatles/ta-1168-22.01.17.02.csv"


def change(path, value, expected):
    original = path.read_text()
    path.write_text(value + "\n")
    check(expected)
    path.write_text(original)


def check(expected):
    sample = subprocess.check_output([binary, block], text=True)
    if sample != expected + "\n":
        raise AssertionError(f"expected {expected!r}, got {sample!r}")


with TemporaryDirectory() as temp:
    root = Path(temp)
    block = root / "block"
    block.mkdir()
    disk = root / "devices/mmc_host/mmc0/mmc0:0001/block/mmcblk1"
    disk.mkdir(parents=True)
    (block / "mmcblk0").symlink_to("../devices/mmc_host/mmc1/mmc1:0001/block/mmcblk0")
    (block / "mmcblk1boot0").symlink_to(disk)
    check("MISSING 0 0 0")
    (block / "mmcblk1").symlink_to(disk)
    (disk / "device").mkdir()
    (disk / "queue").mkdir()
    (disk / "device/type").write_text("MMC\n")
    (disk / "removable").write_text("0\n")
    (disk / "size").write_text("7634944\n")
    (disk / "queue/logical_block_size").write_text("512\n")
    check("COUNT 7634944 0 1")
    with reference.open() as table:
        for row in csv.DictReader(table):
            part = disk / ("mmcblk1p" + row["index"])
            part.mkdir()
            for field, attr in (("index", "partition"), ("start", "start"), ("sectors", "size")):
                (part / attr).write_text(row[field] + "\n")
            (part / "uevent").write_text(f"MAJOR=179\nPARTN={row['index']}\nPARTNAME={row['name']}\n")
    check("MATCH 7634944 33 0")
    change(disk / "device/type", "SD", "TYPE 0 0 0")
    change(disk / "removable", "1", "TYPE 0 0 0")
    change(disk / "size", "7634945", "SIZE 7634945 0 0")
    change(disk / "queue/logical_block_size", "4096", "SIZE 7634944 0 0")
    change(disk / "size", "7634944x", "IO 0 0 0")
    part = disk / "mmcblk1p33"
    change(part / "start", "35", "LAYOUT 7634944 33 33")
    change(part / "size", "1", "LAYOUT 7634944 33 33")
    change(part / "uevent", "PARTNAME=wrong", "LAYOUT 7634944 33 33")
    part.rename(disk / "hidden")
    check("COUNT 7634944 32 33")
    (disk / "hidden").rename(part)
    for bad in ("0", "1", "34", "bad"):
        (part / "partition").write_text(bad + "\n")
        status = subprocess.check_output([binary, block], text=True).split()
        if status[0] != "INDEX":
            raise AssertionError(status)
    (part / "partition").write_text("33\n")
    check("MATCH 7634944 33 0")
    (block / "mmcblk2").symlink_to(disk)
    check("AMBIGUOUS 0 0 0")
print("OPENFLIP_STORAGE_TEST_OK")
