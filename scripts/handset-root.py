#!/usr/bin/env python3
"""Put the phone's system together. No USB and no phone access.

usage: python3 scripts/handset-root.py STEP --work DIR [options]

  packages    build the system packages with Buildroot
  programs    build the shell and the services for calls, mail, Spotify and the device
  root        choose what reaches the phone and pack root.squashfs
  set         everything above, the kernel and the early start, as one release set

The kernel comes from scripts/handset-kernel.py. docs/image.md explains the
parts. A set is what scripts/release-bundle.py signs. With --test it's for a
RAM test over USB instead: with a root shell on the cable and a time limit,
and never for a release.
"""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
BOARD = ROOT / 'board/nokia-beatles'
HANDSET = BOARD / 'handset'
FRAGMENTS = [ROOT / 'configs' / name for name in ('openflip_defconfig', 'handset-radio.fragment', 'handset.fragment')]
KEYRING = BOARD / 'update/update.crt'
UNITS = 'usr/lib/systemd/system'
CMDLINE = 'quiet rdinit=/init ro loglevel=3 vt.global_cursor_default=0 panic=5'
LIMIT, TEST_LIMIT = 400 << 20, 120 << 20

# The same numbers in every release: files in /var belong to numbers, not names.
# 987 is the updater's download process. It has no name, so it gets no rights.
USERS = {
    'root': (0, 0, '/root', '/bin/sh'), 'dbus': (81, 81, '/', '/bin/false'),
    'systemd-network': (972, 972, '/', '/bin/false'), 'systemd-resolve': (973, 973, '/', '/bin/false'),
    'systemd-timesync': (974, 974, '/', '/bin/false'), 'openflip-phone': (989, 989, '/', '/bin/false'),
    'ofweb': (988, 988, '/run/openflip-web', '/bin/false'), 'ofmedia': (984, 984, '/', '/bin/false'),
    'openflip-find': (985, 985, '/', '/bin/false'), 'openflip-mail': (983, 983, '/', '/bin/false'),
    'openflip-spotify': (982, 982, '/', '/bin/false'), 'openflip-talk': (971, 971, '/', '/bin/false'),
    'nobody': (65534, 65534, '/', '/bin/false'),
}
GROUPS = {
    'tty': 5, 'disk': 6, 'lp': 7, 'kmem': 9, 'cdrom': 11, 'dialout': 18, 'utmp': 43, 'video': 28, 'audio': 29, 'tape': 32,
    'users': 100, 'input': 975, 'render': 976, 'kvm': 977, 'sgx': 978, 'clock': 979, 'systemd-journal': 980,
    'openflip': 986,
}
# Who may ask openflip-device for light and sound, and who may play sound.
MEMBERS = {'openflip': ['openflip-phone'], 'audio': ['ofweb', 'openflip-talk']}

