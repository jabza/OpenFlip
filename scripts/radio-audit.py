"""Offline TA-1168 radio audit. Read only the public kernel, board and config inputs."""
import argparse
from hashlib import sha256
from pathlib import Path
import re
import struct

ROOT = Path(__file__).resolve().parents[1]
KERNEL_SHA = 'cd5076e64e7826599ea2ca2d96d768e2c43d462a66b6d5c9a6ab6c57f757fc03'
REFERENCE_SHA = '6f4712f936ffbc03b5d71d9723d5687fd77f18e936fc9e7cc54d2064a4f19150'
FILES = """Makefile
drivers/regulator/qcom_smd-regulator.c
drivers/regulator/Kconfig
drivers/remoteproc/Kconfig
drivers/remoteproc/qcom_q6v5_mss.c
drivers/soc/qcom/Kconfig
drivers/soc/qcom/rmtfs_mem.c
drivers/soc/qcom/apr.c
drivers/soc/qcom/qcom_pd_mapper.c
drivers/net/wwan/Kconfig
drivers/net/wwan/qcom_bam_dmux.c
net/qrtr/Kconfig
net/qrtr/smd.c
sound/soc/qcom/Kconfig
sound/soc/qcom/Makefile
sound/soc/qcom/apq8016_sbc.c
sound/soc/qcom/common.c
sound/soc/qcom/qdsp6/Makefile
sound/soc/codecs/Kconfig
sound/soc/codecs/msm8916-wcd-analog.c
sound/soc/codecs/msm8916-wcd-digital.c
include/dt-bindings/sound/qcom,q6dsp-lpass-ports.h""".splitlines()


def require(ok, message):
    if not ok:
        raise ValueError(message)


def pinned(file, digest):
    data = file.read_bytes()
    require(sha256(data).hexdigest() == digest, f'Changed input {file.name}')
    return data


def sources(tree):
    paths = set(FILES)
    for pattern in ('sound/soc/qcom/qdsp6/*.c', 'sound/soc/qcom/qdsp6/*.h',
                    'include/dt-bindings/sound/qcom,q6voice.h'):
        paths.update(path.relative_to(tree).as_posix() for path in tree.glob(pattern))
    files = {}
    digest = sha256()
    for name in sorted(paths):
        data = (tree / name).read_bytes()
        digest.update(name.encode('ascii') + b'\0' + sha256(data).digest())
        files[name] = data.decode('utf-8')
    return files, digest.hexdigest()


def nodes(blob):
    """Decode properties of the already hash-checked board FDT."""
    magic, size, pos, strings = struct.unpack_from('>4I', blob)
    require(magic == 0xd00dfeed and size <= len(blob), 'Invalid DTB header')
    tree, stack = {}, []
    while pos < size:
        token, = struct.unpack_from('>I', blob, pos)
        pos += 4
        if token == 1:
            end = blob.index(b'\0', pos)
            stack.append(blob[pos:end].decode())
            current = '/'.join(stack) or '/'
            tree[current] = {}
            pos = (end + 4) & ~3
        elif token == 2:
            stack.pop()
        elif token == 3:
            length, offset = struct.unpack_from('>II', blob, pos)
            start = strings + offset
            name = blob[start:blob.index(b'\0', start)].decode()
            pos += 8
            tree['/'.join(stack) or '/'][name] = blob[pos:pos+length]
            pos = (pos + length + 3) & ~3
        elif token == 9:
            require(not stack, 'Unbalanced DTB')
            return tree
        else:
            require(token == 4, 'Unexpected FDT token')
    raise ValueError('Unterminated DTB')


def names(node, prop):
    return node.get(prop, b'').rstrip(b'\0').decode().split('\0')


def cells(node, prop):
    return tuple(n for n, in struct.iter_unpack('>I', node[prop]))


