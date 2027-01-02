"""Stage a minimal Buildroot systemd/D-Bus runtime into a new RAM image."""
from pathlib import Path
import re
import shutil
import subprocess
import sys


def stage(target, root):
    # Only follow shared-library names found in these ARM executables.
    # No getty, automounts, login shell, host identity or desktop test units.
    libs = target / 'usr/lib'
    visited = set()

    def install(name):
        if name in visited:
            return
        visited.add(name)
        path = (target / name).resolve(strict=True)
        if not path.is_relative_to(target) or not path.is_file():
            raise ValueError(f'Invalid target input {name}')
        dest = root / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, dest)
        dest.chmod(0o755)
        deps = subprocess.check_output(['readelf', '-d', path], text=True)
        for lib in re.findall(r'\(NEEDED\).*?\[([^\]]+)\]', deps):
            if '/' in lib:
                raise ValueError(f'Unexpected library path {lib}')
            folder = 'usr/lib/systemd' if (libs / 'systemd' / lib).is_file() else 'usr/lib'
            install(f'{folder}/{lib}')

    # dlopen dependencies for systemd's API filesystem setup.
    install('usr/lib/libsystemd.so.0')
    install('usr/lib/libmount.so.1')
    install('usr/lib/libkmod.so.2')
    # The phone service writes the records and the shell reads them.
    install('usr/lib/libsqlite3.so.0')
    # The shell rings. ALSA finds a device by name through these files.
    install('usr/lib/libasound.so.2')
    shutil.copytree(target / 'usr/share/alsa', root / 'usr/share/alsa')
    install('usr/lib/ld-linux-armhf.so.3')
    (root / 'lib/ld-linux-armhf.so.3').symlink_to('../usr/lib/ld-linux-armhf.so.3')
    for tool in ['systemd', 'systemd-executor', 'systemd-shutdown']:
        install('usr/lib/systemd/' + tool)
    for tool in ['dbus-daemon', 'dbus-send']:
        install('usr/bin/' + tool)
    for directory in ['run', 'etc', 'tmp', 'var', 'usr/share/dbus-1/system.d',
                      'usr/share/dbus-1/system-services', 'usr/lib/systemd/system']:
        (root / directory).mkdir(parents=True, exist_ok=True)
    (root / 'tmp').chmod(0o1777)
    (root / 'var/run').symlink_to('../run')
    shutil.copyfile(target / 'usr/share/dbus-1/system.conf', root / 'usr/share/dbus-1/system.conf')
    for name in ['passwd', 'group']:
        base = (target / 'etc' / name).read_text().splitlines()
        accounts = [l for l in base if l.startswith(('root:', 'nobody:', 'nogroup:'))]
        accounts.append('dbus:x:81:81:D-Bus:/:/bin/false' if name == 'passwd' else 'dbus:x:81:')
        # The phone service must never share its bus grants with the shell.
        accounts.append('openflip-phone:!:989:989:Phone service:/:/bin/false'
                        if name == 'passwd' else 'openflip-phone:x:989:')
        # Who may ask org.openflip.Device1 for light, sound and more. The bus
        # only knows the groups in this file, not those of a unit.
        if name == 'group':
            accounts.append('openflip:x:986:openflip-phone')
            accounts.append('openflip-mail:x:983:')    # The shell's unit names both
            accounts.append('openflip-spotify:x:982:')
        (root / 'etc' / name).write_text('\n'.join(accounts) + '\n')
    (root / 'etc/machine-id').touch()
    (root / 'etc/hostname').write_text('openflip\n')
    (root / 'etc/os-release').write_text('ID=openflip\nNAME=OpenFlip\n')
    units = root / 'usr/lib/systemd/system'
    for name in ('dbus.socket', 'dbus.service'):
        unit = (libs / 'systemd/system' / name).read_text()
        unit = unit.replace('[Unit]\n', '[Unit]\nDefaultDependencies=no\n', 1)
        (units / name).write_text(unit)
    # PID 1 must be allowed to own its own bus name to track Type=dbus units.
    manager = 'usr/share/dbus-1/system.d/org.freedesktop.systemd1.conf'
    shutil.copyfile(target / manager, root / manager)
    policy = 'org.openflip.Phone1.conf'
    shutil.copyfile(Path(__file__).resolve().parents[1] / 'native/phone' / policy,
                    root / 'usr/share/dbus-1/system.d' / policy)
    for unit in (Path(__file__).resolve().parents[1] / 'board/nokia-beatles/units').glob('*.service'):
        shutil.copyfile(unit, units / unit.name)


if __name__ == '__main__':
    stage(*(Path(p).resolve(strict=True) for p in sys.argv[1:]))