# What the packages bring and the phone has no use for. Generators turn words
# on the kernel's command line, disks and consoles into units: a phone has
# neither, and each costs time at every start.
DROP = (
    'THIS_IS_NOT_YOUR_ROOT_FILESYSTEM', 'linuxrc', 'home', 'mnt', 'opt', 'srv', 'var/*', 'run/*', 'etc/X11', 'etc/init.d',
    'etc/network', 'etc/profile.d/systemd-osc-context.sh', 'etc/ssh', 'etc/credstore*', 'etc/systemd/user*', 'etc/mke2fs.conf.orig',
    'usr/include', 'usr/lib/cmake', 'usr/lib/pkgconfig', 'usr/lib/*.a', 'usr/lib/*.la', 'usr/lib/gio/modules/*.a', 'usr/libexec/installed-tests',
    'usr/share/man', 'usr/share/doc', 'usr/share/info', 'usr/share/factory', 'usr/share/locale', 'usr/share/gir-1.0',
    'usr/share/bash-completion', 'usr/share/zsh', 'usr/share/pkgconfig', 'usr/share/aclocal', 'usr/share/gdb', 'usr/share/vala',
    'usr/share/polkit-1', 'usr/share/getopt', 'usr/share/gettext', 'usr/share/icons', 'usr/share/applications',
    'usr/lib/systemd/user', 'usr/lib/systemd/user-*', 'usr/lib/systemd/system-generators', 'usr/lib/systemd/system-environment-generators',
    'usr/lib/systemd/ssh*', 'etc/xdg/systemd', 'usr/lib/systemd/boot', 'usr/lib/pcrlock.d', 'usr/lib/binfmt.d',
    'usr/bin/bootctl', 'usr/sbin/agetty', 'usr/bin/cfdisk', 'usr/bin/fdisk', 'usr/bin/sfdisk', 'usr/sbin/cfdisk', 'usr/sbin/fdisk',
    'usr/sbin/sfdisk', 'usr/bin/g-ir-*', 'usr/bin/gi-*', 'usr/bin/pcre2*', 'usr/bin/sqlite3', 'usr/sbin/rauc*',
    'usr/lib/libicalss*', 'usr/lib/libicalvc*',
    f'{UNITS}/*getty*', f'{UNITS}/getty.target', f'{UNITS}/*.wants/getty.target', f'{UNITS}/breakpoint-*', f'{UNITS}/debug-shell.service',
    f'{UNITS}/openflip-hardware.service', f'{UNITS}/openflip-smoke.service', 'usr/libexec/openflip/hardware.sh', 'usr/libexec/openflip/smoke.sh',
    f'{UNITS}/var.mount', f'{UNITS}/*.wants/var.mount', f'{UNITS}/systemd-hostnamed*', f'{UNITS}/dbus-org.freedesktop.hostname1.service',
    'usr/share/dbus-1/*/org.freedesktop.hostname1*', 'usr/lib/systemd/systemd-hostnamed', 'usr/lib/systemd/systemd-sysroot-fstab-check', 'usr/lib/environment.d', f'{UNITS}/sockets.target.wants/systemd-hostnamed.socket',
    f'{UNITS}/*.wants/systemd-update-done.service', f'{UNITS}/*.wants/systemd-machine-id-commit.service',
    f'{UNITS}/*.wants/systemd-journal-catalog-update.service', f'{UNITS}/*.wants/systemd-hwdb-update.service',
    f'{UNITS}/*.wants/systemd-ask-password-*', f'{UNITS}/*.wants/clonesetup.target', f'{UNITS}/*.wants/systemd-factory-reset*',
    f'{UNITS}/*.wants/systemd-storage-*', f'{UNITS}/*.wants/systemd-creds.socket', f'{UNITS}/*.wants/systemd-ask-password.socket',
    f'{UNITS}/*.wants/systemd-mute-console.socket', f'{UNITS}/*.wants/sys-fs-fuse-connections.mount',
    f'{UNITS}/*.wants/dev-hugepages.mount', f'{UNITS}/*.wants/sys-kernel-debug.mount', f'{UNITS}/*.wants/sys-kernel-tracing.mount',
    # These write outside /var and /run, which fails on a read-only system.
    *(f'usr/lib/tmpfiles.d/{name}.conf' for name in ('credstore', 'etc', 'home', 'legacy', 'provision', 'root', 'x11',
      '20-systemd-osc-context', '20-systemd-shell-extra', '20-systemd-ssh-generator', 'journal-nocow')),
)
# Nothing of a phone's own firmware or calibration may ever be in an image.
PRIVATE = re.compile(r'(^|/)(mba\.|modem\.(mdt|b\d)|wcnss\.|venus\.|WCNSS_qcom|wlan_mac|.*\.(pem|key)$)')
PUBLIC = {'usr/share/openflip/update.pem'}


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def run(*args, **options):
    return subprocess.run([str(arg) for arg in args], check=True, **options)


def write(path, text, mode=0o644):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.unlink(missing_ok=True)
    path.write_text(text)
    path.chmod(mode)


def commit():
    """The full id, or nothing when files differ from it."""
    found = run('git', '-C', ROOT, 'rev-parse', 'HEAD', capture_output=True, text=True).stdout.strip()
    changed = run('git', '-C', ROOT, 'status', '--porcelain', '--untracked-files=no', capture_output=True, text=True).stdout
    return found, bool(changed.strip())


def epoch():
    return int(os.environ.get('SOURCE_DATE_EPOCH') or
               run('git', '-C', ROOT, 'log', '-1', '--format=%ct', capture_output=True, text=True).stdout)


# ---- packages ----