def audit_tree(tree, source):
    def find(compatible):
        paths = [p for p, node in tree.items() if compatible in names(node, 'compatible')]
        require(len(paths) == 1, f'Expected one DT node for {compatible}')
        parent = paths[0]
        while parent:
            require(tree[parent].get('status', b'okay\0') in (b'okay\0', b'ok\0'),
                    f'Disabled DT node {parent}')
            parent = parent.rpartition('/')[0]
        return paths[0]

    require(names(tree['/'], 'compatible')[0] == 'nokia,beatles', 'Wrong DTB')
    mss = find('qcom,msm8909-mss-pil')
    node = tree[mss]
    require('firmware-name' not in node and set(names(node, 'clock-names')) ==
            {'iface', 'bus', 'mem', 'xo'} and set(names(node, 'power-domain-names')) ==
            {'cx', 'mx'} and names(node, 'reset-names') == ['mss_restart'], 'Changed MSS resources')
    for region, base, size in (('mba', 0x8dc00000, 1 << 20), ('mpss', 0x88000000, 85 << 20)):
        reserved = tree[f'/reserved-memory/{region}@{base:x}']
        require(tree[mss+'/'+region]['memory-region'] == reserved['phandle']
                and cells(reserved, 'reg') == (base, size) and 'no-map' in reserved,
                f'Wrong {region} reservation')
    rmtfs = tree[find('qcom,rmtfs-mem')]
    require(cells(rmtfs, 'reg') == (0x9f700000, 3 << 20) and 'no-map' in rmtfs
            and cells(rmtfs, 'qcom,client-id') == (1,), 'Wrong RMTFS reservation')
    edge = mss + '/smd-edge'
    apr = find('qcom,apr-v2')
    require(apr == edge + '/apr' and cells(tree[edge], 'qcom,smd-edge') == (0,)
            and names(tree[apr], 'qcom,smd-channels') == ['apr_audio_svc'], 'Wrong SMD/APR edge')

    rpm = find('qcom,rpm-pm8909-regulators')
    require(node['pll-supply'] == tree[rpm+'/l7']['phandle'], 'Unexpected MSS PLL supply')
    regulator = source['drivers/regulator/qcom_smd-regulator.c']
    table = regulator.split('rpm_pm8909_regulators[] = {', 1)[1].split('};', 1)[0]
    for i in (14, 15):
        rail = tree[f'{rpm}/l{i}']
        require(f'"l{i}", QCOM_SMD_RPM_LDOA, {i},' in table
                and cells(rail, 'regulator-min-microvolt') == (1800000,)
                and cells(rail, 'regulator-max-microvolt') == (3000000,)
                and not {'regulator-boot-on', 'regulator-always-on'} & rail.keys(),
                f'Review L{i} mapping or constraints')
    init = regulator.split('static int rpm_regulator_init_vreg(', 1)[1].split('\n}', 1)[0]
    require('vreg = devm_kzalloc(' in regulator and 'is_enabled' not in init,
            'Review regulator handoff state')
    print('PM8909 L14/L15 1.8-3.0 V, no forced enable seed in regulator init. SIM state unknown.')

    driver = source['drivers/remoteproc/qcom_q6v5_mss.c']
    variant = driver.split('msm8909_mss = {', 1)[1].split('\n};', 1)[0]
    require('.hexagon_mba_image = "mba.mbn"' in variant and '.data = &msm8909_mss' in driver
            and 'qproc->hexagon_mdt_image = "modem.mdt"' in driver
            and 'rproc->auto_boot = false;' in driver, 'Review MSS firmware selection')
    print('MSS mba.mbn + modem.mdt, auto_boot=false. MBA/MPSS/RMTFS 1/85/3 MiB. SMD edge 0.')
    pd = source['drivers/soc/qcom/qcom_pd_mapper.c']
    require('qcom,msm8909' in names(tree['/'], 'compatible')
            and '"qcom,msm8909", .data = NULL' in pd and 'if (!domains)' in pd
            and 'rpmsg:IPCRTR' in source['net/qrtr/smd.c'], 'Recheck QRTR and mapper support')
    print('QRTR SMD expects IPCRTR. The kernel PD mapper has no MSM8909 domain table.')

    card = find('qcom,msm8916-qdsp6-sndcard')
    for number, name in ((9, 'q6mvm'), (10, 'q6cvs'), (11, 'q6cvp')):
        path = find('qcom,' + name)
        require(path == f'{apr}/apr-service@{number:x}' and cells(tree[path], 'reg') == (number,),
                'Unexpected APR service')
    voice = find('qcom,q6voice-dais')
    link = card + '/dai-link-voicemmode1'
    require(names(tree[link], 'link-name') == ['VoiceMMode1']
            and cells(tree[link+'/cpu'], 'sound-dai') == (*cells(tree[voice], 'phandle'), 1),
            'Voice DAI disconnected')
    analog = tree[find('qcom,pm8916-wcd-analog-codec')]
    digital = tree[find('qcom,msm8916-wcd-digital-codec')]
    require(analog['vdd-micbias-supply'] == tree[rpm+'/l13']['phandle']
            and cells(tree[card+'/dai-link-primary/codec'], 'sound-dai') ==
            (*cells(digital, 'phandle'), 0, *cells(analog, 'phandle'), 0), 'Codec route changed')
    # The port and upstream assigned two different meanings to these DAI IDs.
    afe = find('qcom,q6afe-dais')
    ports = source['include/dt-bindings/sound/qcom,q6dsp-lpass-ports.h']
    for direction, number, other in (('rx', 136, 'USB_RX'), ('tx', 137, 'LPI_MI2S_RX_0')):
        route = tree[card + '/dai-link-bt-sco-' + direction + '/cpu']
        require(cells(route, 'sound-dai') == (*cells(tree[afe], 'phandle'), number)
                and cells(tree[f'{afe}/dai@{number}'], 'reg') == (number,)
                and re.search(rf'^#define {other}\s+{number}$', ports, re.MULTILINE),
                'Recheck Q6AFE DAI numbering')
        print(f'BT-SCO {direction.upper()} DAI {number} conflicts with upstream {other}.')
    required = ('rpm-pm8909-regulators msm8909-mss-pil rmtfs-mem bam-dmux apr-v2 q6core q6afe '
                'q6afe-dais q6afe-clocks q6asm q6asm-dais q6adm q6adm-routing msm8916-qdsp6-sndcard '
                'pm8916-wcd-analog-codec msm8916-wcd-digital-codec q6mvm q6cvs q6cvp q6voice-dais')
    matches = {s for p, src in source.items() if p.endswith('.c')
               for s in re.findall(r'\.compatible\s*=\s*"([^"]+)"', src)}
    missing = []
    for compat in required.split():
        find('qcom,' + compat)
        if 'qcom,' + compat not in matches:
            missing.append('qcom,' + compat)
    print(f'DT driver matches {len(required.split()) - len(missing)}/{len(required.split())}. '
          'Absent in audited 6.18 sources:', ', '.join(missing) or 'none')
    return missing


