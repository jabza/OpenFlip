"""Turn one phone build into a signed OpenFlip update. Never touches a phone.

prepare needs no key. It adds the hash tree to the root, packs the boot image
around its hash and writes the RAUC manifest. It needs unsquashfs. sign and
verify need rauc.
See docs/releases.md.
"""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile

COMPATIBLE = 'openflip-nokia-beatles-slots1'
INPUTS = ('zImage', 'board.dtb', 'initramfs.gz', 'root.squashfs', 'System.map', 'build.json')
MIB, BLOCK, PAGE = 1 << 20, 4096, 2048
ROOT_LIMIT, BOOT_LIMIT = 400 * MIB, 25_640_960
# lk2nd ignores the header addresses. See ABOOT_FORCE_* in check-normal-loader.py.
KERNEL, TAGS, RAMDISK, RESERVED = 0x80008000, 0x82500000, 0x82700000, 0x87a00000
LOADER_WORDS = 96  # room that openflip-slot.h needs on the command line
KEYRING = 'usr/share/openflip/update.pem'
# Without one of these a phone resets every two minutes, drops every release
# after two starts, or can't update again.
NEEDED = ('usr/lib/systemd/system.conf.d/openflip.conf', 'usr/lib/systemd/system/openflip-health.target',
          'usr/lib/systemd/system/openflip-confirm.service', 'usr/bin/openflip-slot', 'usr/bin/openflip-update', KEYRING)


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def release_number(version):
    """Same order as slot_release() in native/boot/slot.c."""
    match = re.fullmatch(r'(0|[1-9]\d{0,3})\.(0|[1-9]\d{0,2})\.(0|[1-9]\d{0,2})(?:-rc\.([1-9]\d?))?', version)
    require(match and match[4] != '99', 'Expected a version such as 1.2.3 or 1.2.3-rc.4')
    major, minor, patch = (int(part) for part in match.groups()[:3])
    return ((major * 1000 + minor) * 1000 + patch) * 100 + int(match[4] or 99)


def hash_tree(data, salt):
    """dm-verity format 1 without a superblock, top level first."""
    def level(blocks):
        digests = b''.join(sha256(salt + blocks[at:at+BLOCK]).digest() for at in range(0, len(blocks), BLOCK))
        return digests + bytes(-len(digests) % BLOCK)

    levels = [level(data)]
    while len(levels[-1]) > BLOCK:
        levels.append(level(levels[-1]))
    return b''.join(reversed(levels)), sha256(salt + levels[-1]).hexdigest()


def root_image(squashfs):
    require(squashfs[:4] == b'hsqs', 'root.squashfs is not SquashFS')
    used, = struct.unpack_from('<Q', squashfs, 40)
    require(BLOCK < used <= len(squashfs), 'Truncated root.squashfs')
    data = squashfs + bytes(-len(squashfs) % BLOCK)
    salt = sha256(data).digest()  # reproducible, and different for every root
    tree, top = hash_tree(data, salt)
    image = data + tree
    require(len(image) <= ROOT_LIMIT, f'Root is {len(image) - ROOT_LIMIT:,} bytes over its 400 MiB slot')
    return image, f'openflip.root={len(data) // BLOCK},{top},{salt.hex()}'


def pad(blob):
    return blob + bytes(-len(blob) % PAGE)


def boot_image(source, cmdline):
    kernel, tree, ramdisk = ((source / name).read_bytes() for name in INPUTS[:3])
    require(struct.unpack_from('<I', kernel, 0x24)[0] == 0x016f2818 and
            struct.unpack_from('<I', kernel, 0x2c)[0] == len(kernel), 'zImage is not a bare ARM kernel')
    require(struct.unpack_from('>II', tree) == (0xd00dfeed, len(tree)), 'Truncated board.dtb')
    require(ramdisk.startswith(b'\x1f\x8b'), 'initramfs.gz is not gzip')
    symbols = {}
    for line in (source / 'System.map').read_text().splitlines():
        address, _, name = line.split(maxsplit=2)
        if name in ('_text', '_end'):
            symbols[name] = int(address, 16)
    end = KERNEL + symbols['_end'] - symbols['_text']
    require(end + len(kernel) + len(tree) <= TAGS, 'The unpacked kernel would overwrite the device tree')
    require(TAGS + len(tree) + 64 * 1024 <= RAMDISK, 'The device tree would overwrite the initramfs')
    require(RAMDISK + len(ramdisk) <= RESERVED, 'The initramfs reaches reserved memory')
    text = cmdline.encode('ascii')
    require(len(text) + LOADER_WORDS < 512 and not re.search(rb'openflip\.(slot|release|trial)=', text),
            'Kernel command line is too long or sets a loader word')
    payload = kernel + tree
    header = bytearray(PAGE)
    struct.pack_into('<8s10I16s512s', header, 0, b'ANDROID!', len(payload), KERNEL, len(ramdisk), RAMDISK,
                     0, 0, TAGS, PAGE, 0, 0, b'nokia-beatles', text)
    image = bytes(header) + pad(payload) + pad(ramdisk)
    # A slot could hold 99 MiB. The rescue image shares this format and has less.
    require(len(image) <= BOOT_LIMIT, f'Boot image is {len(image) - BOOT_LIMIT:,} bytes too large')
    return image