def defconfig(args):
    """Later files win. No image of Buildroot's own: this script makes it."""
    lines = {}
    for path in FRAGMENTS:
        for line in path.read_text().splitlines():
            match = re.match(r'(?:# )?(BR2_\w+)(?:=| is not set)', line)
            if match and not re.match('BR2_(TARGET_)?ROOTFS_', match[1]):
                lines[match[1]] = line
    lines['tar'] = '# BR2_TARGET_ROOTFS_TAR is not set'
    for name, folder in (('BR2_CCACHE_DIR', args.ccache), ('BR2_DL_DIR', args.downloads)):
        if folder:
            lines[name] = f'{name}="{folder.resolve()}"'
    if args.ccache:
        lines['BR2_CCACHE'] = 'BR2_CCACHE=y'
    return '\n'.join(lines.values()) + '\n'


def packages(args):
    tree, out = args.work / 'buildroot-2026.11', args.packages
    if not (tree / 'Makefile').is_file():
        run('bash', ROOT / 'scripts/fetch.sh', 'buildroot', args.work)
    out.mkdir(parents=True, exist_ok=True)
    wanted, text = out / 'handset.defconfig', defconfig(args)
    make = ['make', '-C', tree, f'O={out}', f'BR2_EXTERNAL={ROOT}']
    if (out / '.config').is_file():
        # Buildroot keeps what it compiled for another processor setting.
        had = set((out / '.config').read_text().splitlines())
        if any(re.match('BR2_(arm|ARM|cortex|TOOLCHAIN)', line) and line not in had for line in text.splitlines()):
            run(*make, 'clean')
    if not (out / '.config').is_file() or not wanted.is_file() or wanted.read_text() != text:
        wanted.write_text(text)
        run(*make, f'BR2_DEFCONFIG={wanted}', 'defconfig', stdout=subprocess.DEVNULL)
    run('python3', ROOT / 'scripts/check-config.py', wanted, out / '.config')
    run(*make, f'-j{args.jobs}')
    print('OPENFLIP_PACKAGES_OK', flush=True)


# ---- programs ----

def programs(args):
    """scripts/native.mk expects one work folder with everything in it."""
    build = args.out / 'native'
    build.mkdir(parents=True, exist_ok=True)
    if not (args.work / 'lvgl-9.4.0/CMakeLists.txt').is_file():
        run('bash', ROOT / 'scripts/fetch.sh', 'lvgl', args.work)
    run('bash', ROOT / 'scripts/qr-build.sh', args.work, '--fetch')
    run('bash', ROOT / 'scripts/media-build.sh', args.work, '--fetch')
    for script in ('talk', 'telegram', *(['webrtc'] if args.calls else [])):
        run('bash', ROOT / f'scripts/{script}-build.sh', args.work, '--fetch')
    links = {'rootfs': args.packages, 'lvgl-9.4.0': args.work / 'lvgl-9.4.0'}
    for source in args.work.glob('quirc-*.tar.gz'):    # native.mk looks for it beside Buildroot's output
        if source.parent != args.packages.parent:
            shutil.copyfile(source, args.packages.parent / source.name)
    for name, source in links.items():
        link = build / name
        if not link.is_symlink() or link.readlink() != source:
            link.unlink(missing_ok=True)
            link.symlink_to(source)
    run('cmake', '-S', args.work / 'lvgl-9.4.0', '-B', build / 'lvgl-arm',
        f'-DCMAKE_TOOLCHAIN_FILE={args.packages}/host/share/buildroot/toolchainfile.cmake', '-DCMAKE_BUILD_TYPE=MinSizeRel',
        '-DBUILD_SHARED_LIBS=OFF', f'-DLV_BUILD_CONF_PATH={ROOT}/native/lv_conf.h', '-DCONFIG_LV_BUILD_EXAMPLES=OFF',
        '-DCONFIG_LV_BUILD_DEMOS=OFF', '-DCONFIG_LV_USE_THORVG_INTERNAL=OFF', stdout=subprocess.DEVNULL)
    run('cmake', '--build', build / 'lvgl-arm', '--target', 'lvgl', f'-j{args.jobs}', stdout=subprocess.DEVNULL)
    env = dict(os.environ, OPENFLIP_NATIVE_BINARY=str(build / 'openflip-shell'))
    run('make', '-f', 'scripts/native.mk', f'WORK={build}', 'WIFI_SETUP=1', 'COVER_DRIVER=1', f'-j{args.jobs}', 'shell', 'device', 'mail', 'spotify', cwd=ROOT, env=env)
    run('bash', ROOT / 'scripts/media-build.sh', args.work, build / 'media', args.packages / 'host/bin/arm-linux-gcc')
    if args.calls:
        run('bash', ROOT / 'scripts/webrtc-build.sh', args.work, 'arm')
    for name in ('talk', 'telegram'):
        run('bash', ROOT / f'scripts/{name}-build.sh', args.work, build / name, args.packages / 'host/bin/arm-linux-gcc')
    print('OPENFLIP_PROGRAMS_OK', flush=True)


