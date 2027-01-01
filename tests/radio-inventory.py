"""Exercise radio-inventory.c with synthetic metadata and stubbed OS boundaries."""

from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile


def volume_fields(fat32=False):
    bpb = bytearray(1024)
    struct.pack_into("<H", bpb, 510, 0xAA55)
    struct.pack_into("<HBH", bpb, 11, 512, 1 if fat32 else 4, 1)
    struct.pack_into("<H", bpb, 22, 0 if fat32 else 168)
    struct.pack_into("<I", bpb, 32, 172032)
    if fat32:
        struct.pack_into("<I", bpb, 36, 1344)
        struct.pack_into("<I", bpb, 516, 0x0FFFFFFF)
    else:
        struct.pack_into("<H", bpb, 514, 0xFFFF)
    return bpb


def headers(segments):
    identity = b"\x7fELF\x01\x01\x01"
    header = struct.pack("<16sHHIIIIIHHHHHH", identity, 2, 164, 1, 0, 52, 0, 0,
                         52, 32, len(segments), 0, 0, 0)
    return header + b"".join(struct.pack("<8I", kind, offset, 0, 0, size, memory, flags, 0)
                             for kind, offset, size, memory, flags in segments)


def check(want, mode="ok", disk="mmcblk1"):
    run = subprocess.run([binary, disk, mode], cwd=root, check=True, capture_output=True)
    assert not run.stderr, run.stderr
    assert re.fullmatch(rb"OPENFLIP_RADIO( [0-9]+){10}\n", run.stdout)
    assert run.stdout == f"OPENFLIP_RADIO {want}\n".encode(), (mode, want, run.stdout)


def change(path, value, want):
    before = path.read_bytes()
    path.write_bytes(value)
    check(want)
    path.write_bytes(before)


