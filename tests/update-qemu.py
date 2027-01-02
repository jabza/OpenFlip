"""Install, interrupt, reject and roll back real updates in QEMU.

usage: python3 tests/update-qemu.py WORK [scenario ...]

WORK is a build directory with the kernel and Buildroot output. The kernel,
RAUC, curl over TLS, systemd, the units and the loader's slot code are the real
ones. The host runs the loader code before each start. The release server, keys,
disk and health check are made for this run, and the minutes of a trial are
shortened. Nothing here opens a real device.

QEMU has no PM8916, so the watchdog's restart is not tested. A cut kills QEMU,
which keeps every write that the kernel has sent to the disk.
"""
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
import ctypes
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import os
from pathlib import Path
import queue
import runpy
import shutil
import signal
import ssl
import struct
import subprocess
import sys
import tempfile
import threading
import time
import traceback

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
import slot_store as sim
import test_loader_slot
bundle = runpy.run_path(str(ROOT / 'scripts/release-bundle.py'))
stage = runpy.run_path(str(ROOT / 'scripts/stage-update.py'))

LIBC = ctypes.CDLL(None)
CERT = ('-newkey', 'rsa:3072', '-nodes', '-x509', '-days', '30', '-subj')
SIGNER = ('-addext', 'keyUsage=critical,digitalSignature', '-addext', 'extendedKeyUsage=critical,codeSigning',
          '-addext', 'basicConstraints=critical,CA:FALSE')
SHELL = '''[Unit]
Description=Test console
DefaultDependencies=no
After=openflip-slots.service dbus.socket
[Service]
ExecStart=/bin/sh -c 'echo TEST_CONSOLE; exec sh'
StandardInput=tty-force
StandardOutput=tty
StandardError=tty
TTYPath=/dev/ttyAMA0
'''
NETWORK = '''[Unit]
DefaultDependencies=no
[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/sbin/ifconfig lo 127.0.0.1 up
ExecStart=/sbin/ifconfig eth0 10.0.2.15 up
ExecStart=/sbin/route add default gw 10.0.2.2
'''
HEALTH = '''[Unit]
Description=Healthy phone
Requires=test-health.service
After=test-health.service
'''


def run(*args, **options):
    return subprocess.run([str(arg) for arg in args], check=True, **options)


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


