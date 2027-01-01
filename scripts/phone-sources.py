"""Pin the nokia-beatles probe inputs. Never run downloaded installers."""
from pathlib import Path
import hashlib
import subprocess
import sys
import tarfile

cache = Path(sys.argv[1]).resolve()
cache.mkdir(parents=True, exist_ok=True)
pinned = Path(__file__).resolve().parents[1] / 'board/nokia-beatles/inputs.sha256'
revision = '8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5'
base = 'https://code.luxferre.top/luxferre/bananarchy/raw/commit/' + revision
kernel = 'prebuilt/kernel-6.12.1-msm8916'
device = 'devices/nokia-beatles'
package = 'linux-postmarketos-qcom-msm8916-6.12.1-r5.apk'
package_sha = 'e00664a98ca6202a9b623eaba45f4f2ee4f5f46b6350ff0f399f7320ac94d06d'
pm = 'https://mirror.nura.eco/postmarketos/v26.06/armv7/' + package
module_dir = {
    'drm_mipi_dbi': 'drm', 'panel-mipi-dbi': 'drm',
    'mux-core': 'mux', 'mux-gpio': 'mux', 'spi-mux': 'spi',
    'pm8916_bms_vm': 'power', 'pm8916_lbc': 'power',
}


def check(path, expected):
    if hashlib.sha256(path.read_bytes()).hexdigest() != expected:
        sys.exit(f'Checksum mismatch for {path.name}')


def fetch(path, url, expected):
    if not path.exists():
        temp = path.with_suffix('.part')
        subprocess.run(['curl', '-fsSL', '--retry', '3', '-o', temp, url], check=True)
        check(temp, expected)
        temp.replace(path)
    check(path, expected)


# This APK digest was checked against the v26.06 signed armv7 index and
# package datahash. The individual decompressed files are also hash-locked.
(cache / 'keyboard').mkdir(exist_ok=True)
apk = cache / 'keyboard' / package
fetch(apk, pm, package_sha)
for row in pinned.read_text().splitlines():
    sha, filename = row.split()
    dest = cache / filename
    if filename.startswith('keyboard/'):
        if not dest.exists():
            # APK v2 uses concatenated gzip streams. Ignore intervening tar EOFs.
            with tarfile.open(apk, 'r:gz', ignore_zeros=True) as tar:
                matches = [m for m in tar if m.isfile() and
                           m.name.startswith('lib/modules/6.12.1-msm8916/kernel/') and
                           m.name.endswith('/' + dest.name + '.zst')]
                if len(matches) != 1:
                    sys.exit('Missing or ambiguous module ' + filename)
                data = tar.extractfile(matches[0]).read()
            try:
                from compression import zstd
                content = zstd.decompress(data)
            except ImportError:
                content = subprocess.check_output(['zstd', '-dc'], input=data)
            if hashlib.sha256(content).hexdigest() != sha:
                sys.exit('Unexpected module ' + filename)
            dest.write_bytes(content)
        check(dest, sha)
    else:
        directory = device if dest.suffix in ('.dtb', '.bin') else kernel
        if dest.suffix == '.ko':
            directory += '/' + module_dir[dest.stem]
        fetch(dest, f'{base}/{directory}/{filename}', sha)
    if dest.suffix == '.ko':
        metadata = dest.read_bytes()
        if b'vermagic=6.12.1-msm8916 SMP preempt mod_unload ARMv7 p2v8 ' not in metadata:
            sys.exit('Unexpected module ABI ' + filename)
print('Verified Bananarchy board files and matching ARMv7 modules')