def wifi(success=False, mode="ok", disk="mmcblk1", signed_split=False, collision=False, inline=False):
    """Real files under the fake RAM root. No fixture data goes over stdout."""
    fw = root / "lib/firmware"
    fw.mkdir()
    expected = {"panel.bin": b"display"}
    if collision:
        expected["wcnss.mdt"] = b"keep"
    for name, data in expected.items():
        (fw / name).write_bytes(data)
    run = subprocess.run([wifi_binary, disk, mode], cwd=root, capture_output=True)
    assert run.returncode == (0 if success else 1), (mode, run.returncode, run.stderr)
    assert not run.stdout and not run.stderr, (mode, run.stdout, run.stderr)
    if success:
        expected.update({"wcnss.mdt": wlan.read_bytes(), "wlan/prima/" + nv.name: b"dummy"})
        if not inline:
            expected.update({"wcnss.b02": b"boot", "wcnss.b04": b"WCNSS!"})
        if signed_split:
            expected["wcnss.b01"] = b"hash"
    actual = {str(p.relative_to(fw)): p.read_bytes() for p in fw.rglob("*") if p.is_file()}
    assert actual == expected, (mode, sorted(actual), sorted(expected))
    if success:
        assert all((fw / name).stat().st_mode & 0o777 == 0o600 for name in actual if name != "panel.bin")
    else:
        assert not (fw / "wlan").exists()
    shutil.rmtree(fw)


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    binary = root / "test-radio"
    test = Path(__file__).with_suffix(".c").resolve()
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Os",
                    test, "-o", binary], check=True)

    for i, start, sectors in [(22, 131072, 172032), (29, 413696, 65536)]:
        part = root / "disk" / f"mmcblk1p{i}"
        part.mkdir(parents=True)
        for key, value in {"partition": i, "start": start, "size": sectors,
                           "dev": f"179:{32+i}"}.items():
            (part / key).write_text(f"{value}\n")
    for key, value in {"device/type": "MMC", "removable": 0, "size": 7634944,
                       "queue/logical_block_size": 512}.items():
        path = root / "disk" / key
        path.parent.mkdir(exist_ok=True)
        path.write_text(f"{value}\n")

    fat, ext = root / "fat", root / "ext"
    fat.write_bytes(volume_fields())
    superblock = bytearray(2048)
    struct.pack_into("<HH", superblock, 1024 + 0x38, 0xEF53, 1)
    ext.write_bytes(superblock)
    image, persist = root / "modem/image", root / "persist"
    image.mkdir(parents=True)
    persist.mkdir()
    check("0 0 0 1 0 0 1 0 0 0")
    (image / "mba.mbn").touch()
    (image / "mba.b00").write_bytes(b"X")
    check("0 0 2 1 0 0 1 0 0 0")
    (image / "mba.mbn").write_bytes(b"Y")
    nv = persist / "WCNSS_qcom_wlan_nv.bin"
    nv.write_bytes(b"dummy")
    # Skip header, special metadata segment and a memory-only segment.
    modem = image / "modem.mdt"
    modem.write_bytes(headers([(0, 0, 212, 212, 0), (1, 4096, 4, 4, 2 << 24),
                               (1, 8192, 4, 4, 0), (1, 12288, 0, 12, 0),
                               (1, 16384, 5, 8, 0)]))
    (image / "modem.b02").write_bytes(b"four")
    wlan = image / "wcnss.mdt"
    wlan.write_bytes(headers([(1, 84, 6, 6, 0)]) + b"inline")
    check("0 0 3 3 2 1 0 1 1 1")
    payload = image / "modem.b04"
    payload.write_bytes(b"12345")
    success = "0 0 3 0 2 2 0 1 1 1"
    check(success)
    for wrong in [b"", b"tiny", b"toolong"]:
        change(payload, wrong, "0 0 3 3 2 1 0 1 1 1")
    for bad in [b"invalid", headers([]), headers([(1, 500, 6, 2, 0)]),
                headers([(1, 0xFFFFFFFE, 5, 5, 0)]), headers([(1, 500, 5, 5, 0)])[:-1],
                headers([(1, 500, 4, 4, 0)] * 101)]:
        change(wlan, bad, "0 0 3 0 2 2 2 0 0 1")
    change(nv, b"", "0 0 3 0 2 2 0 1 1 0")
    (persist / "wlan/prima").mkdir(parents=True)
    nv.rename(persist / "wlan/prima" / nv.name)
    check(success)
    nv.symlink_to(wlan)
    check("0 4 3 0 2 2 0 1 1 0")
    nv.unlink()
    (persist / "wlan").rename(persist / "hidden")
    (persist / "wlan").symlink_to(persist / "hidden")
    check("0 4 3 0 2 2 0 1 1 0")
    (persist / "wlan").unlink()
    (persist / "hidden").rename(persist / "wlan")
    metadata_error = "4 0 0 4 0 0 4 0 0 1"
    for entry in [payload, modem, wlan, image / "mba.mbn"]:
        saved = entry.with_suffix(".saved")
        entry.rename(saved)
        entry.symlink_to(saved)
        check(metadata_error)
        entry.unlink()
        saved.rename(entry)
    duplicate = image.parent / modem.name
    duplicate.write_bytes(modem.read_bytes())
    check(metadata_error)
    duplicate.unlink()
    image.rename(image.parent / "hidden")
    image.symlink_to(image.parent / "hidden")
    check(metadata_error)
    image.unlink()
    (image.parent / "hidden").rename(image)
    change(fat, volume_fields(True), success)
    for offset in [11, 14, 37, 510, 515]:
        bp = volume_fields()
        bp[offset] ^= 0x81
        change(fat, bp, "2 0 0 4 0 0 4 0 0 1")
    for offset in [65, 519]:
        bp = volume_fields(True)
        bp[offset] ^= 0x0D
        change(fat, bp, "2 0 0 4 0 0 4 0 0 1")
    for offset in [0x38, 0x3a, 0x60, 0xe4]:
        sb = superblock.copy()
        sb[1024 + offset] ^= 4
        change(ext, sb, "0 2 3 0 2 2 0 1 1 0")
    for mode in ["isolation", "diskroot"]:
        check("6 6 0 4 0 0 4 0 0 0", mode)
    for mode in ["major", "size", "regular", "changed", "removable"]:
        check("1 1 0 4 0 0 4 0 0 0", mode)
    for name in ["/dev/mmcblk1", "mmcblk1p22", "mmcblk1boot0", "mmcblk01", "", "../mmcblk0"]:
        check("1 1 0 4 0 0 4 0 0 0", disk=name)
    for key in ["partition", "start", "size", "dev"]:
        change(part / key, b"0\n", "0 1 3 0 2 2 0 1 1 0")
    change(root / "disk/device/type", b"SD\n", "1 1 0 4 0 0 4 0 0 0")
    check("3 0 0 4 0 0 4 0 0 1", "mount")
    check("3 3 0 4 0 0 4 0 0 0", "rw")
    check("5 6 0 4 0 0 4 0 0 0", "busy")
    check(success)

    # Same mount and geometry stubs, now exercising the opt-in Wi-Fi stage.
    wifi_binary = root / "test-wifi"
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Os",
                    "-DOPENFLIP_WIFI", test, "-o", wifi_binary], check=True)
    (root / "lib").mkdir()
    split = [(0, 0, 212, 212, 0), (1, 4096, 4, 4, 2 << 24), (1, 8192, 4, 4, 0),
             (1, 12288, 0, 12, 0), (1, 16384, 6, 8, 0)]
    wlan.write_bytes(headers(split) + b"hash")
    for name, data in {"wcnss.b00": b"skip", "wcnss.b02": b"boot", "wcnss.b03": b"skip",
                       "wcnss.b04": b"WCNSS!", "wcnss.b05": b"skip"}.items():
        (image / name).write_bytes(data)
    wifi(True)
    # The legacy kernel reserves 32 minor numbers per eMMC disk. The 6.18
    # profile reserves eight, so these higher partitions use dynamic 259:N.
    devices = [root / "disk" / f"mmcblk1p{i}" / "dev" for i in (22, 29)]
    for dev, i in zip(devices, (22, 29)):
        dev.write_text(f"259:{i-8}\n")
    check("0 0 3 0 2 2 0 2 2 1", "extended")  # split WCNSS has two segments
    wifi(True, "extended")
    wifi(mode="mismatch")
    wifi(mode="swapped")
    devices[0].write_text("259:21\n")
    wifi(mode="extended")
    for dev, i in zip(devices, (22, 29)):
        dev.write_text(f"8:{i+32}\n")
    wifi(mode="major")
    for dev, i in zip(devices, (22, 29)):
        dev.write_text(f"179:{i+32}\n")
    wifi(mode="extended")
    for mode in ("diskfirmware", "diskroot", "isolation", "busy", "major", "size", "regular",
                 "changed", "removable", "mount", "rw", "shortwrite"):
        wifi(mode=mode)
    wifi(collision=True)
    wifi(disk="mmcblk1p22")
    wifi(disk="../mmcblk1")
    # Require a signed image. The hash can be packed, inline or split.
    wlan.write_bytes(headers([(0, 0, 148, 148, 0), (1, 148, 4, 4, 2 << 24),
                              (1, 152, 4, 4, 0)]) + b"hashboot")
    wifi(True, inline=True)
    wlan.write_bytes(headers(split[:1] + split[2:]))
    wifi()
    wlan.write_bytes(headers(split))
    wifi()
    (image / "wcnss.b01").write_bytes(b"bad")
    wifi()
    (image / "wcnss.b01").write_bytes(b"hash")
    wifi(True, signed_split=True)
    wlan.write_bytes(headers(split) + b"hash")
    # Ambiguous firmware tables and NV files are rejected.
    duplicate = image.parent / wlan.name
    duplicate.write_bytes(wlan.read_bytes())
    wifi()
    duplicate.unlink()
    nested = persist / "wlan/prima" / nv.name
    nv.write_bytes(nested.read_bytes())
    wifi()
    nested.unlink()
    wifi(True)
    for entry in (image / "wcnss.b02", wlan, nv):
        saved = entry.with_suffix(".saved")
        entry.rename(saved)
        entry.symlink_to(saved)
        wifi()
        entry.unlink()
        entry.write_bytes(b"abc")
        wifi()
        entry.unlink()
        saved.rename(entry)
    # The Wi-Fi path must not follow or require modem or MBA files.
    for entry in [modem, image / "mba.mbn"]:
        entry.unlink()
        entry.symlink_to(wlan)
    wifi(True)
    nv.write_bytes(b"x" * (1024 * 1024 + 1))
    wifi()
    nv.write_bytes(b"dummy")
    superblock[1024 + 0x60] ^= 4
    ext.write_bytes(superblock)
    wifi()
print("OPENFLIP_WIFI_FIRMWARE_TEST_OK")
print("OPENFLIP_RADIO_INVENTORY_TEST_OK")