class Build:
    """Shared, read-only inputs: one root tree, keys and several releases."""

    def __init__(self, work, directory):
        self.work, self.dir = work, directory
        self.output = work / 'rootfs'
        self.lock, self.phones = threading.Lock(), []
        self.loader = test_loader_slot.compile_loader(self.sub('loader'))
        for name, extra in (('good', SIGNER), ('other', SIGNER),
                            ('tls', ('-addext', 'subjectAltName=IP:10.0.2.100'))):
            run('openssl', 'req', *CERT, f'/CN=OpenFlip test {name}', *extra, '-keyout', directory / f'{name}.key',
                '-out', directory / f'{name}.pem', capture_output=True)
        self.tree = self.root_tree()

    def sub(self, name):
        path = self.dir / name
        path.mkdir()
        return path

    # Long enough to switch off during a trial, short enough for a test.
    TRIAL = {'openflip-confirm.service': '[Service]\nExecStart=\nExecStart=/usr/bin/openflip-slot confirm 15\n',
             'openflip-trial.timer': '[Timer]\nOnBootSec=\nOnBootSec=100s\n'}
    ANYWHERE = '[Service]\nEnvironment=OPENFLIP_UPDATE_ANYWHERE=1\n'

    def root_tree(self):
        tree = self.dir / 'root'
        # The image, not the target directory: only the image has all accounts.
        run('unsquashfs', '-quiet', '-no-progress', '-d', tree, self.output / 'images/rootfs.squashfs')
        stage['stage'](self.output, tree, self.dir / 'good.pem', ('-DRELEASES="https://10.0.2.100/releases"',))
        update = ROOT / 'native/update'
        run(self.output / 'host/bin/arm-linux-gcc', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-Os', '-I', update,
            ROOT / 'tests/update-client.c', update / 'client.c', update / 'label.c',
            ROOT / 'native/lang.c', ROOT / 'native/lang-words.c', '-lsystemd', '-o', tree / 'usr/bin/update-client')
        certificates = tree / 'etc/ssl/certs/ca-certificates.crt'
        certificates.write_text(certificates.read_text() + (self.dir / 'tls.pem').read_text())
        units = tree / stage['UNITS']
        write(units / 'test-shell.service', SHELL)
        write(units / 'test-network.service', NETWORK)
        write(units / 'openflip-health.target', HEALTH)
        for name, text in (*self.TRIAL.items(), ('openflip-update.service', self.ANYWHERE),
                           ('openflip-update-check.service', self.ANYWHERE)):
            write(units / f'{name}.d/test.conf', text)
        # The tests start the check themselves, not at some full hour.
        (units / 'timers.target.wants/openflip-update-check.timer').unlink()
        for name in ('test-shell.service', 'test-network.service'):
            (units / 'multi-user.target.wants' / name).symlink_to(f'../{name}')
        for name in ('openflip-smoke.service', 'openflip-hardware.service', 'serial-getty@.service'):
            unit = tree / 'etc/systemd/system' / name
            unit.unlink(missing_ok=True)
            unit.symlink_to('/dev/null')
        # Started on request, as in the phone's own root.
        for link in tree.glob('etc/systemd/system/*.wants/rauc.service'):
            link.unlink()
        fstab = (tree / 'etc/fstab').read_text().splitlines()
        (tree / 'etc/fstab').write_text('\n'.join(line for line in fstab if '/var' not in line and
                                                  not line.startswith('/dev/root')) + '\n')
        return tree

    def prepared(self, version, *, healthy=True, panic=False, mounts=True):
        """release-bundle.py prepare, from a root that knows its version."""
        out = self.dir / f'prepared-{version}'
        with self.lock:
            if out.exists():
                return out
            source = self.sub(f'source-{version}')
            (self.tree / 'etc/os-release').unlink(missing_ok=True)
            write(self.tree / 'etc/os-release', f'ID=openflip\nVERSION_ID={version}\n')
            write(self.tree / stage['UNITS'] / 'test-health.service',
                  '[Service]\nType=oneshot\nRemainAfterExit=yes\nExecStart=/bin/' +
                  ('true' if healthy else 'false') + '\n')
            fstab = self.tree / 'etc/fstab'
            good = fstab.read_text()
            if not mounts:
                fstab.write_text(good + '/dev/none /mnt ext4 x-systemd.device-timeout=3s 0 0\n')
            run('mksquashfs', self.tree, source / 'root.squashfs', '-noappend', '-no-progress', '-quiet',
                '-no-xattrs', '-all-root', '-comp', 'gzip', '-Xcompression-level', '1', stdout=subprocess.DEVNULL)
            fstab.write_text(good)
            kernel = self.work / 'kernel'
            shutil.copyfile(kernel / 'arch/arm/boot/zImage', source / 'zImage')
            shutil.copyfile(kernel / 'System.map', source / 'System.map')
            initramfs = source / 'initramfs'
            for name in ('dev', 'proc', 'sys', 'root'):
                (initramfs / name).mkdir(parents=True)
            boot = ROOT / 'native/boot'
            run('arm-linux-gnueabihf-gcc', '-std=gnu11', '-D_FILE_OFFSET_BITS=64', '-Wall', '-Wextra', '-Werror',
                '-Os', '-static', '-s', *(['-DPANIC'] if panic else []), '-I', boot, ROOT / 'tests/update-init.c',
                boot / 'slot-root.c', '-o', initramfs / 'init')
            archive = run('cpio', '-o', '-H', 'newc', '--owner=0:0', '--quiet', cwd=initramfs,
                          input='\n'.join(('.', 'dev', 'proc', 'sys', 'root', 'init')).encode(), capture_output=True)
            (source / 'initramfs.gz').write_bytes(run('gzip', '-n', input=archive.stdout, capture_output=True).stdout)
            run('qemu-system-arm', '-M', f'virt,dumpdtb={source}/board.dtb', '-cpu', 'cortex-a7', '-display', 'none',
                capture_output=True)
            tree = (source / 'board.dtb').read_bytes()   # QEMU pads it to 1 MiB
            run('dtc', '-I', 'dtb', '-O', 'dtb', '-o', source / 'board.dtb', '-', input=tree, capture_output=True)
            write(source / 'build.json', '{"commit": "%s", "cmdline": "console=ttyAMA0 panic=1 rdinit=/init ro TERM=dumb"}'
                  % sha256(version.encode()).hexdigest()[:40])
            bundle['prepare'](source, out, version)
        return out

    def signed(self, version, *, key='good', compatible=None, **options):
        prepared = self.prepared(version, **options)
        out = self.dir / f'signed-{version}-{key}-{bool(compatible)}'
        with self.lock:
            if not out.exists():
                out.mkdir()
                if compatible or key != 'good':   # the release tool would refuse
                    copy = self.dir / f'other-{version}-{key}'
                    shutil.copytree(prepared, copy)
                    text = (copy / 'manifest.raucm').read_text()
                    (copy / 'manifest.raucm').write_text(
                        text.replace(bundle['COMPATIBLE'], compatible or bundle['COMPATIBLE']))
                    run('rauc', f'--cert={self.dir}/{key}.pem', f'--key={self.dir}/{key}.key', 'bundle', copy,
                        out / bundle['bundle_name'](version), capture_output=True)
                else:
                    bundle['sign'](prepared, out, self.dir / f'{key}.pem', self.dir / f'{key}.key')
        return (out / bundle['bundle_name'](version)).read_bytes()