# ---- root ----

def drop(root):
    for pattern in DROP:
        for path in sorted(root.glob(pattern)):
            if path.is_dir() and not path.is_symlink():
                shutil.rmtree(path)
            else:
                path.unlink()


def accounts(root):
    for name in ('passwd', 'group', 'shadow', 'gshadow', 'passwd-', 'group-'):
        (root / 'etc' / name).unlink(missing_ok=True)
    groups = {name: gid for name, (_, gid, _, _) in USERS.items()} | GROUPS
    require(len(set(groups.values())) == len(groups) and 987 not in groups.values(), 'Two groups share a number')
    write(root / 'etc/passwd', ''.join(f'{name}:x:{uid}:{gid}:{name}:{home}:{shell}\n'
                                       for name, (uid, gid, home, shell) in USERS.items()))
    write(root / 'etc/group', ''.join(f'{name}:x:{gid}:{",".join(MEMBERS.get(name, []))}\n'
                                      for name, gid in sorted(groups.items(), key=lambda item: item[1])))
    # Nobody logs in with a password, root neither.
    write(root / 'etc/shadow', ''.join(f'{name}:!*:::::::\n' for name in USERS), 0o600)


def overlay(source, root):
    """Files of ours over those of the packages. An empty unit stays empty: it masks."""
    for path in sorted(source.rglob('*')):
        dest = root / path.relative_to(source)
        if path.is_symlink():
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.unlink(missing_ok=True)
            dest.symlink_to(path.readlink())
        elif path.is_file():
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.unlink(missing_ok=True)
            shutil.copyfile(path, dest)
            dest.chmod(0o755 if path.suffix == '.sh' or path.stat().st_mode & 0o100 else 0o644)


def elf(path):
    with path.open('rb') as file:
        return file.read(4) == b'\x7fELF'


def check(root, test):
    """What would otherwise only show on the phone."""
    libraries = {path.name for path in (root / 'usr/lib').rglob('*.so*')}
    bad = []
    for path in sorted(root.rglob('*')):
        name = str(path.relative_to(root))
        if path.is_symlink():
            target = path.readlink()
            there = root / str(target).lstrip('/') if target.is_absolute() else path.parent / target
            # Into what only exists on the running phone, or a mask.
            if not re.match(r'(\.\./)*/?(run|proc|dev|var)(/|$)', str(target)) and not os.path.lexists(there):
                bad.append(f'{name} points to {target}, which is missing')
        elif path.is_file():
            if path.stat().st_mode & 0o6000:
                bad.append(f'{name} is setuid')
            if PRIVATE.search(name) and name not in PUBLIC and not name.startswith('usr/share/ca-certificates'):
                bad.append(f'{name} looks like firmware or a key')
            if elf(path):
                dynamic = run('readelf', '-d', path, capture_output=True, text=True).stdout
                bad += [f'{name} needs {lib}' for lib in re.findall(r'\(NEEDED\).*?\[([^\]]+)\]', dynamic) if lib not in libraries]
    if b'liblzma.so' not in (root / 'usr/lib/libkmod.so.2').read_bytes():
        bad.append('udev cannot read the packed kernel modules: this libkmod knows no xz')
    if not list((root / 'usr/lib/modules').glob('*/modules.dep.bin')):
        bad.append('no kernel module can load: depmod (Debian package kmod) was missing when the kernel was built')
    users = {line.split(':')[0] for line in (root / 'etc/passwd').read_text().splitlines()}
    groups = {line.split(':')[0] for line in (root / 'etc/group').read_text().splitlines()}
    for unit in [*(root / UNITS).rglob('*.service'), *(root / UNITS).rglob('*.conf')]:
        if unit.is_symlink():
            continue
        text = unit.read_text(errors='replace')
        ours = 'openflip' in unit.name or 'openflip' in text
        for key, value in re.findall(r'^(User|Group|SupplementaryGroups)=(.+)$', text, re.M):
            bad += [f'{unit.name} has unknown {key} {word}' for word in value.split()
                    if ours and word not in (users if key == 'User' else groups)]
        for program in re.findall(r'^Exec\w+=[-+!@:|]*(/\S+)', text, re.M):
            if ours and not os.path.lexists(root / program.lstrip('/')):
                bad.append(f'{unit.name} starts {program}, which is missing')
    for rules in (root / 'usr/lib/udev/rules.d').glob('*.rules'):
        bad += [f'{rules.name} needs group {name}' for name in re.findall(r'GROUP="([\w-]+)"', rules.read_text()) if name not in groups]
    if not test and list(root.rglob('*openflip-test*')):
        bad.append('a release holds parts of a test system')
    require(not bad, 'Root check failed\n' + '\n'.join(bad))


