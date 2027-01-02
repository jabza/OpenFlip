#!/usr/bin/env python3
"""Check the cover client, Hall sensor, display and battery driver in a disposable overlay."""

import hashlib
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BOARD = ROOT / "board/nokia-beatles"
VOL = Path("/mnt/wsl/openflip-build")
WORK = VOL / "work"
BASE = WORK / "linux-beatles-6.18.71"
PANEL = Path("drivers/gpu/drm/tiny/panel-mipi-dbi.c")
KEYS = Path("drivers/input/keyboard/gpio_keys.c")
BMS = Path("drivers/power/supply/pm8916_bms_vm.c")
BMS_FILES = ("openflip-bms.h", "openflip-bms.inc")
PINS = {
    BMS: "cbf0fbdfa24d3d37c7d4fca9366831fa82dbc7846e06a364ce594d694b4436c0",
    PANEL: "a16240ac4c44543aeab6e350859dac2b54ea8ed1d79309bf6475f56e3f4f6280",
    KEYS: "968b5ac9931445452a547eab4c9822b666cb93c9f04bdca998f8ab673c60ddaa",
    Path("drivers/power/supply/pm8916_lbc.c"):
        "c479d992d6081ca89afc41da30fae01fd2560e17e5088dd2d29760e320ed6eca",
}


def verify():
    subprocess.run(["bash", ROOT / "scripts/check-build-volume.sh"], check=True)
    for relative, digest in PINS.items():
        if hashlib.sha256((BASE / relative).read_bytes()).hexdigest() != digest:
            raise SystemExit(f"Expected pinned 6.18.71 source at {relative}")


def shadow(src, dest, paths):
    # Only directory ancestors of the patched objects are private. No writes
    # traverse a sibling link, even if the base itself is another overlay.
    dest.mkdir()
    for item in src.iterdir():
        children = [p for p in paths if p.parts[0] == item.name]
        if not children:
            (dest / item.name).symlink_to(item)
        elif item.is_dir():
            shadow(item, dest / item.name, [p.relative_to(item.name) for p in children])


def bms_overlay(dest):
    for name in BMS_FILES:
        with (dest / BMS.parent / name).open("xb") as new:
            new.write((BOARD / "cover-driver" / name).read_bytes())
    text = (BASE / BMS).read_text()
    for old, new in (
        ("struct pm8916_bms_vm_battery {",
         '#include "openflip-bms.h"\n\nstruct pm8916_bms_vm_battery {\n\tstruct openflip_bms diag;'),
        ("static int pm8916_bms_vm_battery_get_property",
         '#include "openflip-bms.inc"\n\nstatic int pm8916_bms_vm_battery_get_property'),
        ("psy_cfg.drv_data = bat;", "openflip_bms_init(bat, &psy_cfg, tmp);\n\tpsy_cfg.drv_data = bat;"),
        ("if (ret)\n\t\treturn IRQ_HANDLED;",
         "if (ret) {\n\t\topenflip_bms_invalidate(&bat->diag);\n\t\treturn IRQ_HANDLED;\n\t}"),
        ("int supplied;", "int supplied, voltage;"),
        ("if (bat->vbat_now < info->voltage_min_design_uv)",
         "voltage = openflip_bms_now(bat);\n"
         "\t\tif (!voltage || !info)\n\t\t\tval->intval = POWER_SUPPLY_HEALTH_UNKNOWN;\n"
         "\t\telse if (voltage < info->voltage_min_design_uv)"),
        ("if (bat->vbat_now > info->voltage_max_design_uv)",
         "if (voltage > info->voltage_max_design_uv)"),
        ("val->intval = bat->vbat_now;",
         "val->intval = openflip_bms_now(bat);\n\t\tif (!val->intval)\n\t\t\treturn -ENODATA;"),
        ("bat->vbat_now = vbat_data[PM8916_BMS_VM_FIFO_COUNT - 1] * 300;",
         "if (bat->diag.dev)\n"
         "\t\topenflip_bms_refresh(&bat->diag, vbat_data[PM8916_BMS_VM_FIFO_COUNT - 1]);\n"
         "\telse\n\t\tWRITE_ONCE(bat->vbat_now, vbat_data[PM8916_BMS_VM_FIFO_COUNT - 1] * 300);"),
        ("\t/*\n\t * Due to a hardware quirk", "\topenflip_bms_invalidate(&bat->diag);\n\n"
         "\t/*\n\t * Due to a hardware quirk"),
        ("&tmp, 2);\n\n\tbat->last_ocv_time = ktime_get_seconds();\n\tbat->last_ocv = tmp * 300;",
         "&tmp, 2);\n\topenflip_bms_invalidate(&bat->diag);\n"
         "\tif (!ret) {\n\t\tbat->last_ocv_time = ktime_get_seconds();\n"
         "\t\tbat->last_ocv = tmp * 300;\n\t} else {\n\t\tbat->last_ocv_time = -181;\n\t}"),
    ):
        if text.count(old) != 1:
            raise SystemExit(f"Unexpected VM-BMS context at {old}")
        text = text.replace(old, new)
    # Both registers are two bytes. Avoid undefined upper bits on resume.
    if text.count("unsigned int tmp;") != 2:
        raise SystemExit("Unexpected VM-BMS register width")
    with (dest / BMS).open("x") as new:
        new.write(text.replace("unsigned int tmp;", "u16 tmp;"))


