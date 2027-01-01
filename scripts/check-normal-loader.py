"""Offline checks for the TA-1168 autonomous lk2nd candidate. No device I/O."""
import argparse
from hashlib import sha256
from pathlib import Path
import struct

OUTPUT = Path(__file__).resolve().parents[1] / 'out/nokia-beatles/normal-loader'
IMAGE = 'OpenFlip-lk2nd-normal.img'
# The manifest checks the local copy. Independently pin the reviewed build, made
# with Ubuntu 24.04's gcc-arm-none-eabi 13.2.1. Another compiler gives other bytes.
DIGEST = '74fadcaa3424e59fdc369b46b3085d5f422e1954dad3038ff2f3cdd94837c23a'
CONFIG = 'beb760ff683ec40464803e56249b461a0cb9f4683e773b70d70e0817a3b2ccc3'
SYMBOLS = '0135a62b2400486544ed3b67f0f225a3ef3417f2bcd66f72f04ff8e4180fc6d6'
QCDT = 'b546e588d3b892c91e0fd3078a49887db716cf229633589531b7b6562b8e3d1e'
SPLASH = '0a99d0659ec18ece4dd70f3a2ca417cb74d96aa8481532ef59accef78f85c918'
MEMBASE = 0x8f600000


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_config(text):
    flags = {}
    for line in text.splitlines():
        if line.startswith('#define '):
            key, _, value = line[8:].partition(' ')
            require(flags.setdefault(key, value) == value, f'Conflicting {key}')
    expected = {
        'BOARD': 'lk2nd-msm8909', 'MEMBASE': '0x8F600000', 'MEMSIZE': '0x00400000',
        'ABOOT_FORCE_KERNEL_ADDR': '0x80008000', 'ABOOT_FORCE_TAGS_ADDR': '0x82500000',
        'ABOOT_FORCE_RAMDISK_ADDR': '0x82700000', 'PANIC_REBOOT_MODE': 'FASTBOOT_MODE',
        'LK2ND_PARTITION_BASE': '"boot"', 'LK2ND_PARTITION_NAME': '"lk2nd"',
        'LK2ND_PARTITION_SIZE': '(512*1024)', 'DEBUG': '2',
    }
    for name in ('TARGET_MSM8909', '_EMMC_BOOT', 'MMC_SLOT', 'ABOOT_STANDALONE',
                 'ABOOT_IGNORE_BOOT_HEADER_ADDRS', 'WITH_DEV_KEYS', 'WITH_DEV_PMIC_PM8X41',
                 'WITH_LK2ND_FASTBOOT', 'WITH_LK2ND_DEVICE_2ND', 'WITH_LK2ND_DISPLAY',
                 'WITH_LK2ND_DEVICE_MENU', 'DISPLAY_TYPE_SPI_SUPPORT', 'DISABLE_SPLASH_PARTITION'):
        expected[name] = '1'
    for name, value in expected.items():
        require(flags.get(name) == value, f'Unexpected {name}')
    for name in ('LK2ND_FORCE_FASTBOOT', 'USER_FORCE_RESET_SUPPORT', 'DISABLE_FASTBOOT_CMDS',
                 'WITH_LK2ND_BOOT', 'WITH_LK2ND_FASTBOOT_DEBUG', 'OSVERSION_IN_BOOTIMAGE'):
        require(name not in flags, f'Unexpected {name}')