def stage(args, version, build):
    root = args.out / ('system-test' if args.test else 'system')
    stamp = root.with_name(root.name + '.openflip')
    require(not root.exists() or stamp.is_file(), f'{root} is not a folder of this script')
    shutil.rmtree(root, ignore_errors=True)
    root.mkdir(parents=True)
    stamp.touch()
    target, native = args.packages / 'target', args.out / 'native'
    require((args.packages / 'host/bin/systemctl').exists(), f'{args.packages} is not complete, run the packages step')
    run('cp', '-a', '--reflink=auto', f'{target}/.', root)
    drop(root)
    for name in ('dev', 'proc', 'sys', 'run', 'var', 'tmp', 'root', 'media/card', 'etc'):
        (root / name).mkdir(parents=True, exist_ok=True)
    modules = args.out / 'modules/lib/modules'
    require(modules.is_dir(), f'No kernel modules in {modules}, run scripts/handset-kernel.py')
    shutil.rmtree(root / 'usr/lib/modules', ignore_errors=True)
    shutil.copytree(modules, root / 'usr/lib/modules', symlinks=True, ignore=shutil.ignore_patterns('build', 'source'))
    accounts(root)
    for unit in (BOARD / 'units').glob('openflip*'):
        if args.web or not unit.name.startswith('openflip-web'):
            shutil.copyfile(unit, root / UNITS / unit.name)
    overlay(HANDSET / 'rootfs', root)
    if args.test:
        overlay(HANDSET / 'rootfs-test', root)
        run(args.packages / 'host/bin/arm-linux-gcc', '-std=c11', '-O2', '-static', '-s', ROOT / 'native/probe/speed.c',
            '-o', root / 'usr/bin/openflip-speed')
    if args.web:
        require((args.web / 'usr/bin/openflip-web-host').is_file(), f'No web host in {args.web}')
        add_browser(args, root)
    for name in ('openflip-shell', 'openflip-phone', 'openflip-find', 'openflip-device', 'openflip-mail', 'openflip-spotify'):
        shutil.copyfile(native / name, root / 'usr/bin' / name)
        (root / 'usr/bin' / name).chmod(0o755)
    # Spotify's player finds this one alone. No other program takes it for the real one.
    (root / 'usr/lib/openflip/spotify').mkdir(parents=True)
    shutil.copyfile(native / 'libpulse.so.0', root / 'usr/lib/openflip/spotify/libpulse.so.0')
    (root / 'usr/lib/openflip/spotify/libpulse.so.0').chmod(0o755)
    for folder, name in (('media', 'media'), ('talk', 'talk'), ('telegram', 'telegram'), ('talk', 'calls')):
        program = native / folder / f'openflip-{name}'
        if name == 'calls' and not program.is_file():
            require(args.test, 'A release needs the calls of Messages: run the programs step with --calls')
            print('without the calls of Messages', flush=True)
            continue
        shutil.copyfile(program, root / f'usr/bin/openflip-{name}')
        (root / f'usr/bin/openflip-{name}').chmod(0o755)
    require(b'/dev/openflip-cover\0' in (root / 'usr/bin/openflip-shell').read_bytes(),
            'The shell was built for the lab kernel: no cover screen')
    bus = root / 'usr/share/dbus-1/system.d'
    for policy in (ROOT / 'native/phone/org.openflip.Phone1.conf', ROOT / 'native/device/org.openflip.Device1.conf',
                   ROOT / 'native/mail/org.openflip.Mail1.conf', ROOT / 'native/spotify/org.openflip.Spotify1.conf'):
        shutil.copyfile(policy, bus / policy.name)
    for starts in (ROOT / 'native/mail/org.openflip.Mail1.service', ROOT / 'native/spotify/org.openflip.Spotify1.service'):
        shutil.copyfile(starts, bus.parent / 'system-services' / starts.name)
    shutil.copyfile(ROOT / 'board/armv7/overlay/etc/machine-info', root / 'etc/machine-info')
    runpy.run_path(str(ROOT / 'scripts/stage-update.py'))['stage'](args.packages, root, args.keyring)
    write(root / 'etc/fstab', '# The early start mounts the system and /var. See docs/boot.md.\n')
    write(root / 'etc/hostname', 'openflip\n')
    write(root / 'etc/machine-id', '', 0o444)    # the early start puts the phone's own over it
    write(root / 'etc/os-release', f'NAME=OpenFlip\nID=openflip\nVERSION_ID={version}\nPRETTY_NAME="OpenFlip {version}"\n'
                                   f'BUILD_ID={build}\nHOME_URL=https://github.com/jabza/OpenFlip\n')
    for name, to in (('etc/resolv.conf', '../run/systemd/resolve/stub-resolv.conf'), ('usr/lib/os-release', '../../etc/os-release'),
                     ('etc/mtab', '../proc/self/mounts'),
                     # The phone's own, and never in an image. See web-video.sh.
                     ('usr/lib/firmware/venus.mbn', '/var/lib/openflip/firmware/venus.mbn')):
        (root / name).parent.mkdir(parents=True, exist_ok=True)
        (root / name).unlink(missing_ok=True)
        (root / name).symlink_to(to)
    (root / UNITS / 'default.target').unlink(missing_ok=True)
    (root / UNITS / 'default.target').symlink_to('multi-user.target')
    # Our presets decide what starts by itself, and nothing else does.
    for old in (root / 'etc/systemd/system').glob('*.wants'):
        shutil.rmtree(old)
    run(args.packages / 'host/bin/systemctl', f'--root={root}', 'preset-all', stderr=subprocess.DEVNULL)
    for path in root.rglob('*'):
        if path.is_file() and not path.is_symlink() and path.stat().st_mode & 0o6000:
            path.chmod(path.stat().st_mode & 0o1777)
    run('python3', '-B', ROOT / 'scripts/unused-libraries.py', root)
    check(root, args.test)
    if args.web:
        playback = ['--playback'] if (root / 'usr/lib/gstreamer-1.0').is_dir() else []
        run('python3', '-B', ROOT / 'scripts/web-runtime-audit.py', *playback, root)
    return root


