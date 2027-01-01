"""Offline PM8909 diagnostics. No power-supply writes, charger settings or safety verdict."""
import argparse
from pathlib import Path
import re

HISTORY = (4339800, 4446600, 4455600)
OFFSET = 0x6000
END = 0xa800


def codes(uv):
    # Only invert values known to come from this build of the upstream VM-BMS.
    raw, remainder = divmod(uv, 300)
    if remainder or not 0 < raw <= 65535:
        raise ValueError('Expected a 6.18.71 VM-BMS sample in microvolts')
    return raw, raw * 292969 // 1000, 3 * (raw * 97656 // 1000)


def scale(code, ref625, ref1250):
    if not OFFSET < ref625 < ref1250 < END:
        raise ValueError('Invalid, reversed or clipped VADC sample')
    return 3 * (625000 + (code - ref625) * 625000 // (ref1250 - ref625))


def paired(uv, battery, ref625, ref1250):
    raw, _, _ = codes(uv)
    if not OFFSET < battery < END:
        raise ValueError('Invalid, reversed or clipped VADC sample')
    # Same two references for both channels. VM-BMS already removed the ADC
    # offset. Reconstruct it only to put the codes on a common axis.
    return scale(battery, ref625, ref1250), scale(raw + OFFSET, ref625, ref1250)


def describe(uv, samples=None):
    raw, legacy, nominal = codes(uv)
    fields = [f'linux_uv={uv}', f'bms_code={raw}', f'legacy_scale_uv={legacy}',
              f'qcom_before_calibration_uv={nominal}']
    if samples:
        direct, estimated = paired(uv, *samples)
        fields += [f'vadc_uv={direct}', f'bms_with_ref_uv={estimated}',
                   f'linux_minus_vadc_uv={uv-direct}', f'paired_difference_uv={estimated-direct}']
    return ' '.join(fields)


def parse_record(line):
    m = re.fullmatch(r'OPENFLIP_VADC ([0-9]{1,8}) ([0-9]{1,5}) ([0-9]{1,5}) ([0-9]{1,5})', line.strip())
    if not m:
        raise ValueError('Expected an OPENFLIP_VADC record')
    return tuple(map(int, m.groups()))


def report(line):
    uv, *samples = parse_record(line)
    return describe(uv, samples)


def usb_stop(lines):
    # A high first BMS read aborts the ADC acquisition. Never manufacture
    # an OPENFLIP_VADC pair by splicing the stop into the preceding row.
    mounted = False
    pairs = 0
    stop = None
    for line in lines:
        line = line.strip()
        if not line:
            continue
        if stop is not None:
            raise ValueError('Expected a single session ending at the stop')
        if line == 'OPENFLIP_WEB_RUNTIME_MOUNTED':
            if mounted:
                raise ValueError('Multiple USB sessions')
            mounted = True
        elif line.startswith('OPENFLIP_VADC'):
            if not mounted:
                raise ValueError('Missing runtime mount')
            previous, vb, lo, hi = parse_record(line)
            direct, _ = paired(previous, vb, lo, hi)
            pairs += 1
        elif line.startswith('OPENFLIP_WEB_POWER_STOP'):
            match = re.fullmatch(r'OPENFLIP_WEB_POWER_STOP 2 ([0-9]{7}) 1', line)
            if not match or not pairs or int(match[1]) <= 4400000:
                raise ValueError('Expected a USB high BMS stop after a complete record')
            stop = int(match[1])
    if stop is None:
        raise ValueError('Missing USB power stop')
    estimate = scale(codes(stop)[0] + OFFSET, lo, hi)
    return [f'complete_records={pairs} previous_bms_uv={previous} previous_vadc_uv={direct}',
            f'UNPAIRED STOP {describe(stop)}',
            f'previous_refs_only_uv={estimate} difference_from_previous_vadc_uv={estimate-direct}']


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group()
    source.add_argument('--log', type=Path, help='file containing one diagnostic record per line')
    source.add_argument('--usb-stop', type=Path, help='replay a high BMS stop using the preceding references')
    args = parser.parse_args()
    try:
        if args.usb_stop:
            with args.usb_stop.open(encoding='ascii') as lines:
                rows = usb_stop(lines)
        elif args.log:
            with args.log.open(encoding='ascii') as lines:
                rows = [report(line) for line in lines]
            if not rows:
                raise ValueError('No records')
        else:
            rows = [describe(uv) for uv in HISTORY]
        print('Diagnostic comparison only. Original warnings and charging limits still apply.')
        print(*rows, sep='\n')
    except (OSError, ValueError) as error:
        parser.error(str(error))