def flags(text):
    return dict(re.findall(r'^CONFIG_(\w+)=(y|m)$', text, re.MULTILINE))


def audit(work):
    manifest = ROOT / 'board/nokia-beatles/inputs.sha256'
    hashes = {name: digest for digest, name in (s.split() for s in manifest.read_text().splitlines())}
    board = 'qcom-msm8905-nokia-beatles.dtb'
    tree = nodes(pinned(work/'phone'/board, hashes[board]))
    ref = flags(pinned(work/'phone/kernel-config', hashes['kernel-config']).decode())
    source, fingerprint = sources(work/'linux-beatles-6.18.71')
    require(fingerprint == KERNEL_SHA, 'Audited Linux 6.18.71 sources changed. Review before repinning.')
    config = (work/'kernel-beatles/.config').read_bytes()
    require(b'# Linux/arm 6.18.71 Kernel Configuration' in config, 'Wrong parity configuration')
    built = flags(config.decode())
    print(f'TA-1168 | {len(source)} pinned Linux sources | parity .config {sha256(config).hexdigest()}')
    recipe = work/'downloads/build-kernel-audio.sh'
    if recipe.exists():
        pinned(recipe, REFERENCE_SHA)
        print('Reference build script hash matched. No reference code executed.')
    missing = audit_tree(tree, source)

    def selects(path, symbol):
        section = source[path].split('\nconfig ' + symbol + '\n', 1)[1].split('\nconfig ', 1)[0]
        return re.findall(r'^\s*select (\w+)\s*$', section, re.MULTILINE)

    remote = selects('drivers/remoteproc/Kconfig', 'QCOM_Q6V5_MSS')
    dsp = selects('sound/soc/qcom/Kconfig', 'SND_SOC_QDSP6')
    groups = {
        'Infrastructure': ('ARCH_QCOM OF NET RPMSG QCOM_SMEM QCOM_SMEM_STATE QCOM_SMP2P QCOM_SMSM '
                           'QCOM_RPMPD QCOM_SMD_RPM REGULATOR_QCOM_SMD_RPM RPMSG_QCOM_SMD FW_LOADER'),
        'Modem': 'REMOTEPROC QCOM_Q6V5_MSS ' + ' '.join(remote),
        'RMTFS and QMI transport': 'QCOM_RMTFS_MEM QRTR QRTR_SMD',
        'Reference support services': 'QCOM_SYSMON QCOM_QMI_HELPERS',
        'Separate WWAN data path': 'WWAN PM DMA_ENGINE QCOM_BAM_DMA QCOM_BAM_DMUX RPMSG_WWAN_CTRL RMNET',
        'Audio': ('SOUND SND SND_PCM SND_SOC SND_SOC_QCOM SND_SOC_QCOM_COMMON '
                  'QCOM_APR QCOM_PDR_HELPERS QCOM_PDR_MSG '
                  'COMMON_CLK SPMI SND_SOC_APQ8016_SBC SND_SOC_MSM8916_WCD_ANALOG '
                  'SND_SOC_MSM8916_WCD_DIGITAL SND_SOC_QDSP6 ') + ' '.join(dsp),
    }
    print('Disabled or absent CONFIG_ symbols in the parity build')
    for name, group in groups.items():
        disabled = [item for item in group.split() if item not in built]
        print(f'  {name}:', ', '.join(disabled) or 'none')
    voice = ('SND_SOC_QDSP6_Q6VOICE', 'SND_SOC_QDSP6_Q6VOICE_DAI')
    require(all(ref.get(s) == 'm' for s in (*voice, 'QCOM_Q6V5_MSS', 'QCOM_APR')),
            'Unexpected reference module baseline')
    require(all(s not in source['sound/soc/qcom/Kconfig'] for s in voice),
            'Recheck newly available voice support')
    print('Reference-only Kconfig symbols:', ', '.join(voice))
    print('OPENFLIP_RADIO_AUDIT_COMPLETE  BLOCKED' if missing else 'REVIEW_REQUIRED')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('work', type=Path, nargs='?', default=Path.home()/'.cache/openflip')
    try:
        audit(parser.parse_args().work)
    except (OSError, ValueError, IndexError, KeyError, struct.error) as error:
        raise SystemExit(f'Radio audit failed: {error}')
