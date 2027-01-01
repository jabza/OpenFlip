"""Add the updater to a phone root. Called by the root build, never by a phone.

usage: stage-update.py BUILDROOT_OUTPUT ROOT KEYRING
Only the files listed here are copied. Shared libraries follow from them.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
CONFIG = ROOT / 'board/nokia-beatles/update'
BOOT, UPDATE = ROOT / 'native/boot', ROOT / 'native/update'
PROGRAMS = {
    'openflip-slot': ([BOOT / name for name in ('slotctl.c', 'slot.c', 'slot-root.c', 'sha256.c')], []),
    'openflip-update': ([UPDATE / 'service.c', BOOT / 'slot.c', BOOT / 'slot-root.c', ROOT / 'native/power.c'],
                        ['-lsystemd']),
}
UNITS = 'usr/lib/systemd/system'
WANTS = {'openflip-confirm.service': 'multi-user.target', 'openflip-trial.timer': 'sysinit.target',
         'openflip-update-check.timer': 'timers.target'}


def copy(source, dest, mode):
    dest.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, dest)
    dest.chmod(mode)


def libraries(target, root, path):
    """Copy what an ARM program needs and the root does not have yet."""
    dynamic = subprocess.check_output(['readelf', '-d', path], text=True)
    for name in re.findall(r'\(NEEDED\).*?\[([^\]/]+)\]', dynamic):
        source = target / 'usr/lib' / name
        dest = root / 'usr/lib' / name
        if not dest.exists():
            copy(source.resolve(strict=True), dest, 0o755)
            libraries(target, root, source)


def stage(output, root, keyring, flags=()):
    target, compiler = output / 'target', output / 'host/bin/arm-linux-gcc'
    if 'PRIVATE' in keyring.read_text() or 'BEGIN CERTIFICATE' not in keyring.read_text():
        raise SystemExit(f'{keyring} must hold only the public update certificate')
    for name, (sources, link) in PROGRAMS.items():
        dest = root / 'usr/bin' / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run([compiler, '-std=gnu11', '-D_FILE_OFFSET_BITS=64', '-Os', '-Wall', '-Wextra', '-Werror',
                        '-s', *flags, *sources, *link, '-o', dest], check=True)
        libraries(target, root, dest)
    for name in ('rauc', 'curl'):
        copy(target / 'usr/bin' / name, root / 'usr/bin' / name, 0o755)
        libraries(target, root, target / 'usr/bin' / name)
    for source in sorted(CONFIG.glob('openflip-*')):
        copy(source, root / UNITS / source.name, 0o644)
    for unit, wanted in WANTS.items():
        link = root / UNITS / f'{wanted}.wants' / unit
        link.parent.mkdir(exist_ok=True)
        link.unlink(missing_ok=True)
        link.symlink_to(f'../{unit}')
    # RAUC starts on request, so Buildroot's boot-time start is not copied.
    copy(target / UNITS / 'rauc.service', root / UNITS / 'rauc.service', 0o644)
    shutil.rmtree(root / UNITS / 'rauc.service.d', ignore_errors=True)
    copy(CONFIG / 'rauc.conf', root / UNITS / 'rauc.service.d/openflip.conf', 0o644)
    copy(CONFIG / 'system.conf', root / 'etc/rauc/system.conf', 0o644)
    copy(CONFIG / 'manager.conf', root / 'usr/lib/systemd/system.conf.d/openflip.conf', 0o644)
    copy(keyring, root / 'usr/share/openflip/update.pem', 0o644)
    copy(target / 'etc/ssl/certs/ca-certificates.crt', root / 'etc/ssl/certs/ca-certificates.crt', 0o644)
    bus = 'usr/share/dbus-1'
    services = 'system-services/de.pengutronix.rauc.service', 'system-services/org.openflip.Update1.service'
    copy(target / bus / services[0], root / bus / services[0], 0o644)
    copy(CONFIG / 'org.openflip.Update1.service', root / bus / services[1], 0o644)
    for name in ('de.pengutronix.rauc.conf', 'org.openflip.Update1.conf'):
        copy(CONFIG / name, root / bus / 'system.d' / name, 0o644)


if __name__ == '__main__':
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    stage(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
