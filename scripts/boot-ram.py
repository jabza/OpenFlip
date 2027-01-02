"""Start a hash-checked OpenFlip RAM session via Windows WinUSB.

No flash, erase, reboot or OEM commands. The prototype loader identifies the
TA-1168 board and the inner panel before accepting the Android v0 payload.
"""
import argparse
from hashlib import sha256
import re
import struct
import zlib

from ram_fastboot import BOOT_SIZE, OUT, require, run_loader

IMAGE = 'OpenFlip-nokia-beatles-ram-test.img'
# Final tree including the two disabled CPU nodes and only the reviewed
# cover-select/reset properties. This digest differs from the lab DTB.
COVER_DT = '35344fc2059ad86f8ff79e1634f1e6ba547c7b5bac6dbc98c4095c1fc5339bc8'
# Same two-core tree with an isolated, polling-only PM8909 ADC node.
VADC_DT = '82121016605fa47a6b08912b0b5603e6099e019e9d212d48cb02a13e4c7c9d4c'
# Wi-Fi RAM monitor also connects the VM-BMS consumer to the three ADC inputs.
CAPTURE_DT = '6cd92f86d8c6b3f092d8278956d1af889eeddeb5a4cefc656215c3fff8ff6255'
# The handset kernel's tree, scripts/handset-kernel.py --dtb-only. A change of
# the overlays in board/nokia-beatles/handset/dt needs a review and a new pin.
HANDSET_DT = 'c897238100d5bd7213e902f611ee8c97e8a84e053c0c08ebc0e619c5e07ad823'
HANDSET_WORDS = re.compile(
    r'quiet rdinit=/init ro loglevel=3 vt\.global_cursor_default=0 panic=5 openflip\.ram=([0-9a-f]{64}),(\d+)( openflip\.modem=0)?'
    r'(?: slub_debug=FZPU)?')  # the kernel then notices who writes into freed memory
LZ4 = b'\x02\x21\x4c\x18'
COVER_FIRMWARE = {
    b'lib/firmware/nokia,beatles-gc9305-panel.bin':
        '8e546da152d43234e80affcfe9f99c6f16a52e4d8fa7d8a5b3408cc7beb13fcb',
    b'lib/firmware/nokia,beatles-gc9305-ext-panel.bin':
        'a6db9c35e1283ac34464c22c3240dd1cd54d9c1e11cf4479bd31f6d3e834f567',
}


def inflate(data, limit, *, embedded=False):
    decoder = zlib.decompressobj(31)
    try:
        raw = decoder.decompress(data, limit + 1)
    except zlib.error as exc:
        raise ValueError('Invalid cover-driver gzip stream') from exc
    require(decoder.eof and len(raw) <= limit and (embedded or not decoder.unused_data),
            'Invalid or oversized cover-driver stream')
    return raw