def add_browser(args, root):
    """Copy the browser in. What the system has already stays the system's: the browser's
    build makes some libraries with fewer abilities, such as a libkmod that can't read our
    packed kernel modules. So those must offer all that the browser takes from its own."""
    nm = args.packages / 'host/bin/arm-linux-nm'

    def symbols(path, which):
        listed = subprocess.run([nm, '-D', which, '--format=posix', path], capture_output=True, text=True).stdout
        return {line.split()[0].split('@')[0] for line in listed.splitlines()}

    kept, wanted = [], set()
    for path in sorted(args.web.rglob('*')):
        place = root / path.relative_to(args.web)
        if path.is_dir() and not path.is_symlink():
            if not place.is_dir():
                place.mkdir()
                shutil.copystat(path, place)
            continue
        if not path.is_symlink() and elf(path):
            wanted |= symbols(path, '--undefined-only')
        if not (place.is_symlink() or place.exists()):
            shutil.copy2(path, place, follow_symlinks=False)
        elif path.is_symlink() or place.is_symlink():
            require(path.is_symlink() and place.is_symlink() and path.readlink() == place.readlink(),
                    f'{place} leads elsewhere in the browser')
        elif path.read_bytes() != place.read_bytes():
            kept.append((path, place))
    for path, place in kept:
        missing = wanted & (symbols(path, '--defined-only') - symbols(place, '--defined-only'))
        require(not missing, f'The browser needs {sorted(missing)[:5]} of its own {place.name}')
        print(f'kept the system\'s {place.relative_to(root)}', flush=True)