def root_file(squashfs, name):
    found = subprocess.run(['unsquashfs', '-cat', squashfs, name], capture_output=True)
    require(not found.returncode, f'The root has no {name}')
    return found.stdout


def root_version(squashfs):
    """Settings shows this version, so it has to be the released one."""
    text = root_file(squashfs, 'etc/os-release').decode()
    match = re.search(r'^VERSION_ID="?([^"\n]*)"?$', text, re.M)
    return match and match[1]


def prepare(source, out, version):
    number = release_number(version)
    for name in INPUTS:
        require((source / name).is_file(), f'Missing {name} in {source}')
    build = json.loads((source / 'build.json').read_text())
    commit = build.get('commit', '')
    require(re.fullmatch('[0-9a-f]{40}', commit), 'build.json needs the full commit')
    found = root_version(source / 'root.squashfs')
    require(found == version, f'The root says it is {found}, not {version}')
    for name in NEEDED:
        root_file(source / 'root.squashfs', name)
    out.mkdir(parents=True)
    root, word = root_image((source / 'root.squashfs').read_bytes())
    boot = boot_image(source, f'{build["cmdline"]} {word}')
    (out / 'root.img').write_bytes(root)
    (out / 'boot.img').write_bytes(boot)
    (out / 'manifest.raucm').write_text(
        f'[update]\ncompatible={COMPATIBLE}\nversion={version}\nbuild={commit}\n\n'
        '[bundle]\nformat=verity\n\n'
        '[image.rootfs]\nfilename=root.img\n\n[image.boot]\nfilename=boot.img\n')
    shutil.copyfile(source / 'build.json', out / 'build.json')
    print(f'Prepared {version} ({number}), root {len(root):,} bytes, boot {len(boot):,} bytes')


def bundle_name(version):
    return f'openflip-nokia-beatles-{version}.raucb'


def rauc(keyring, *command):
    """Check a bundle by the phone's own rules, such as the certificate purpose."""
    rules = (Path(__file__).resolve().parents[1] / 'board/nokia-beatles/update/system.conf').read_text()
    with tempfile.TemporaryDirectory() as data:    # rauc makes the phone's folder otherwise, which needs root
        config = Path(data) / 'system.conf'
        config.write_text(rules.replace('data-directory=/var/lib/rauc\n', f'data-directory={data}\n'))
        return subprocess.run(['rauc', f'--conf={config}', f'--keyring={keyring}', *command], check=True,
                              stdout=subprocess.PIPE, text=True).stdout


def verify(bundle, keyring):
    found = json.loads(rauc(keyring, 'info', '--output-format=json', bundle))
    require(found['compatible'] == COMPATIBLE, f'Wrong device or layout: {found["compatible"]}')
    release_number(found['version'])
    require(sorted(key for image in found['images'] for key in image) == ['boot', 'rootfs'],
            'Expected one boot and one rootfs image')
    print(f'OPENFLIP_BUNDLE_OK {found["version"]} {found["build"]} {sha256(bundle.read_bytes()).hexdigest()}')
    return found


def sign(prepared, out, cert, key):
    """rauc also accepts a PKCS#11 URL as the key."""
    manifest = (prepared / 'manifest.raucm').read_text()
    version = re.search('^version=(.*)$', manifest, re.M)[1]
    number = release_number(version)
    bundle = out / bundle_name(version)
    require(not bundle.exists(), f'{bundle} exists')
    require(Path(cert).read_bytes().strip() in root_file(prepared / 'root.img', KEYRING),
            'Phones with this release would refuse the next one, because it holds another certificate')
    with tempfile.TemporaryDirectory(dir=out) as content:
        for name in ('manifest.raucm', 'root.img', 'boot.img'):
            shutil.copyfile(prepared / name, Path(content) / name)
        subprocess.run(['rauc', f'--cert={cert}', f'--key={key}', 'bundle', content, bundle], check=True)
    verify(bundle, cert)
    data = bundle.read_bytes()
    # Unsigned. It only tells a phone which bundle to fetch and check.
    (out / 'openflip-nokia-beatles.txt').write_text(
        f'version={version}\nrelease={number}\nsize={len(data)}\nsha256={sha256(data).hexdigest()}\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    step = commands.add_parser('prepare')
    step.add_argument('source', type=Path, help='directory with ' + ', '.join(INPUTS))
    step.add_argument('out', type=Path)
    step.add_argument('--version', required=True)
    step = commands.add_parser('number', help='check a version and print its release number')
    step.add_argument('version')
    step = commands.add_parser('sign')
    step.add_argument('prepared', type=Path)
    step.add_argument('out', type=Path)
    step.add_argument('--cert', required=True)
    step.add_argument('--key', required=True)
    step = commands.add_parser('verify')
    step.add_argument('bundle', type=Path)
    step.add_argument('--keyring', required=True)
    args = parser.parse_args()
    if args.command == 'prepare':
        prepare(args.source, args.out, args.version)
    elif args.command == 'number':
        print(release_number(args.version))
    elif args.command == 'sign':
        args.out.mkdir(parents=True, exist_ok=True)
        sign(args.prepared, args.out, args.cert, args.key)
    else:
        verify(args.bundle, args.keyring)


if __name__ == '__main__':
    main()