class Server(ThreadingHTTPServer):
    """GitHub's URLs, its redirect to a storage host, and ranges."""

    def __init__(self, build):
        super().__init__(('127.0.0.1', 0), Handler)
        self.files, self.resumed, self.pause, self.sent = {}, 0, 0, []
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(build.dir / 'tls.pem', build.dir / 'tls.key')
        self.socket = context.wrap_socket(self.socket, server_side=True, do_handshake_on_connect=False)
        threading.Thread(target=self.serve_forever, daemon=True).start()

    def handle_error(self, request, address):
        pass   # a phone that lost power


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        if self.path.startswith('/releases/'):
            self.send_response(302)
            self.send_header('Location', 'https://10.0.2.100/storage/' + self.path.rsplit('/', 1)[1])
            self.end_headers()
            return
        data = self.server.files.get(self.path.removeprefix('/storage/'))
        if data is None:
            self.send_error(404)
            return
        self.server.sent.append(self.path.removeprefix('/storage/'))
        start = int((self.headers.get('Range') or 'bytes=0-')[6:].split('-')[0])
        self.send_response(206 if start else 200)
        if start:
            self.send_header('Content-Range', f'bytes {start}-{len(data)-1}/{len(data)}')
            self.server.resumed = start
        self.send_header('Content-Length', str(len(data) - start))
        self.end_headers()
        for at in range(start, len(data), 1 << 20):
            self.wfile.write(data[at:at + (1 << 20)])
            time.sleep(self.server.pause)