def overlay(dest):
    shadow(BASE, dest, [PANEL, KEYS, BMS])
    bms_overlay(dest)
    for file, name in ((PANEL, "beatles-cover.inc"), (PANEL, "openflip-cover.h"),
                       (KEYS, "beatles-hall.inc")):
        with (dest / file.parent / name).open("xb") as new:
            new.write((BOARD / "cover-driver" / name).read_bytes())
    text = (BASE / KEYS).read_text()
    isr = "static irqreturn_t gpio_keys_gpio_isr(int irq, void *dev_id)"
    for old, new in (
        (isr, '#include "beatles-hall.inc"\n\n' + isr),
        ("BUG_ON(irq != bdata->irq);\n\n\tif (bdata->button->wakeup) {",
         "BUG_ON(irq != bdata->irq);\n\thall_irq(bdata->input->dev.parent, bdata->button->type);"
         "\n\n\tif (bdata->button->wakeup) {"),
        ("device_init_wakeup(dev, wakeup);",
         "device_init_wakeup(dev, wakeup);\n\thall_attach(dev, ddata);"),
        ("gpio_keys_close(input);\n\t}\n\n\treturn 0;",
         "gpio_keys_close(input);\n\t}\n\thall_pause(dev, true);\n\treturn 0;"),
        ("gpio_keys_report_state(ddata);\n\treturn 0;\n}\n\nstatic DEFINE_SIMPLE_DEV_PM_OPS",
         "gpio_keys_report_state(ddata);\n\thall_pause(dev, false);\n\treturn 0;\n}\n\n"
         "static DEFINE_SIMPLE_DEV_PM_OPS"),
    ):
        if text.count(old) != 1:
            raise SystemExit(f"Unexpected GPIO keys context at {old}")
        text = text.replace(old, new)
    with (dest / KEYS).open("x") as new:
        new.write(text)
    text = (BASE / PANEL).read_text()
    probe = "static int panel_mipi_dbi_spi_probe(struct spi_device *spi)"
    size = "buf_size = DIV_ROUND_UP(mode.hdisplay * mode.vdisplay * bpp, 8);"
    for old, new in (
        (probe, '#include "beatles-cover.inc"\n\n' + probe),
        ("struct gpio_desc *dc;", "struct beatles_cover *cover;\n\tstruct gpio_desc *dc;"),
        (size, size + "\n\tcover = beats_prepare(dbidev, &mode, formats[0]);"
         "\n\tif (IS_ERR(cover))\n\t\treturn PTR_ERR(cover);"),
        ("dbidev, &panel_mipi_dbi_pipe_funcs,",
         "dbidev, cover ? &beats_pipe : &panel_mipi_dbi_pipe_funcs,"),
        ("spi_set_drvdata(spi, drm);",
         "spi_set_drvdata(spi, drm);\n\tif (cover)\n\t\tbeats_register(cover);"),
        ("drm_dev_unplug(drm);", "beats_unregister(drm);\n\tdrm_dev_unplug(drm);"),
        ("drm_atomic_helper_shutdown(spi_get_drvdata(spi));",
         "beats_unregister(spi_get_drvdata(spi));\n\tdrm_atomic_helper_shutdown(spi_get_drvdata(spi));"),
    ):
        if text.count(old) != 1:
            raise SystemExit(f"Unexpected source context at {old}")
        text = text.replace(old, new)
    with (dest / PANEL).open("x") as new:
        new.write(text)


