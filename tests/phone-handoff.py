"""Run just the Nokia Linux decompressor, with no handset or stock loader.

VExpress A15 has ARMv7 RAM at 0x80000000. Stop when decompression hands
control to the uncompressed kernel. Never try to start Qualcomm drivers here.
The private QEMU debug socket is restricted to the temporary directory.
"""
from pathlib import Path
import re
import runpy
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
sys.path.insert(0, str(SCRIPTS))
BOOT = runpy.run_path(str(SCRIPTS / 'boot-ram.py'))


def command(sock, payload):
    """Minimal QEMU remote protocol for stepping and a guest breakpoint."""
    data = payload.encode()
    sock.sendall(b'$' + data + b'#%02x' % (sum(data) % 256))
    if sock.recv(1) != b'+' or sock.recv(1) != b'$':
        raise RuntimeError('QEMU debug socket did not acknowledge command')
    reply = bytearray()
    while True:
        c = sock.recv(1)
        if not c:
            raise RuntimeError('QEMU disconnected')
        if c == b'#':
            break
        reply.extend(c)
    if int(sock.recv(2, socket.MSG_WAITALL), 16) != sum(reply) % 256:
        raise RuntimeError('Incomplete QEMU packet')
    sock.sendall(b'+')
    return reply.decode()


def unpack(zimage):
    """The handset kernel uses lz4. The magic bytes may be in its decompressor too, ahead of the data."""
    for at in (match.start() for match in re.finditer(re.escape(BOOT['LZ4']), zimage)):
        try:
            return BOOT['lz4'](zimage[at:], 32 << 20)
        except (ValueError, IndexError):
            continue
    return zlib.decompress(zimage[zimage.index(b'\x1f\x8b\x08'):], 31)


def check(image, *, lk2nd=False):
    size, kernel_addr, length, rd_addr, _, _, dt_addr, page = struct.unpack_from('<8I', image, 8)
    if image[:8] != b'ANDROID!' or kernel_addr != 0x80008000 or page != 2048:
        raise ValueError('Unexpected diagnostic header')
    if lk2nd:
        # The msm8909 build sets ABOOT_IGNORE_BOOT_HEADER_ADDRS. Model its
        # actual load locations, independent of the Android header values.
        dt_addr, rd_addr = 0x82500000, 0x82700000
    zsize = struct.unpack_from('<I', image, page + 44)[0]
    zimage = image[page:page+zsize]
    tree = image[page+zsize:page+size]
    rd_off = page + (size + page - 1) // page * page
    initrd = image[rd_off:rd_off+length]
    if len(initrd) != length or not initrd.startswith(b'\x1f\x8b') or tree[:4] != b'\xd0\x0d\xfe\xed':
        raise ValueError('Invalid boot payloads')
    expanded = unpack(zimage)
    # Minimal reset code: r0 is zero at reset, r1 = -1, r2 = FDT, pc = zImage.
    stub = struct.pack('<5I', 0xe3e01000, 0xe59f2000, 0xe59ff000, dt_addr, kernel_addr)
    with tempfile.TemporaryDirectory() as work:
        args = ['qemu-system-arm', '-M', 'vexpress-a15', '-cpu', 'cortex-a15',
                '-m', '512M', '-smp', '1', '-display', 'none', '-nic', 'none',
                '-serial', 'none', '-audio', 'none', '-monitor', 'stdio',
                '-S', '-chardev', 'socket,id=dbg,path=debug.sock,server=on,wait=off',
                '-gdb', 'chardev:dbg']
        parts = [('zImage', kernel_addr, zimage), ('dtb', dt_addr, tree),
                 ('initrd', rd_addr, initrd), ('stub', 0x80000000, stub)]
        for name, addr, data in parts:
            (Path(work) / name).write_bytes(data)
            args += ['-device', f'loader,file={name},addr={addr:#x},force-raw=on']
        args += ['-device', 'loader,addr=0x80000000,cpu-num=0']
        with subprocess.Popen(args, cwd=work, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL) as vm:
            try:
                with socket.socket(socket.AF_UNIX) as sock:
                    sock.settimeout(12)
                    for _ in range(100):
                        if vm.poll() is not None:
                            raise RuntimeError('QEMU exited during start')
                        try:
                            sock.connect(str(Path(work) / 'debug.sock'))
                            break
                        except (FileNotFoundError, ConnectionRefusedError):
                            time.sleep(.02)
                    else:
                        raise RuntimeError('Timed out waiting for QEMU debug socket')

                    def registers():
                        return struct.unpack_from('<16I', bytes.fromhex(command(sock, 'g')))

                    # zImage and Image start at the same address. Step past the
                    # first zImage instruction before watching for the second entry.
                    for _ in range(8):
                        command(sock, 's')
                        if registers()[15] == kernel_addr + 4:
                            break
                    else:
                        raise RuntimeError('Did not enter the ARM decompressor')
                    if command(sock, f'Z1,{kernel_addr:x},4') != 'OK':
                        raise RuntimeError('Unable to set QEMU entry breakpoint')
                    if not command(sock, 'c').startswith(('T05', 'S05')):
                        raise RuntimeError('No kernel entry after decompression')
                    regs = registers()
                    if regs[15] != kernel_addr or regs[2] != dt_addr:
                        raise RuntimeError('Unexpected kernel PC or device tree pointer')
                    dumps = [('Image', kernel_addr, expanded), *parts[1:3]]
                    for name, addr, data in dumps:
                        vm.stdin.write(f'pmemsave {addr:#x} {len(data)} {name}.after\n'.encode())
                    vm.communicate(b'quit\n', timeout=8)
                    for name, addr, data in dumps:
                        observed = (Path(work) / f'{name}.after').read_bytes()
                        if observed != data:
                            raise RuntimeError(f'{name} changed at {addr:#x} during decompression')
                        print(f'{name} verified at {addr:#x} ({len(data)} bytes)')
            finally:
                if vm.poll() is None:
                    vm.kill()


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path)
    parser.add_argument('--lk2nd', action='store_true', help='Use the msm8909 lk2nd address overrides')
    args = parser.parse_args()
    check(args.image.read_bytes(), lk2nd=args.lk2nd)
    print('OPENFLIP_DECOMPRESS_OK')