def pack(args, root):
    image = args.out / f'{root.name}.squashfs'
    image.unlink(missing_ok=True)
    env = {name: value for name, value in os.environ.items() if name != 'SOURCE_DATE_EPOCH'}
    # zstd would save 22 MB, but the phone unpacks it at a fifth of the speed (docs/speed.md).
    run('mksquashfs', root, image, '-noappend', '-no-progress', '-quiet', '-all-root', '-no-xattrs', '-comp', 'lz4', '-Xhc',
        '-b', '128K', '-mkfs-time', epoch(), '-all-time', epoch(), env=env, stdout=subprocess.DEVNULL)
    size = image.stat().st_size
    require(size % 4096 == 0, 'mksquashfs did not pad the image')
    # The hash tree of a release takes about one percent more.
    require(size <= (TEST_LIMIT if args.test else LIMIT * 100 // 102), f'{image} is too large: {size:,} bytes')
    print(f'OPENFLIP_ROOT_OK {image} {size:,} bytes', flush=True)
    return image


# ---- set ----

def release_set(args, build, changed):
    """What scripts/release-bundle.py takes, or the parts of a RAM test."""
    root = pack(args, stage(args, args.version, build))
    dest = args.out / ('set-test' if args.test else 'set')
    shutil.rmtree(dest, ignore_errors=True)
    dest.mkdir()
    for source, name in ((args.out / 'zImage', 'zImage'), (args.out / 'kernel/System.map', 'System.map'),
                         (args.out / 'openflip-beatles.dtb', 'board.dtb'), (root, 'root.squashfs')):
        shutil.copyfile(source, dest / name)
    run('python3', ROOT / 'scripts/handset-initramfs.py', '--config', args.out / 'kernel/.config', '--panels', args.work / 'phone',
        '--out', dest / 'initramfs.gz', env=dict(os.environ, SOURCE_DATE_EPOCH=str(epoch())))
    words = CMDLINE
    if args.test:
        data = root.read_bytes()
        words += f' openflip.ram={sha256(data).hexdigest()},{len(data)}'
        words += '' if args.modem else ' openflip.modem=0'
    (dest / 'build.json').write_text(json.dumps(
        {'commit': build, 'version': args.version, 'cmdline': words, 'web': bool(args.web), 'test': args.test, 'changed': changed},
        indent=1) + '\n')
    print(f'OPENFLIP_SET_OK {dest}', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('step', choices=('packages', 'programs', 'root', 'set'))
    parser.add_argument('--work', type=Path, default=Path(os.environ.get('WORK', Path.home() / '.cache/openflip')))
    parser.add_argument('--out', type=Path, help='default WORK/handset, as for handset-kernel.py')
    parser.add_argument('--packages', type=Path, help="Buildroot's output, default OUT/rootfs")
    parser.add_argument('--version', default='0.0.0-rc.1', help='such as 1.0.0 or 1.0.0-rc.2')
    parser.add_argument('--web', type=Path, help='the web engine and its host, staged by scripts/web-layer.sh')
    parser.add_argument('--keyring', type=Path, default=KEYRING, help='public certificate that updates must be signed with')
    parser.add_argument('--test', action='store_true', help='a system for a RAM test, never for a release')
    parser.add_argument('--modem', action='store_true', help='a RAM test in which `systemctl start openflip-modem` works')
    parser.add_argument('--calls', action='store_true', help='build what carries the calls of Messages too, which takes 13 GB and an hour once')
    parser.add_argument('--jobs', type=int, default=len(os.sched_getaffinity(0)))
    parser.add_argument('--ccache', type=Path)
    parser.add_argument('--downloads', type=Path)
    args = parser.parse_args()
    require(args.test or not args.modem, '--modem belongs to --test')
    runpy.run_path(str(ROOT / 'scripts/release-bundle.py'))['release_number'](args.version)
    args.work = args.work.resolve()
    args.out = (args.out or args.work / 'handset').resolve()
    args.packages = (args.packages or args.out / 'rootfs').resolve()
    args.web = args.web and args.web.resolve(strict=True)
    build, changed = commit()
    require(args.test or args.step != 'set' or not changed, 'Commit your changes first: a release names its exact source')
    if args.step == 'packages':
        packages(args)
    elif args.step == 'programs':
        programs(args)
    elif args.step == 'root':
        pack(args, stage(args, args.version, build))
    else:
        release_set(args, build, changed)


if __name__ == '__main__':
    sys.exit(main())
