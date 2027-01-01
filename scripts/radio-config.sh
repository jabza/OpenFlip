#!/usr/bin/env bash
# Offline ARM config check by default. Explicit builds stay on OPENFLIP_BUILD.
set -euo pipefail
usage() {
    echo "Usage: bash scripts/radio-config.sh [WORK] | --build | --check OUTPUT" >&2
    exit 2
}
root=$(cd "$(dirname "$0")/.." && pwd -P)
export PATH=/usr/local/bin:/usr/bin:/bin
mode=config
target=
case "${1:-}" in
    --build) (( $# == 1 )) || usage; mode=build ;;
    --check) (( $# == 2 )) || usage; mode=check; target=$2 ;;
    -*) usage ;;
    *) (( $# <= 1 )) || usage ;;
esac
if [[ $mode == config ]]; then
    work=$(realpath -e "${1:-${WORK:-$HOME/.cache/openflip}}")
else
    volume=/mnt/wsl/openflip-build
    bash "$root/scripts/check-build-volume.sh"
    work="$volume/work"
    [[ $(realpath -e "$work") == "$work" ]] || exit 1
    export CROSS_COMPILE=arm-linux-gnueabihf-
fi
src="$work/linux-beatles-6.18.71"
prefix="$work/tools/usr"
if [[ -x "$prefix/bin/m4" ]]; then
    triplet=$(gcc -dumpmachine)
    export PATH="$prefix/bin:$PATH" M4="$prefix/bin/m4" BISON_PKGDATADIR="$prefix/share/bison"
    export LD_LIBRARY_PATH="$prefix/lib/$triplet"
    export HOSTCFLAGS="-I$prefix/include -I$prefix/include/$triplet"
    export HOSTLDFLAGS="-L$prefix/lib/$triplet"
fi

# Automatic boot is a property of the MSS driver, not a Kconfig option.
(cd "$src" && sha256sum --quiet -c - <<'SHA'
7a6a6a8805ee0bf2dbb8e6f438606380d6ce354ef5a9426885d581666f3b9a51  Makefile
fecdeb0747c88f818f0d5d39333b948cdf83d9aca11c422253da17f5cc36e6f1  scripts/kconfig/merge_config.sh
0d5ef01099e00300cc39505442022e9f1dc35b32e22d814287be1b3c5f4c7e46  drivers/remoteproc/Kconfig
c1c444d0da8cfe47d9e11a17e49f96840bc4f2123341200e8c59d566d7b5ea8c  drivers/remoteproc/qcom_q6v5_mss.c
5305aacbacc644c46411857dddd4e733bb82302df1410782e92b1fe9e86375a5  drivers/remoteproc/remoteproc_core.c
SHA
)

# Strip inherited output paths, including KCONFIG_* and MAKEFLAGS, before
# invoking Kbuild. Run the merge helper from the private directory too.
python3 -B - "$root" "$work" "$src" "${CROSS_COMPILE:-arm-linux-gnueabihf-}" "$mode" "$target" <<'PY'
from hashlib import sha256
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root, work, src = map(Path, sys.argv[1:4])
cross, mode, target = sys.argv[4:]
volume = work.parent
board = root / 'board/nokia-beatles'
fragment = board / 'radio-6.18.fragment'
check = root / 'scripts/check-config.py'
env = {k: os.environ[k] for k in ('PATH', 'HOME', 'M4', 'BISON_PKGDATADIR', 'LD_LIBRARY_PATH',
                                 'HOSTCFLAGS', 'HOSTLDFLAGS') if k in os.environ}
env.update(LC_ALL='C', PYTHONDONTWRITEBYTECODE='1')


def require(ok, message):
    if not ok:
        raise SystemExit('Radio Kconfig: ' + message)


mss = (src/'drivers/remoteproc/qcom_q6v5_mss.c').read_text()
probe = mss.split('static int q6v5_probe(', 1)[1].split('\n}', 1)[0]
core = (src/'drivers/remoteproc/remoteproc_core.c').read_text()
register = core.split('int rproc_add(struct rproc *rproc)', 1)[1].split('\n}', 1)[0]
require(0 <= probe.find('rproc->auto_boot = false;') < probe.find('ret = rproc_add(rproc);')
        and probe.count('->auto_boot') == 1 and 'rproc_boot(' not in probe
        and 'request_firmware(' not in probe and 'qcom,msm8909-mss-pil' in mss
        and re.search(r'if \(rproc->auto_boot\) \{\s*ret = rproc_trigger_auto_boot\(rproc\);', register),
        'review modem start path')

modules = {
    'drivers/remoteproc': 'QCOM_PIL_INFO QCOM_RPROC_COMMON QCOM_Q6V5_COMMON QCOM_Q6V5_MSS QCOM_SYSMON',
    'drivers/soc/qcom': 'QCOM_MDT_LOADER QCOM_QMI_HELPERS QCOM_RMTFS_MEM',
    'net/qrtr': 'QRTR QRTR_SMD',
    'drivers/net/wwan': 'WWAN RPMSG_WWAN_CTRL QCOM_BAM_DMUX',
}
required = {symbol for group in modules.values() for symbol in group.split()}
builtins = set('MODULES REMOTEPROC ARM_MODULE_PLTS AUXILIARY_BUS EXECMEM STRICT_MODULE_RWX '
               'WANT_DEV_COREDUMP DEV_COREDUMP'.split())


def resolve(request):
    subprocess.run(['make', '-s', '-j2', '-C', src, f'O={out}', 'ARCH=arm',
                    'CROSS_COMPILE=' + cross, 'olddefconfig'], cwd=out, env=env, check=True)
    subprocess.run([sys.executable, '-B', check, request, config], cwd=out, env=env, check=True)
    data = config.read_bytes()
    require(b'# Linux/arm 6.18.71 Kernel Configuration' in data, 'wrong kernel or architecture')
    print(request.name, sha256(data).hexdigest())
    return dict(re.findall(r'^CONFIG_(\w+)=(.+)$', data.decode(), re.MULTILINE))


if mode == 'check':
    stage = Path(target).absolute()
    require(stage.parent == volume and re.fullmatch(r'radio-kernel\.[a-zA-Z0-9]{8}', stage.name)
            and stage.is_dir() and stage.resolve(strict=True) == stage
            and stage.stat().st_dev == volume.stat().st_dev and stage.stat().st_uid == os.getuid(),
            'expected a private radio-kernel output on OPENFLIP_BUILD')

with tempfile.TemporaryDirectory(prefix='radio-config.', dir=work if mode == 'config' else volume) as tmp:
    out = Path(tmp)
    env['TMPDIR'] = tmp
    config = out / '.config'
    base = out / 'parity.request'
    merged = out / 'modem.request'
    base.write_bytes((root/'board/armv7/linux.config').read_bytes() +
                     (board/'linux-6.18.fragment').read_bytes())
    config.write_bytes(base.read_bytes())
    before = resolve(base)
    subprocess.run(['bash', src/'scripts/kconfig/merge_config.sh', '-m', '-O', out, base, fragment],
                   cwd=out, env=env, check=True, stdout=subprocess.DEVNULL)
    merged.write_bytes(config.read_bytes())
    after = resolve(merged)
    radio_config = config.read_bytes()
    env.pop('TMPDIR')

selected = {key for key, value in after.items() if value == 'm'}
require(selected == required, 'unexpected module delta ' + str(sorted(selected ^ required)))
for option in ('ARCH_QCOM OF NET RPMSG QCOM_SMEM QCOM_SMEM_STATE RPMSG_QCOM_SMD QCOM_SMP2P '
               'QCOM_SMSM QCOM_SMD_RPM REGULATOR_QCOM_SMD_RPM QCOM_RPMPD QCOM_SCM MFD_SYSCON '
               'FW_LOADER QCOM_BAM_DMA DMA_ENGINE PM').split():
    require(before.get(option) == after.get(option) == 'y', 'missing built-in ' + option)
expected = {k: 'm' for k in required}
expected.update({k: 'y' for k in builtins})
expected['MODPROBE_PATH'] = '""'
changed = {k: after.get(k) for k in before.keys() | after.keys() if before.get(k) != after.get(k)}
require(changed == expected and not before.keys() & expected.keys(),
        'review changes from parity ' + str(sorted(changed.items())))
print('Added built-ins:', ' '.join(sorted(builtins)))
artifacts = set()
for directory, group in modules.items():
    rules = (src / directory / 'Makefile').read_text()
    objects = []
    for option in group.split():
        names = re.findall(r'^obj-\$\(CONFIG_' + option + r'\)\s*\+=\s*([-\w]+)\.o$', rules, re.M)
        require(len(names) == 1, 'check Kbuild mapping ' + option)
        objects.append(names[0] + '.ko')
        artifacts.add(f'{directory}/{names[0]}.ko')
    print(directory, ' '.join(objects))
print('OPENFLIP_RADIO_CONFIG_OK 13 modular selections, MSS auto_boot=false, kernel modprobe path empty')
if mode == 'config':
    sys.exit(0)

if mode == 'build':
    stage = Path(subprocess.check_output(['mktemp', '-d', str(volume/'radio-kernel.XXXXXXXX')],
                                         text=True, env=env).strip())
    print('RADIO_OUT', stage, flush=True)
    env.update(TMPDIR=str(stage), KBUILD_BUILD_USER='openflip', KBUILD_BUILD_HOST='openflip')
    (stage/'.config').write_bytes(radio_config)
    # Build the kernel's exports before the modules. Never install either.
    for goal in ('zImage', 'modules'):
        log = stage / (goal.lower() + '.log')
        with log.open('xb') as stream:
            result = subprocess.run(['make', '-s', '-j3', '-C', src, f'O={stage}', 'ARCH=arm',
                                     'CROSS_COMPILE=' + cross, goal], cwd=stage, env=env,
                                    stdout=stream, stderr=subprocess.STDOUT)
        require(result.returncode == 0, f'{goal} failed, inspect {log}')


def artifact(name):
    path = stage / name
    require(path.is_file() and path.resolve(strict=True) == path and path.stat().st_size,
            'invalid artifact ' + name)
    return path


def check_elf(path, kind):
    with path.open('rb') as stream:
        header = stream.read(20)
    require(header[:6] == b'\x7fELF\x01\x01' and header[16:20] == bytes([kind, 0, 40, 0]),
            'wrong ARM ELF type ' + path.name)


def checksum(path):
    digest = sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1 << 20), b''):
            digest.update(block)
    return digest.hexdigest()


require(artifact('.config').read_bytes() == radio_config, 'build configuration changed')
release = artifact('include/config/kernel.release').read_text().strip()
require(release == '6.18.71-openflip', 'wrong build release')
image = artifact('arch/arm/boot/zImage')
with image.open('rb') as stream:
    require(stream.read(40)[36:40] == bytes.fromhex('18286f01'), 'missing ARM zImage magic')
check_elf(artifact('vmlinux'), 2)
found = {file.relative_to(stage).as_posix() for file in stage.rglob('*.ko')}
order = artifact('modules.order').read_text().splitlines()
require(found == artifacts and len(order) == len(artifacts)
        and {str(Path(item).with_suffix('.ko')) for item in order} == artifacts,
        'unexpected or missing kernel modules')
exports = {}
for line in artifact('Module.symvers').read_text().splitlines():
    _, symbol, owner, *_ = line.split()
    exports[symbol] = owner
require('vmlinux' in exports.values(), 'missing kernel exports')
names = {Path(path).stem.replace('-', '_') for path in artifacts}
total = 0
for name in sorted(artifacts):
    path = artifact(name)
    check_elf(path, 1)
    total += path.stat().st_size
    info = subprocess.check_output([cross+'readelf', '-p', '.modinfo', path], text=True, env=env)
    meta = dict(re.findall(r'\]\s+(name|vermagic|depends)=([^\n]*)', info))
    require(meta.get('name') == path.stem.replace('-', '_') and 'depends' in meta
            and meta.get('vermagic', '').strip() == release + ' SMP ARMv7 p2v8',
            'wrong module ABI ' + name)
    deps = set(meta['depends'].strip().replace('-', '_').split(',')) - {''}
    require(deps <= names, 'module dependency outside set ' + name)
    undefined = subprocess.check_output([cross+'nm', '-u', '-P', path], text=True, env=env)
    symbols = re.findall(r'^(\S+) U\b', undefined, re.M)
    require(symbols, 'missing module imports ' + name)
    for symbol in symbols:
        if symbol in ('__this_module', '_GLOBAL_OFFSET_TABLE_'):
            continue  # same linker exceptions as Linux scripts/mod/modpost.c
        owner = exports.get(symbol)
        require(owner == 'vmlinux' or (owner and owner+'.ko' in artifacts
                and Path(owner).name.replace('-', '_') in deps), f'{name} unresolved {symbol}')

files = artifacts | {'.config', 'include/config/kernel.release', 'arch/arm/boot/zImage',
                     'vmlinux', 'Module.symvers', 'modules.order'}
manifest = ''.join(f'{checksum(artifact(name))}  {name}\n' for name in sorted(files))
if mode == 'build':
    with (stage/'SHA256SUMS').open('x') as stream:
        stream.write(manifest)
require(artifact('SHA256SUMS').read_text() == manifest, 'artifact checksums changed')
print(f'OPENFLIP_RADIO_BUILD_OK {release} zImage={image.stat().st_size} '
      f'modules={len(found)} module_bytes={total} unresolved=0')
PY
