"""Isolate the Nokia timer change from the pristine Linux source and QEMU control."""
from hashlib import sha256
from pathlib import Path
import sys

src = Path(sys.argv[1]).resolve(strict=True)
dest = Path(sys.argv[2]).absolute()
driver = Path('drivers/power/supply/pm8916_lbc.c')
source = (src / driver).read_bytes()
if sha256(source).hexdigest() != '6d6302ce05e3846b30707889dd6e49e1cf53f05c7a76f662f0d94b52bac68719':
    raise SystemExit('Review charging policy before changing the kernel pin')
disable = (b'\t/* Disable charger timeout. */\n'
           b'\tret = regmap_write(chg->regmap, chg->reg[LBC_CHGR] + PM8916_LBC_CHGR_TCHG_MAX_EN, 0x00);\n'
           b'\tif (ret)\n\t\treturn ret;\n')
if source.count(disable) != 1:
    raise SystemExit('Unexpected charger configuration')
patched = source.replace(disable, b'\t/* OpenFlip: preserve the charger timer as found at handoff. */\n')

# Only the four ancestor directories and this one C file need private copies.
# Kbuild writes all generated files in its separate O= directory.
if dest.parent.resolve(strict=True) != src.parent or dest.name != 'linux-beatles-6.18.71':
    raise SystemExit('Unexpected output location')
left, right = src, dest
for part in driver.parts:
    right.mkdir(exist_ok=True)
    if right.is_symlink() or not right.is_dir():
        raise SystemExit('Invalid source overlay')
    for item in left.iterdir():
        if item.name == part:
            continue
        link = right / item.name
        if not link.is_symlink():
            link.symlink_to(item)
        if link.readlink() != item:
            raise SystemExit('Stale source overlay')
    left, right = left / part, right / part
if right.is_symlink():
    raise SystemExit('Refusing redirected charger file')
if not right.exists():
    with right.open('xb') as target:
        target.write(patched)
if right.read_bytes() != patched:
    raise SystemExit('Stale timer change')
print('OPENFLIP_CHARGER_TIMER_PRESERVED_IN_SOURCE')
