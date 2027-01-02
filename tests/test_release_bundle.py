"""Sign and check a tiny release with the real rauc, as GitHub and a PC do it: without root."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
CHECK = """
import runpy, sys
from pathlib import Path
release = runpy.run_path(sys.argv[1])
release['rauc'](sys.argv[3], 'extract', sys.argv[2], sys.argv[4])
"""


class SignTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.dir = Path(folder.name)
        self.prepared, self.out = self.dir / 'prepared', self.dir / 'out'
        keyring = self.dir / 'root/usr/share/openflip'
        for path in (self.prepared, self.out, keyring):
            path.mkdir(parents=True)
        for name, purpose in (('good', 'codeSigning'), ('other', 'codeSigning'), ('web', 'serverAuth')):
            subprocess.run(['openssl', 'req', '-newkey', 'rsa:2048', '-nodes', '-x509', '-days', '2', '-subj', f'/CN={name}',
                            '-addext', 'keyUsage=critical,digitalSignature', '-addext', f'extendedKeyUsage=critical,{purpose}',
                            '-addext', 'basicConstraints=critical,CA:FALSE',
                            '-keyout', self.dir / f'{name}.key', '-out', self.dir / f'{name}.pem'], check=True, capture_output=True)
        self.trust('good')
        (self.prepared / 'boot.img').write_bytes(os.urandom(65536))
        (self.prepared / 'manifest.raucm').write_text(
            '[update]\ncompatible=openflip-nokia-beatles-slots1\nversion=1.2.3-rc.1\nbuild=abc\n\n[bundle]\nformat=verity\n\n'
            '[image.rootfs]\nfilename=root.img\n\n[image.boot]\nfilename=boot.img\n')
        self.bundle = self.out / 'openflip-nokia-beatles-1.2.3-rc.1.raucb'

    def trust(self, name):
        """The system that is released holds this certificate."""
        shutil.copyfile(self.dir / f'{name}.pem', self.dir / 'root/usr/share/openflip/update.pem')
        image = self.prepared / 'root.img'
        subprocess.run(['mksquashfs', self.dir / 'root', image, '-noappend', '-quiet'], check=True, capture_output=True)

    def python(self, *command):
        user = {}
        if os.geteuid() == 0:
            subprocess.run(['chown', '-R', '65534:65534', self.dir], check=True)
            user = {'user': 65534, 'group': 65534, 'extra_groups': []}
        return subprocess.run(['python3', '-B', *command], capture_output=True, text=True, cwd=self.dir, **user)

    def sign(self, name):
        return self.python(ROOT / 'scripts/release-bundle.py', 'sign', self.prepared, self.out,
                           '--cert', self.dir / f'{name}.pem', '--key', self.dir / f'{name}.key')

    def test_sign_check_and_unpack(self):
        done = self.sign('good')
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn('OPENFLIP_BUNDLE_OK 1.2.3-rc.1 abc', done.stdout)
        self.assertNotIn('/var/lib/rauc', done.stderr)    # only root could make it
        self.assertIn(f'release=100200301\nsize={self.bundle.stat().st_size}\n', (self.out / 'openflip-nokia-beatles.txt').read_text())
        done = self.python('-c', CHECK, ROOT / 'scripts/release-bundle.py', self.bundle, self.dir / 'good.pem', self.dir / 'new')
        self.assertEqual(done.returncode, 0, done.stderr)
        for name in ('root.img', 'boot.img'):
            self.assertEqual((self.dir / 'new' / name).read_bytes(), (self.prepared / name).read_bytes())
        done = self.python(ROOT / 'scripts/release-bundle.py', 'verify', self.bundle, '--keyring', self.dir / 'other.pem')
        self.assertNotEqual(done.returncode, 0)

    def test_refuses_another_certificate_or_purpose(self):
        self.assertIn('another certificate', self.sign('other').stderr)
        self.trust('web')
        self.assertIn('unsuitable certificate purpose', self.sign('web').stderr)


if __name__ == '__main__':
    unittest.main()