def lz4(data, limit):
    """Unpack what the kernel's build makes with `lz4 -l`. Python has no module for it."""
    out, at = bytearray(), 4

    def length(short):
        nonlocal at
        more = 255 if short == 15 else 0
        while more == 255:
            more = data[at]
            at += 1
            short += more
        return short

    while True:
        end, first = at + 4 + int.from_bytes(data[at:at+4], 'little'), len(out)
        at += 4
        require(end <= len(data), 'Broken lz4 data')
        while True:
            kind = data[at]
            at += 1
            count = length(kind >> 4)
            out += data[at:at+count]
            at += count
            if at >= end:
                break
            back = int.from_bytes(data[at:at+2], 'little')
            at += 2
            count, start = length(kind & 15) + 4, len(out) - back
            require(back and start >= first and len(out) + count <= limit, 'Broken or oversized lz4 data')
            out += (out[start:start+count] * (count // back + 1))[:count]
        if at != end or len(out) - first < 8 << 20:     # every block but the last holds 8 MiB
            require(at == end, 'Broken lz4 data')
            return bytes(out)


def ram_files(raw):
    """Inspect the small newc RAM archive in memory. Never extract paths."""
    files = {}
    pos = 0
    while True:
        header = raw[pos:pos+110]
        require(len(header) == 110 and header[:6] == b'070701', 'Invalid cover-driver cpio')
        length, size = int(header[94:102], 16), int(header[54:62], 16)
        pos += 110
        name = raw[pos:pos+length]
        pos = (pos + length + 3) & ~3
        require(1 < length <= 256 and name.endswith(b'\0') and 0 <= size <= len(raw) - pos,
                'Invalid cover-driver file')
        name = name[:-1]
        if name == b'TRAILER!!!':
            require(not size and not raw[pos:].strip(b'\0'), 'Unexpected trailing archive')
            return files
        require(len(files) < 128 and name not in files and not name.endswith(b'.ko'),
                'Unexpected cover-driver archive entry')
        files[name] = raw[pos:pos+size]
        pos = (pos + size + 3) & ~3


def validate_cover(payload, ramdisk, variant):
    web = variant in ('web', 'wifi')
    vadc = variant in ('vadc', 'vadc-screen')
    require(len(payload) >= 48 and struct.unpack_from('<I', payload, 36)[0] == 0x016f2818,
            'Missing ARM zImage')
    end = struct.unpack_from('<I', payload, 44)[0]
    dt = CAPTURE_DT if variant == 'wifi' else VADC_DT if vadc or web else COVER_DT
    require(48 < end < len(payload) and sha256(payload[end:]).hexdigest() == dt,
            'Expected the pinned cover-driver DTB')
    start = payload.find(b'\x1f\x8b\x08', 0, end)
    require(start >= 0, 'Missing compressed kernel')
    kernel = inflate(payload[start:end], 24 << 20, embedded=True)
    markers = (b'Linux version 6.18.71-openflip ', b'openflip-cover\0',
               b'nokia,cover-select-gpios\0', b'nokia,cover-reset-gpios\0')
    require(all(marker in kernel for marker in markers) and b'/sys/kernel/debug' not in kernel,
            'Expected the 6.18.71 cover driver kernel')
    files = ram_files(inflate(ramdisk, 16 << 20))
    init = files.get(b'init', b'')
    if variant == 'vadc-screen':
        require(b'bin/openflip-voltage-screen' in files and b'in_voltage6_raw' in init and
                b'/bin/openflip-voltage-screen' in init and b'OPENFLIP_VADC ' in init and
                b'OPENFLIP_VADC_BEGIN' not in init, 'Expected USB-off voltage monitor')
    elif vadc:
        reader = files.get(b'bin/openflip-voltage', b'')
        require(b'OPENFLIP_VADC_BEGIN' in init and b'OPENFLIP_VADC_STOP' in init and
                b'OPENFLIP_WEB_READY' not in init and b'in_voltage6_raw' in reader and
                b'OPENFLIP_VADC ' in reader, 'Expected guarded two-channel voltage probe')
    if web:
        voltage_tag = b'OPENFLIP_VADC_LIVE ' if variant == 'wifi' else b'OPENFLIP_VADC '
        require(b'usr.squashfs' not in files and b'OPENFLIP_WEB_READY ' in init and
                b'OPENFLIP_WEB_OK' in init and b'in_voltage6_raw' in init and
                voltage_tag in init, 'Expected the dual-channel guarded browser runtime')
    require(b'6.18.71-openflip\0' in init and b'/sys/kernel/debug' not in init and
            (web or files.get(b'usr.squashfs', b'').startswith(b'hsqs')), 'Wrong cover-driver RAM profile')
    firmware = COVER_FIRMWARE.copy()
    if variant == 'wifi':
        require(b'OpenFlip reference-calibrated FIFO voltage' in kernel,
                'Expected active VM-BMS reference conversion')
        require(b'openflip_sample\0' in kernel and b'/openflip_sample\0' in init and
                b'OPENFLIP_BMS ' in init, 'Missing VM-BMS capture monitor')
        require(b'OPENFLIP_WIFI ' in init and b'wcnss.mdt' in init and
                b'WCNSS_qcom_wlan_nv.bin' in init and b'OPENFLIP_COPY' not in init,
                'Missing isolated WLAN startup')
        firmware.update({
            b'lib/firmware/regulatory.db': '7e236caecd939c8ec98be4870bf30422f28ffef2565a38aaaa2d9ddabd0c2641',
            b'lib/firmware/regulatory.db.p7s': '50332f0db09b8bcc719235ec4985c27377f2cc2f42abb7b5dcf951866c5a888a',
        })
    else:
        require(b'OPENFLIP_WIFI ' not in init, 'Unexpected WLAN startup')
    require({name: sha256(blob).hexdigest() for name, blob in files.items()
             if name.startswith(b'lib/firmware/')} == firmware, 'Wrong panel or regulatory firmware')


def validate_handset(payload, ramdisk, words, root, modem):
    """The installed phone's own kernel and programs, started from RAM."""
    found = HANDSET_WORDS.fullmatch(words)
    require(found, 'Wrong command line for a RAM test')
    require(modem or found[3], 'This image starts the modem. That needs a checked backup and --modem')
    require(root.startswith(b'hsqs') and len(root) % 4096 == 0 and len(root) <= 120 << 20 and
            found[1] == sha256(root).hexdigest() and int(found[2]) == len(root), 'root.squashfs and image disagree')
    require(len(payload) >= 48 and struct.unpack_from('<I', payload, 36)[0] == 0x016f2818, 'Missing ARM zImage')
    end = struct.unpack_from('<I', payload, 44)[0]
    require(48 < end < len(payload) and sha256(payload[end:]).hexdigest() == HANDSET_DT, 'Expected the pinned handset DTB')
    # The unpacker in front of the compressed kernel holds the same magic.
    start, kernel = -1, b''
    while not kernel and (start := payload.find(LZ4, start + 1, end)) >= 0:
        try:
            kernel = lz4(payload[start:end], 32 << 20)
        except (ValueError, IndexError):
            pass
    require(b'Linux version 6.18.71-openflip ' in kernel, 'Expected the 6.18.71 handset kernel')
    files = ram_files(inflate(ramdisk, 16 << 20))
    init = files.pop(b'init', b'')
    require(b'OPENFLIP_WEB_READY ' in init and b'pm8916-bms-vm/voltage_now' in init and b'openflip.gauge=' in init,
            'Expected the early start with its battery limit')
    setup = {name: sha256(blob).hexdigest() for name, blob in files.items() if name.startswith(b'lib/firmware/nokia')}
    require(setup == COVER_FIRMWARE, 'Wrong screen setup')


def validate(data, manifest, variant=None, *, root=None, modem=False):
    require(manifest.strip() == f'{sha256(data).hexdigest()}  {IMAGE}', 'Image checksum mismatch')
    require(2048 < len(data) <= BOOT_SIZE, 'Image length out of range')
    magic, kernel, addr, ram, rd, second, _, dt, page, version = struct.unpack_from('<8s9I', data)
    require((magic, addr, rd, second, dt, page, version) ==
            (b'ANDROID!', 0x80008000, 0x84000000, 0, 0x83000000, 2048, 0),
            'Wrong RAM boot header')
    require(data[48:64].rstrip(b'\0') == b'nokia-beatles', 'Wrong board')
    require(b'rdinit=/init' in data[64:576].split(b'\0')[0].split(), 'Wrong init')
    offset = page + kernel + (-kernel % page)
    require(kernel > 0 and ram > 0 and offset + ram + (-ram % page) == len(data),
            'Truncated payload')
    require(data[offset:offset+2] == b'\x1f\x8b', 'Missing compressed initramfs')
    if variant == 'handset':
        validate_handset(data[page:page+kernel], data[offset:offset+ram], data[64:576].split(b'\0')[0].decode('ascii'),
                         root, modem)
    if variant in ('cover-driver', 'web', 'wifi', 'vadc', 'vadc-screen'):
        require(data[64:576].split(b'\0')[0] ==
                b'quiet splash rdinit=/init ro loglevel=3 vt.global_cursor_default=0 panic=10',
                'Wrong cover-driver command line')
        validate_cover(data[page:page+kernel], data[offset:offset+ram], variant)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    action = parser.add_mutually_exclusive_group()
    action.add_argument('--boot', action='store_true', help='send the verified system image to RAM')
    action.add_argument('--check-loader', action='store_true',
                        help='only query the connected diagnostic loader, without sending an image')
    choice = parser.add_mutually_exclusive_group()
    for option, help_text in (
        ('squashfs', 'compressed read-only /usr'),
        ('trial', 'untimed RAM session, press End then OK on Home to shut down'),
        ('inventory', 'check radio firmware on read-only modem and persist mounts'),
        ('parity', '45-second 6.18.71 shared QEMU and Nokia kernel check'),
        ('cover', 'five-minute 6.18.71 lab session with cover panel controls'),
        ('vadc-screen', 'battery comparison on inner display with USB disconnected'),
        ('vadc', 'short RAM-only dual-channel voltage diagnostic'),
        ('web', 'timed RAM browser with verified USB runtime'),
        ('wifi', 'isolated Wi-Fi RAM trial with handset-local read-only firmware access'),
        ('handset', "the installed phone's kernel and system, ten minutes, storage untouched"),
        ('cover-driver', 'five-minute 6.18.71 kernel-managed cover session without debugfs'),
    ):
        choice.add_argument('--' + option, action='store_const', const=option, dest='variant', help=help_text)
    parser.add_argument('--modem', action='store_true', help='allow a handset image that starts the modem')
    args = parser.parse_args(argv)
    if args.modem and args.variant != 'handset':
        parser.error('--modem belongs to --handset')
    if args.check_loader:
        if args.variant:
            parser.error('--check-loader takes no image options')
        version = run_loader()
        print(f'OPENFLIP_LOADER_OK Nokia 2720 Flip, board, panel and boot limit verified ({version})')
        return
    directory = OUT / 'nokia-beatles' / (args.variant or 'system')
    payload = (directory / IMAGE).read_bytes()
    root = (directory / 'root.squashfs').read_bytes() if args.variant == 'handset' else None
    validate(payload, (directory / 'SHA256SUMS').read_text(), args.variant, root=root, modem=args.modem)
    if args.variant in ('web', 'wifi'):
        runtime = (directory / 'usr.squashfs').read_bytes()
        sha = sha256(runtime).hexdigest()
        require(4096 <= len(runtime) <= 120 << 20 and len(runtime) % 4096 == 0 and
                runtime.startswith(b'hsqs') and
                (directory / 'usr.squashfs.sha256').read_text() == f'{sha}  usr.squashfs\n',
                'Bad browser runtime')
        ksize, _, rsize = struct.unpack_from('<III', payload, 8)
        start = 2048 + ksize + (-ksize % 2048)
        init = ram_files(inflate(payload[start:start+rsize], 16 << 20))[b'init']
        require(sha.encode() + b'\0' in init, 'Web runtime and image disagree')
        print('OPENFLIP_WEB_PREFLIGHT_OK')
    if args.variant == 'vadc-screen':
        print('OPENFLIP_VADC_SCREEN_PREFLIGHT_OK')
    if args.variant == 'vadc':
        print('OPENFLIP_VADC_PREFLIGHT_OK')
    if args.variant == 'cover-driver':
        print('OPENFLIP_COVER_DRIVER_PREFLIGHT_OK')
    print(f'Checked {len(payload)} bytes, SHA256 {sha256(payload).hexdigest()}')
    if args.boot:
        run_loader(payload)
        if args.variant == 'vadc-screen':
            print('RAM boot acknowledged. Disconnect USB now. Check the inner display.')
        elif args.variant == 'vadc':
            print('Voltage test RAM boot acknowledged. Check the watch-vadc listener.')
        elif args.variant == 'handset':
            print(f'RAM boot acknowledged. Start send-root.py {directory / "root.squashfs"} --send now.')
        elif args.variant in ('web', 'wifi'):
            profile = '--wifi ' if args.variant == 'wifi' else ''
            print(f'Web RAM boot acknowledged. Start send-web-runtime.py {profile}--send --watch now.')
        else:
            print('RAM boot acknowledged. Verify systemd and screen counters with watch-phone.ps1.')


if __name__ == '__main__':
    main()
