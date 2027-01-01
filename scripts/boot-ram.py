"""Start a hash-checked, five-minute OpenFlip RAM session via Windows WinUSB.

No flash, erase, reboot or OEM commands. The prototype loader identifies the
TA-1168 board and the inner panel before accepting the Android v0 payload.
"""
import argparse
from hashlib import sha256
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'out'
IMAGE = 'OpenFlip-nokia-beatles-ram-test.img'
BOOT_SIZE = 25640960


def require(condition, message):
    if not condition:
        raise ValueError(message)


def validate(data, manifest):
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


def run_loader(data=None):
    sys.path.insert(0, str(OUT / 'native-edl/.python'))
    import usb.core
    import usb.util
    from usb.backend import libusb1

    library = OUT / 'native-legacy/libusb-1.0.dll'
    require(library.is_file(), 'Missing local WinUSB libusb runtime')
    backend = libusb1.get_backend(find_library=lambda _: str(library))
    require(backend is not None, 'Cannot load libusb')
    devices = list(usb.core.find(backend=backend, idVendor=0x18d1, idProduct=0xd00d, find_all=True))
    require(len(devices) == 1, 'Need exactly one Nokia in lk2nd Fastboot')
    device = devices[0]
    try:
        interface = device[0][0, 0]
        require((interface.bInterfaceClass, interface.bInterfaceSubClass, interface.bInterfaceProtocol)
                == (255, 66, 3), 'Unexpected Fastboot interface')
        src, = [e.bEndpointAddress for e in interface if e.bEndpointAddress & 128]
        dst, = [e.bEndpointAddress for e in interface if not e.bEndpointAddress & 128]
        try:
            device.get_active_configuration()
        except usb.core.USBError:
            device.set_configuration(device[0].bConfigurationValue)
        usb.util.claim_interface(device, 0)

        def send(payload):
            require(device.write(dst, payload, 6000) == len(payload), 'Short USB write')

        def response(want=b'OKAY'):
            for _ in range(64):
                packet = bytes(device.read(src, 512, 9000))
                if packet.startswith(b'INFO'):
                    continue
                require(packet.startswith(want), 'Unexpected Fastboot response')
                return packet[4:].decode('ascii').strip()
            raise ValueError('Too many Fastboot status packets')

        def getvar(name):
            send(('getvar:' + name).encode('ascii'))
            return response()

        require(getvar('lk2nd:version') in ('bananarchy-beatles-diag', 'openflip-beatles-diag')
                and getvar('lk2nd:compatible') == 'nokia,beatles'
                and getvar('lk2nd:model') == 'Nokia 2720 Flip'
                and getvar('lk2nd:panel') == 'qcom,mdss_spi_gc9305_v2_qvga_cmd',
                'Unexpected loader, handset or panel')
        require(int(getvar('partition-size:boot'), 0) == BOOT_SIZE, 'Unexpected boot partition')
        if data is None:
            print('OPENFLIP_LOADER_OK Nokia 2720 Flip, board, panel and boot limit verified')
            return
        require(len(data) <= int(getvar('max-download-size'), 0), 'Insufficient download space')
        send(f'download:{len(data):08x}'.encode())
        require(int(response(b'DATA'), 16) == len(data), 'Device length mismatch')
        for pos in range(0, len(data), 262144):
            send(data[pos:pos+262144])
        response()
        send(b'boot')
        response()
        print('RAM boot acknowledged. Verify systemd and screen counters with watch-phone.ps1.')
    finally:
        usb.util.dispose_resources(device)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group()
    action.add_argument('--boot', action='store_true', help='send the verified system image to RAM')
    action.add_argument('--check-loader', action='store_true',
                        help='only query the connected diagnostic loader, without sending an image')
    parser.add_argument('--squashfs', action='store_true',
                        help='select the RAM image with a compressed read-only /usr')
    args = parser.parse_args()
    if args.check_loader:
        if args.squashfs:
            parser.error('--check-loader takes no image options')
        run_loader()
        sys.exit(0)
    directory = OUT / 'nokia-beatles' / ('squashfs' if args.squashfs else 'system')
    payload = (directory / IMAGE).read_bytes()
    validate(payload, (directory / 'SHA256SUMS').read_text())
    print(f'Checked {len(payload)} bytes, SHA256 {sha256(payload).hexdigest()}')
    if args.boot:
        run_loader(payload)
