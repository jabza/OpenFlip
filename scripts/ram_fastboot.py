"""Restricted WinUSB Fastboot transport shared by the two Nokia RAM tests."""
from contextlib import contextmanager
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'out'
BOOT_SIZE = 25640960
LOADER_SIZE = 512 * 1024
INSTALLED = 'bananarchy-beatles-diag'
BRANDED = 'openflip-beatles-diag'
NORMAL = 'openflip-beatles-normal'


class LoaderNotReady(RuntimeError):
    """No usable interface yet. Raised only before issuing a command."""


def require(condition, message):
    if not condition:
        raise ValueError(message)


@contextmanager
def connection():
    packages = str(OUT / 'native-edl/.python')
    if packages not in sys.path:
        sys.path.insert(0, packages)
    import usb.core
    import usb.util
    from usb.backend import libusb1

    library = OUT / 'native-legacy/libusb-1.0.dll'
    require(library.is_file(), 'Missing local WinUSB libusb runtime')
    backend = libusb1.get_backend(find_library=lambda _: str(library))
    require(backend is not None, 'Cannot load libusb')
    devices = list(usb.core.find(backend=backend, idVendor=0x18d1, idProduct=0xd00d, find_all=True))
    if not devices:
        raise LoaderNotReady('No Nokia in lk2nd Fastboot')
    require(len(devices) == 1, 'Need exactly one Nokia in lk2nd Fastboot')
    device = devices[0]
    try:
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
        except usb.core.USBError as error:
            raise LoaderNotReady('Fastboot interface unavailable') from error
        yield device, src, dst
    finally:
        usb.util.dispose_resources(device)


class Loader:
    """Commands that the RAM tests share. Only install-phone.py adds a write."""

    def __init__(self, device, src, dst):
        self.device, self.src, self.dst = device, src, dst

    def send(self, payload):
        require(self.device.write(self.dst, payload, 6000) == len(payload), 'Short USB write')

    def response(self, want=b'OKAY', timeout=9000):
        for _ in range(64):
            packet = bytes(self.device.read(self.src, 512, timeout))
            if packet.startswith(b'INFO'):
                continue
            require(packet.startswith(want), 'Unexpected Fastboot response')
            return packet[4:].decode('ascii').strip()
        raise ValueError('Too many Fastboot status packets')

    def getvar(self, name):
        self.send(('getvar:' + name).encode('ascii'))
        return self.response()

    def identify(self, versions, check_split=False):
        version = self.getvar('lk2nd:version')
        require(version in versions, f'Unexpected loader version {version!r}')
        require(self.getvar('lk2nd:compatible') == 'nokia,beatles'
                and self.getvar('lk2nd:model') == 'Nokia 2720 Flip'
                and self.getvar('lk2nd:panel') == 'qcom,mdss_spi_gc9305_v2_qvga_cmd',
                'Unexpected loader, handset or panel')
        require(int(self.getvar('partition-size:boot'), 0) == BOOT_SIZE, 'Unexpected boot partition')
        if check_split:
            require(int(self.getvar('partition-size:lk2nd'), 0) == LOADER_SIZE,
                    'Unexpected lk2nd partition')
        return version

    def download(self, data):
        require(len(data) <= int(self.getvar('max-download-size'), 0), 'Insufficient download space')
        self.send(f'download:{len(data):08x}'.encode())
        require(int(self.response(b'DATA'), 16) == len(data), 'Device length mismatch')
        for pos in range(0, len(data), 262144):
            self.send(data[pos:pos+262144])
        self.response()

    def boot(self, data):
        self.download(data)
        self.send(b'boot')
        self.response()


def run_loader(data=None, *, versions=(INSTALLED, BRANDED), check_split=False):
    """Check the connected loader, optionally sending one RAM payload."""
    with connection() as usb:
        loader = Loader(*usb)
        version = loader.identify(versions, check_split)
        if data is not None:
            loader.boot(data)
        return version