class Phone:
    """One disk with the factory partition map, and the emulator around it."""

    def __init__(self, build, name):
        self.build, self.name, self.server = build, name, Server(build)
        self.dir = build.sub(f'phone-{name}')
        self.disk = self.dir / 'disk'
        first, last = sim.synthetic_gpt()
        with self.disk.open('wb') as f:
            f.write(first)
            f.truncate(sim.DISK_BYTES)
            f.seek(sim.DISK_BYTES - len(last))
            f.write(last)
        base, size = sim.PARTITIONS['userdata']
        run('mkfs.ext4', '-q', '-F', '-b', '4096', '-E', f'offset={base},lazy_itable_init=1', self.disk, size // 4096,
            stderr=subprocess.DEVNULL)
        self.qemu = None
        build.phones.append(self)
        self.log = self.dir / 'console.log'

    def provision(self, version, **options):
        prepared = self.build.prepared(version, **options)
        entry = [bundle['release_number'](version)]
        data = [(prepared / name).read_bytes() for name in ('boot.img', 'root.img')]
        with self.disk.open('r+b') as f:
            for kind, blob in zip(('boot', 'root'), data):
                f.seek(sim.address(kind, 0, 0, len(blob)))
                f.write(blob)
            entry += [*map(len, data), *(sha256(blob).digest() for blob in data)]
            raw = sim.State(1, entry[0], 0, sim.ABSENT, 0, (tuple(entry), None)).encode()
            for copy in (0, 1):
                f.seek(sim.address('state', copy, 0, 512))
                f.write(raw)

    def publish(self, version, data):
        """Put one release on the server as the newest one."""
        files = self.server.files
        files['openflip-nokia-beatles.txt'] = (
            f'version={version}\nrelease={bundle["release_number"](version)}\nsize={len(data)}\n'
            f'sha256={sha256(data).hexdigest()}\n').encode()
        files[bundle['bundle_name'](version)] = data

    def start(self):
        """Let the loader choose, then start exactly the image it chose."""
        self.stop()
        offsets = [sim.PARTITIONS[name][0] for name in ('system', 'cache')]
        choice = run(self.build.loader, self.disk, *offsets, 200 * sim.MIB, 0, 0, 0, capture_output=True,
                     text=True).stdout
        offset, words = choice.split(' ', 1)
        with self.disk.open('rb') as f:
            f.seek(int(offset))
            header = f.read(2048)
            payload, _, ramdisk = struct.unpack_from('<3I', header, 8)
            kernel = f.read(payload + -payload % 2048)
            (self.dir / 'initrd').write_bytes(f.read(ramdisk))
        (self.dir / 'kernel').write_bytes(kernel[:struct.unpack_from('<I', kernel, 0x2c)[0]])
        cmdline = header[64:576].split(b'\0')[0].decode() + ' ' + words
        self.slot = dict(word.split('=') for word in words.split())['openflip.slot']
        self.trial = 'openflip.trial=' in words
        self.qemu = subprocess.Popen(
            ['qemu-system-arm', '-M', 'virt', '-cpu', 'cortex-a7', '-smp', '2', '-m', '512M', '-nographic',
             '-monitor', 'none', '-no-reboot', '-kernel', self.dir / 'kernel', '-initrd', self.dir / 'initrd',
             '-append', cmdline, '-drive', f'file={self.disk},format=raw,if=none,id=emmc',
             '-device', 'virtio-blk-device,drive=emmc', '-netdev',
             f'user,id=net,guestfwd=tcp:10.0.2.100:443-cmd:nc 127.0.0.1 {self.server.server_address[1]}',
             '-device', 'virtio-net-device,netdev=net', '-device', 'virtio-rng-device'],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            preexec_fn=lambda: LIBC.prctl(1, signal.SIGKILL))   # never outlive this test
        self.lines = queue.Queue()
        threading.Thread(target=self.read, args=(self.qemu,), daemon=True).start()
        return self.slot

    def read(self, qemu):
        with self.log.open('ab') as log:
            for line in qemu.stdout:
                log.write(line)
                log.flush()
                self.lines.put(line.decode(errors='replace').rstrip())
        self.lines.put(None)

    def stop(self):
        """Cut the power."""
        if self.qemu:
            self.qemu.kill()
            self.qemu.wait()
            self.qemu = None

    def wait_exit(self, seconds=150):
        self.qemu.wait(seconds)
        self.qemu = None

    def expect(self, text, seconds=120):
        end = time.monotonic() + seconds
        while True:
            try:
                line = self.lines.get(timeout=max(0.1, end - time.monotonic()))
            except queue.Empty:
                line = None
            if line is None:
                raise SystemExit(f'{self.name}: no {text!r}\n' + self.log.read_text(errors='replace')[-3000:])
            if text in line:
                return line

    def shell(self, command, seconds=60):
        # The console echoes input, so the marker is split where it is typed.
        self.qemu.stdin.write(f'{command}; echo DO""NE=$?\n'.encode())
        self.qemu.stdin.flush()
        lines = []
        end = time.monotonic() + seconds
        while True:
            try:
                line = self.lines.get(timeout=max(0.1, end - time.monotonic()))
            except queue.Empty:
                line = None
            if line is None:
                raise SystemExit(f'{self.name}: {command} did not finish\n' +
                                 self.log.read_text(errors='replace')[-3000:])
            if line.startswith('DONE='):
                return '\n'.join(lines)
            lines.append(line)

    def ready(self):
        self.expect('OPENFLIP_UPDATE_ROOT')
        self.expect('TEST_CONSOLE')   # input before this is lost
        self.shell('until [ -e /run/openflip/slots/state ]; do sleep 1; done', 120)
        self.shell('echo 1 > /proc/sys/kernel/printk')

    def status(self):
        text = self.shell('openflip-slot status')
        return dict(line.split('=') for line in text.splitlines() if line.count('=') == 1 and ' ' not in line)

    def update(self, method):
        """state, current, available, progress, problem, automatic, label, what OK does"""
        text = self.shell(f'update-client {method}')
        line = next((line for line in text.splitlines() if line.startswith('UPDATE|')), None)
        if not line:
            raise SystemExit(f'{self.name}: {method}: {text}')
        state, current, available, progress, *rest = line.split('|')[1:]
        return state, current, available, int(progress), *rest

    def until(self, wanted, seconds=180):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            seen = self.update('GetStatus')
            if seen[0] == wanted:
                return seen
            if seen[4]:
                break
            time.sleep(1)
        raise SystemExit(f'{self.name}: {seen}, expected {wanted}\n' + self.shell('journalctl --no-pager -b -n 40'))

    def check_alone(self, *, forget=True):
        """What the timer does, with the last look long ago."""
        if forget:
            self.shell('rm -f /var/lib/openflip-update/fetch/index')
        self.shell('systemctl start openflip-update-check.service')

    def journal(self):
        """What RAUC and the updater logged since the last call."""
        text = self.shell('journalctl --no-pager -q -b -o cat -u rauc -u openflip-update --cursor-file=/run/cursor')
        return text.split('\n', 1)[-1]   # without the typed command