def check(tmp):
    src, out = tmp / "src", tmp / "out"
    overlay(src)
    out.mkdir()
    config = out / ".config"
    config.write_text((ROOT / "board/armv7/linux.config").read_text() + "\n" +
                      (BOARD / "linux-6.18.fragment").read_text() +
                      "\n# CONFIG_DEBUG_FS is not set\n")
    env = dict(PATH="/usr/bin:/bin", WORK=str(WORK), HOME=os.environ["HOME"],
               TMPDIR=str(tmp), LC_ALL="C")

    def run(*command):
        subprocess.run(command, env=env, cwd=tmp, check=True)

    run("cc", "-std=c11", "-Wall", "-Wextra", "-Werror", ROOT / "tests/cover-driver-abi.c",
        "-o", tmp / "abi")
    run(tmp / "abi")
    # Exercise the actual routing functions against fake SPI, GPIO and light.
    routing = (src / PANEL.parent / "beatles-cover.inc").read_text()
    hall = (src / KEYS.parent / "beatles-hall.inc").read_text()
    (tmp / "hall.inc").write_text(hall[:hall.index("static bool hall_pin(")])
    (tmp / "routing.inc").write_text(routing[routing.index("#define MAIN_BYTES"):
                                            routing.index("static int beats_open(")])
    (tmp / "lease.inc").write_text(routing[routing.index("static int beats_open("):
                                          routing.index("static const struct file_operations beats_fops")])
    (tmp / "paint.inc").write_text(routing[routing.index("static void beats_restore("):
                                          routing.index("/* What mipi_dbi_pipe_update() does")] +
                                  routing[routing.index("static void beats_enable("):
                                          routing.index("static const struct drm_simple_display_pipe_funcs beats_pipe")])
    run("cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", tmp,
        ROOT / "tests/cover-driver-routes.c", "-o", tmp / "routes")
    run(tmp / "routes")
    run("cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", tmp,
        ROOT / "tests/cover-driver-client.c", "-o", tmp / "client")
    run(tmp / "client")
    run("cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
        ROOT / "tests/cover-formats.c", "-o", tmp / "diagnostic")
    run(tmp / "diagnostic")
    # Buildroot hard-float compiler is read-only. Do not invoke any image target.
    compiler = WORK / "rootfs/host/bin/arm-linux-gcc"
    obj = tmp / "cover-client.o"
    run(compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-Os",
        "-DOPENFLIP_COVER_DRIVER=1", "-c", ROOT / "native/cover.c", "-o", obj)
    data = obj.read_bytes()
    if b"/dev/openflip-cover\0" not in data or any(
            key in data for key in (b"/sys/", b"/dev/fb", b"/dev/gpio", b"/dev/input")):
        raise SystemExit("Expected only the kernel cover endpoint in the ARM client")
    kbuild = ["bash", ROOT / "scripts/dev.sh", "-s", "-C", src, f"O={out}", "-j2",
              "ARCH=arm", "CROSS_COMPILE=arm-linux-gnueabihf-"]
    run(*kbuild, "olddefconfig")
    for line in ("CONFIG_DRM_PANEL_MIPI_DBI=y", "CONFIG_KEYBOARD_GPIO=y", "CONFIG_CRYPTO_LIB_SHA256=y",
                 "# CONFIG_DEBUG_FS is not set"):
        if line not in config.read_text().splitlines():
            raise SystemExit(f"Need {line}")
    run(*kbuild, "W=1", "KCFLAGS=-Werror", PANEL.with_suffix(".o"), KEYS.with_suffix(".o"),
        BMS.with_suffix(".o"))
    if b"openflip_sample\0" not in (out / BMS.with_suffix(".o")).read_bytes():
        raise SystemExit("Missing VM-BMS diagnostic attribute")
    obj = out / PANEL.with_suffix(".o")
    if not obj.is_file() or b"openflip-cover\0" not in obj.read_bytes():
        raise SystemExit("Missing opt-in device in ARM object")
    for path in (PANEL, KEYS):
        if b"openflip_beatles_hall\0" not in (out / path.with_suffix(".o")).read_bytes():
            raise SystemExit(f"Missing interlock in {path}")
    print("Cover ABI, both clients, Hall checks and VM-BMS ARM build passed. No image was built.")


if __name__ == "__main__":
    verify()
    with tempfile.TemporaryDirectory(dir=VOL, prefix="cover-driver.") as tmp:
        print("Isolated build:", tmp, flush=True)
        check(Path(tmp))
    verify()