def check_symbols(text, kernel):
    symbols = {}
    for line in text.splitlines():
        items = line.split()
        if len(items) == 6 and items[2] in ('F', 'O'):
            symbols[items[-1]] = int(items[0], 16) - MEMBASE, int(items[-2], 16)
    for name in ('aboot_init', 'boot_linux_from_mmc', 'lk2nd_device2nd_partition_split',
                 'lk2nd_keys_publish', 'lk2nd_keys_pressed', 'target_volume_down',
                 'pm8x41_resin_status', 'fastboot_init', 'cmd_getvar', 'cmd_download',
                 'cmd_boot', 'cmd_continue', 'display_fastboot_menu', 'openflip_runs',
                 'openflip_colors', 'openflip_slot', 'record_write', 'mmc_write'):
        require(name in symbols, f'Missing symbol {name}')
    for name in symbols:
        # phone-normal-loader.sh checks that only record_write calls mmc_write.
        require(name in ('mmc_write', 'mmc_sdhci_write') or
                not name.startswith(('cmd_flash', 'cmd_erase', 'cmd_set_active', 'cmd_oem_write',
                                     'write_device_info', 'mmc_write', 'mmc_erase', 'mmc_sdhci_write',
                                     'mmc_sdhci_erase', 'write_partition', 'write_gpt_partition',
                                     'flash_write', 'flash_erase', 'lk2nd_boot', 'emmc_recovery_init',
                                     'partition_scan_for_multislot', 'partition_mark_active_slot')),
                f'Unexpected code linked: {name}')
    start, length = symbols['openflip_runs']
    colors, size = symbols['openflip_colors']
    require(0 < start < colors < len(kernel) and length == 1158 and size == 6,
            'Unexpected splash table layout')
    palette = kernel[colors:colors+size]
    frame = bytearray()
    for count, index in struct.iter_unpack('BB', kernel[start:start+length]):
        require(count and index < size // 2, 'Invalid splash encoding')
        frame.extend(palette[2*index:2*index+2] * count)
    require(len(frame) == 153600 and sha256(frame).hexdigest() == SPLASH, 'Incorrect splash')


def check_image(data):
    require(2048 < len(data) <= 512 * 1024, 'Outside loader slot')
    magic, size, addr, ram, rd, second, second_addr, tags, page, tree = struct.unpack_from('<8s9I', data)
    require((magic, addr, ram, rd, second, second_addr, tags, page, tree) ==
            (b'ANDROID!', 0x80008000, 1, 0x81000000, 0, 0x80f00000, 0x80000100, 2048, 22528),
            'Unexpected loader header')
    require(data[64:576].split(b'\0')[0] ==
            b'lk2nd lk2nd.compatible=nokia,beatles lk2nd.display=on', 'Unexpected command line')
    start = page + size + (-size % page) + page
    require(data[start-page:start] == bytes(page), 'Nonempty loader ramdisk')
    require(sha256(data[start:start+tree]).hexdigest() == QCDT, 'Different board QCDT')
    require(data[start+tree:] == b'SEANDROIDENFORCE', 'Wrong image length or trailer')
    kernel = data[page:page+size]
    for marker in (b'openflip-beatles-normal\0', b'USB FASTBOOT', b'OpenFlip: blocked eMMC setting',
                   b'OpenFlip: unexpected boot split', b'OpenFlip: no usable slot', b' openflip.slot=',
                   b'OpenFlip: invalid boot payload', b'Could not do normal boot. Reverting to fastboot mode.'):
        require(marker in kernel, f'Missing marker {marker!r}')
    for marker in (b'Fastboot mode was forced with compile-time flag.', b'beatles-diag',
                   b'BANANARCHY', b'flash:\0', b'erase:\0', b'extlinux.conf', b'RST_n_FUNCTION'):
        require(marker not in kernel, f'Unexpected marker {marker!r}')
    return kernel


def check(directory):
    files = {name: (directory / name).read_bytes() for name in (IMAGE, 'config.h', 'lk.sym')}
    expected = [f'{sha256(data).hexdigest()}  {name}' for name, data in files.items()]
    require((directory / 'SHA256SUMS').read_text().splitlines() == expected, 'Manifest mismatch')
    check_config(files['config.h'].decode())
    kernel = check_image(files[IMAGE])
    check_symbols(files['lk.sym'].decode(), kernel)
    for name, digest in ((IMAGE, DIGEST), ('config.h', CONFIG), ('lk.sym', SYMBOLS)):
        require(sha256(files[name]).hexdigest() == digest, f'Unreviewed {name}')
    print(f'OPENFLIP_NORMAL_LOADER_OFFLINE_OK {len(files[IMAGE])} bytes, SHA256 '
          f'{sha256(files[IMAGE]).hexdigest()}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', nargs='?', type=Path, default=OUTPUT)
    check(parser.parse_args().directory)