def good(build):
    """An update is fetched, started, confirmed and survives a power cut."""
    phone = Phone(build, 'good')
    phone.provision('1.0.0')
    assert phone.start() == 'a' and not phone.trial
    phone.ready()
    assert phone.update('GetStatus')[:2] == ('idle', '1.0.0')
    data = build.signed('1.0.1')
    phone.publish('1.0.1', data)
    phone.server.pause = 0.5
    phone.update('Check')
    assert phone.until('available')[2] == '1.0.1'
    phone.update('Install')
    phone.until('downloading')
    while not phone.update('GetStatus')[3]:
        time.sleep(1)
    phone.shell('sync')   # as ext4 does by itself within half a minute
    assert phone.start() == 'a', 'power cut during the download'
    phone.server.pause = 0
    phone.ready()
    phone.update('Check')
    phone.until('available')
    phone.update('Install')
    phone.until('ready')
    assert 0 < phone.server.resumed < len(data), 'the download did not continue'
    status = phone.status()
    assert (status['confirmed'], status['pending'], status['attempts']) == ('a', 'b', '2'), status
    phone.update('Restart')
    phone.wait_exit()
    assert phone.start() == 'b' and phone.trial
    phone.ready()
    assert phone.status()['trial'] == '1'
    phone.shell('systemctl --no-block poweroff')
    phone.expect('reboot: Power down')   # switching off must not turn into a restart
    phone.wait_exit()
    assert phone.start() == 'b' and phone.trial
    phone.ready()
    assert phone.update('GetStatus')[0] == 'trial'
    # Only the updater's own signal can end this wait.
    phone.shell('dbus-monitor --system "interface=org.openflip.Update1,member=Changed" | '
                '(grep -q "uint32 0"; killall dbus-monitor)', 90)
    assert phone.status()['confirmed'] == 'b' and phone.status()['trial'] == '0'
    assert phone.update('GetStatus')[:2] == ('idle', '1.0.1')
    time.sleep(100)   # past the trial's time limit
    assert phone.status()['running'] == 'b'
    assert phone.start() == 'b' and not phone.trial
    phone.ready()
    assert phone.status()['pending'] == '-'
    phone.stop()


def rejected(build):
    """Bad bundles never reach the boot records. The next good one still works."""
    phone = Phone(build, 'rejected')
    phone.provision('1.0.0')
    good = build.signed('1.0.1')
    changed = bytearray(good)
    changed[len(good) // 2] ^= 1
    cases = {
        'changed': (bytes(changed), 'Input/output error'),
        'cut short': (good[:len(good) // 2], 'refused the bundle'),
        'wrong key': (build.signed('1.0.1', key='other'), 'signature verification failed'),
        'other phone': (build.signed('1.0.1', compatible='another-phone'), 'Compatible mismatch'),
        'old release': (build.signed('1.0.0'), 'not newer than every release tried before'),
    }
    phone.start()
    phone.ready()
    # Other accounts can't confirm a trial or drop an update through RAUC.
    answer = phone.shell('su -s /bin/sh www-data -c "busctl call de.pengutronix.rauc / '
                         'de.pengutronix.rauc.Installer Mark ss good booted"')
    assert 'denied' in answer, answer
    assert 'RuntimeWatchdogUSec=1min' in phone.shell('systemctl --no-pager show -p RuntimeWatchdogUSec')
    for name, (data, reason) in cases.items():
        phone.publish('1.0.1', data)
        phone.update('Check')
        phone.until('available')
        phone.update('Install')
        end = time.monotonic() + 180
        while (seen := phone.update('GetStatus'))[4] != 'bundle':
            assert time.monotonic() < end and seen[0] in ('downloading', 'installing', 'available'), (name, seen)
            time.sleep(1)
        journal = phone.journal()
        assert reason in journal, f'{name} was rejected for another reason:\n{journal}'
        status = phone.status()
        assert (status['confirmed'], status['pending'], status['highest']) == ('a', '-', '100000099'), (name, status)
        sent = len(phone.server.sent)
        phone.check_alone()
        while phone.update('GetStatus')[0] == 'checking':
            time.sleep(1)
        assert phone.update('GetStatus')[0] == 'available'
        assert phone.server.sent[sent:] == ['openflip-nokia-beatles.txt'], f'{name} was fetched again'
        print(f'  rejected: {name}', flush=True)
    phone.publish('1.0.1', good)
    phone.update('Check')
    phone.until('available')
    phone.update('Install')
    phone.until('ready')
    phone.stop()
    assert phone.start() == 'b' and phone.trial
    phone.stop()


def install(phone, version, **options):
    phone.publish(version, phone.build.signed(version, **options))
    phone.update('Check')
    phone.until('available')
    phone.update('Install')
    phone.until('ready')


def returns(phone, version):
    """After a failed trial the old release runs, says so and offers the next."""
    assert phone.start() == 'a' and not phone.trial
    phone.ready()
    assert phone.update('GetStatus')[:3] == ('rolled-back', '1.0.0', version)
    phone.update('Check')
    assert phone.until('rolled-back')[2] == version, 'the failed release was offered again'


def unhealthy(build):
    """A release that starts but never becomes healthy gets two tries."""
    phone = Phone(build, 'unhealthy')
    phone.provision('1.0.0')
    phone.start()
    phone.ready()
    install(phone, '1.0.2', healthy=False)
    phone.update('Restart')
    phone.wait_exit()
    for _ in range(2):
        assert phone.start() == 'b' and phone.trial
        phone.wait_exit(240)
    returns(phone, '1.0.2')
    phone.publish('1.0.3', build.signed('1.0.3'))
    phone.check_alone(forget=False)
    assert phone.update('GetStatus')[0] == 'rolled-back', 'looked again within a day'
    phone.check_alone()
    phone.until('ready')
    phone.stop()
    assert phone.start() == 'b' and phone.trial
    phone.ready()
    phone.shell('until openflip-slot status | grep -q confirmed=b; do sleep 1; done', 90)
    phone.stop()


def emergency(build):
    """A trial stuck before its health check restarts too. A confirmed system never does."""
    phone = Phone(build, 'emergency')
    phone.provision('1.0.6', healthy=False)
    assert phone.start() == 'a' and not phone.trial
    phone.ready()
    install(phone, '1.0.7', mounts=False)
    time.sleep(100)
    assert phone.status()['running'] == 'a'
    phone.update('Restart')
    phone.wait_exit()
    for _ in range(2):
        assert phone.start() == 'b' and phone.trial
        phone.expect('emergency')
        phone.wait_exit(240)
    assert phone.start() == 'a' and not phone.trial
    phone.stop()


def panics(build):
    """A kernel panic and a damaged root both lead back to the old release."""
    phone = Phone(build, 'panics')
    phone.provision('1.0.0')
    phone.start()
    phone.ready()
    install(phone, '1.0.4', panic=True)
    phone.stop()
    for _ in range(2):
        assert phone.start() == 'b' and phone.trial
        phone.expect('OPENFLIP_UPDATE_PANIC')
        phone.wait_exit()
    returns(phone, '1.0.4')
    install(phone, '1.0.5')
    phone.stop()
    with phone.disk.open('r+b') as f:   # all but the superblock
        f.seek(sim.address('root', 1, 4096, 8 << 20))
        f.write(os.urandom(8 << 20))
    for _ in range(2):
        assert phone.start() == 'b' and phone.trial
        phone.wait_exit()
    returns(phone, '1.0.5')
    phone.stop()


def cuts(build):
    """Power cuts at many points of an installation always leave a system."""
    phone = Phone(build, 'cuts')
    phone.provision('1.0.0')
    phone.publish('1.0.1', build.signed('1.0.1'))
    phone.start()
    for delay in (0.5, 2, 4, 6, 8, 11, 15, 20):
        phone.ready()
        if phone.update('GetStatus')[0] != 'available':
            phone.update('Check')
            phone.until('available')
        phone.update('Install')
        time.sleep(delay)
        slot = phone.start()
        print(f'  cut after {delay} s: slot {slot}', flush=True)
        if slot == 'b':
            assert phone.trial
            break
    assert slot == 'b', 'no cut was late enough'
    phone.ready()
    phone.stop()


SCENARIOS = {f.__name__: f for f in (good, rejected, unhealthy, emergency, panics, cuts)}


def main():
    if len(sys.argv) < 2 or not set(sys.argv[2:]) <= set(SCENARIOS):
        raise SystemExit(f'{__doc__}\nScenarios: {", ".join(SCENARIOS)}')
    names = sys.argv[2:] or list(SCENARIOS)
    with tempfile.TemporaryDirectory(prefix='openflip-update-') as directory:
        build = Build(Path(sys.argv[1]).resolve(strict=True), Path(directory))

        def scenario(name):
            start = time.monotonic()
            try:
                SCENARIOS[name](build)
            except BaseException as error:
                log = build.dir / f'phone-{name}/console.log'
                tail = log.read_text(errors='replace')[-3000:] if log.exists() else ''
                return f'FAILED {name}: {error!r}\n{traceback.format_exc()}\n{tail}'
            print(f'passed {name} in {time.monotonic() - start:.0f} s', flush=True)

        with ThreadPoolExecutor(max(1, (os.cpu_count() or 2) // 2)) as pool:
            failures = [text for text in pool.map(scenario, names) if text]
        for phone in build.phones:
            phone.stop()
        if failures:
            raise SystemExit('\n\n'.join(failures))
    print('OPENFLIP_UPDATE_TESTS_OK ' + ' '.join(names))


if __name__ == '__main__':
    main()
