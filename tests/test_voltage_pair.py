"""Exercise the standalone voltage reader with synthetic sysfs on the host or ARM."""
import os
from pathlib import Path
import runpy
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
calc = runpy.run_path(str(ROOT / 'scripts/compare-battery.py'))


class Comparison(unittest.TestCase):
    def test_kernel_conversion(self):
        # Compile the driver's actual integer arithmetic. USB cases reuse the
        # preceding references for replay only. No corresponding live pair.
        source = r"""
#include "openflip-bms.h"
#include <assert.h>
int main(void)
{
    struct openflip_bms_sample s = {.raw=13992, .vb=38559, .lo=31118, .hi=37495};
    assert(openflip_bms_convert(&s) && s.estimate_uv == 4065489 && s.vadc_uv == 4062843);
    s = (struct openflip_bms_sample){.raw=14701, .vb=39297, .lo=31122, .hi=37496};
    assert(openflip_bms_convert(&s) && s.estimate_uv == 4273902 && s.vadc_uv == 4279788);
    s = (struct openflip_bms_sample){.raw=14798, .vb=39390, .lo=31127, .hi=37495};
    assert(openflip_bms_convert(&s) && s.estimate_uv == 4303254 && s.vadc_uv == 4307964);
    // Two actual FIFO captures from the same Wi-Fi RAM boot. The second
    // stopped the old monitor because 14698 * 300 was above 4400000.
    // The first reading of a boot, before any FIFO. Code 14676 stopped one
    // boot at 4.4028 V. The references are from the next boot of that phone.
    s = (struct openflip_bms_sample){.source=OF_BMS_BOOT, .raw=14676};
    assert(!openflip_bms_convert(&s) && openflip_bms_reading(&s, 1) == 4402800);
    s.vb = 39389; s.lo = 31121; s.hi = 37495;
    assert(openflip_bms_convert(&s) && openflip_bms_reading(&s, 1) == s.estimate_uv);
    assert(s.estimate_uv > 4260000 && s.estimate_uv < 4270000);
    assert(!openflip_bms_reading(&s, 90000));
    // Out of range still shows, and bad references keep the higher scale.
    s.raw = 15200;
    assert(openflip_bms_convert(&s) && openflip_bms_reading(&s, 1) > 4405000);
    s.raw = 14676; s.lo = 31400;
    assert(openflip_bms_convert(&s) && openflip_bms_reading(&s, 1) == 4402800);
    // The gauge fell silent at 23:34 after code 14913. This is the last live
    // ADC record of that run, read directly the way the driver now does.
    s = (struct openflip_bms_sample){.source=OF_BMS_ADC, .width_us=6700,
                                    .raw=39543 - 0x6000, .vb=39543, .lo=31102, .hi=37495};
    assert(openflip_bms_convert(&s) && openflip_bms_reading(&s, 60000) == s.estimate_uv);
    assert(s.vadc_uv > 4345000 && s.vadc_uv < 4355000);
    assert(s.estimate_uv - s.vadc_uv < 1000 && s.vadc_uv - s.estimate_uv < 1000);
    assert(!openflip_bms_reading(&s, 90000));
    s.vb = 39800; s.raw = s.vb - 0x6000;
    assert(openflip_bms_convert(&s) && openflip_bms_reading(&s, 1) > OF_BMS_MAX_UV);
    s = (struct openflip_bms_sample){.source=OF_BMS_FIFO, .width_us=6726,
                                    .raw=14629, .vb=39230, .lo=31127, .hi=37494};
    assert(openflip_bms_convert(&s) && openflip_bms_reading(&s, 715) == 4253865);
    s = (struct openflip_bms_sample){.source=OF_BMS_FIFO, .width_us=6694,
                                    .raw=14698, .vb=39287, .lo=31128, .hi=37495};
    assert(s.raw * 300 == 4409400);
    assert(openflip_bms_convert(&s) && s.vadc_uv == 4277721);
    assert(openflip_bms_reading(&s, 661) == 4273893);
    assert(!openflip_bms_reading(&s, 90000));
    s.source = OF_BMS_INVALID;
    assert(!openflip_bms_reading(&s, 1));
    s.source = OF_BMS_FIFO;
    s.width_us = 1000001;
    assert(!openflip_bms_reading(&s, 100));
    s.width_us = 6694;
    s.vb += 120;
    assert(openflip_bms_convert(&s) && !openflip_bms_reading(&s, 1));
    s.vb = 39800;
    assert(openflip_bms_convert(&s) && !openflip_bms_reading(&s, 1));
    s.raw = 39800 - 0x6000;
    assert(openflip_bms_convert(&s) && openflip_bms_reading(&s, 1) > 4400000);
    s.raw = 36000 - 0x6000;
    s.vb = 36000;
    assert(openflip_bms_convert(&s) && openflip_bms_reading(&s, 1) < 3400000);
    s.lo = 31400;
    assert(openflip_bms_convert(&s) && !openflip_bms_reading(&s, 1));
    s.raw = 0xffff;
    assert(!openflip_bms_convert(&s) && !s.estimate_uv && !s.vadc_uv);
    s.raw = 0;
    assert(!openflip_bms_convert(&s));
    s.raw = 14798;
    s.hi = s.lo + 1;
    assert(!openflip_bms_convert(&s));
    s.hi = s.lo;
    assert(!openflip_bms_convert(&s));
    s.hi = 0xa800;
    assert(!openflip_bms_convert(&s));
    // The fifth capture during live browsing took 64.785 ms. Both paths
    // agreed exactly, but the original 50 ms deadline made voltage_now vanish.
    s = (struct openflip_bms_sample){.source=OF_BMS_FIFO, .width_us=64785,
                                    .raw=14702, .vb=39278, .lo=31123, .hi=37495};
    assert(openflip_bms_convert(&s) && s.vadc_uv == 4274658);
    assert(openflip_bms_reading(&s, 581) == 4274658);
    s.width_us = 0;
    assert(!openflip_bms_reading(&s, 581));
    s.width_us = 1000000;
    assert(openflip_bms_reading(&s, 1001) == 4274658);
    s.vb = 39800;
    assert(openflip_bms_convert(&s) && !openflip_bms_reading(&s, 1001));
    s.raw = s.vb - 0x6000;
    assert(openflip_bms_convert(&s) && openflip_bms_reading(&s, 1001) > 4400000);
}
"""
        with tempfile.TemporaryDirectory() as t:
            exe = Path(t) / 'bms'
            subprocess.run([os.getenv('VADC_CC', 'cc'), '-std=c11', '-Wall', '-Wextra', '-Werror',
                            '-Os', '-static', '-Iboard/nokia-beatles/cover-driver', '-x', 'c',
                            '-', '-o', exe], cwd=ROOT, input=source, text=True, check=True)
            subprocess.run([*shlex.split(os.getenv('VADC_RUN', '')), exe], check=True, timeout=10)

    def test_ta1168_usb_online(self):
        rows = (ROOT / 'tests/fixtures/ta-1168-usb-22a3b1a6.txt').read_text().splitlines()
        self.assertEqual(len(rows), 11)
        samples = [dict(field.split('=') for field in calc['report'](row).split()) for row in rows]
        self.assertEqual({r['linux_uv'] for r in samples}, {'4320900'})
        self.assertEqual({r['legacy_scale_uv'] for r in samples}, {'4219632'})
        direct = [int(r['vadc_uv']) for r in samples]
        self.assertEqual((min(direct), round(sum(direct) / len(direct)), max(direct)),
                         (4317585, 4323650, 4327827))
        self.assertEqual(max(abs(int(r['linux_minus_vadc_uv'])) for r in samples), 6927)

    def test_ta1168_usb_off_photos(self):
        rows = (ROOT / 'tests/fixtures/ta-1168-vadc-e7d8529a.txt').read_text().splitlines()
        self.assertEqual(len(rows), 4)
        # Screen values in tenths of a millivolt, in photograph order.
        for row, displayed in zip(rows, [41304, 41269, 41284, 41292]):
            with self.subTest(row=row):
                fields = dict(field.split('=') for field in calc['report'](row).split())
                self.assertEqual(fields['linux_uv'], '4313400')
                self.assertEqual(fields['bms_code'], '14378')
                self.assertEqual((int(fields['legacy_scale_uv']) + 50) // 100, 42123)
                self.assertEqual((int(fields['vadc_uv']) + 50) // 100, displayed)

    def test_ta1168_usb_off_refresh(self):
        # The two photos contain raw codes at 19 s and 52 s. PREV ADC
        # on the second photo is a separate rounded sample without codes.
        rows = (ROOT / 'tests/fixtures/ta-1168-vadc-5a8220e5.txt').read_text().splitlines()
        initial, changed = [dict(field.split('=') for field in calc['report'](row).split())
                            for row in rows]
        for sample, bms, vadc, alt in [(initial, 42675, 40715, 41675),
                                       (changed, 41976, 40628, 40992)]:
            with self.subTest(bms=bms):
                self.assertEqual(tuple((int(sample[key]) + 50) // 100 for key in
                                       ('linux_uv', 'vadc_uv', 'legacy_scale_uv')),
                                 (bms, vadc, alt))
        self.assertEqual(int(changed['bms_code']), 13992)
        self.assertEqual(int(changed['linux_minus_vadc_uv']), 134757)
        self.assertEqual(int(changed['legacy_scale_uv']) - int(changed['vadc_uv']), 36379)
        self.assertEqual(int(changed['bms_with_ref_uv']), 4065489)
        self.assertEqual(int(changed['paired_difference_uv']), 2646)

    def test_unpaired_usb_stops(self):
        # Only the last completed record supplies references. A stop is
        # never a third ADC sample, even if its inferred code is close.
        for record, stop, direct, estimate, delta in [
            ('4272000 39297 31122 37496', 4410300, 4279788, 4273905, -5883),
            ('4265400 39390 31127 37495', 4439400, 4307964, 4303254, -4710),
        ]:
            lines = ['OPENFLIP_WEB_RUNTIME_MOUNTED', 'OPENFLIP_VADC 4265400 39313 31129 37495',
                     'OPENFLIP_VADC ' + record, f'OPENFLIP_WEB_POWER_STOP 2 {stop} 1']
            previous, high, comparison = calc['usb_stop'](lines)
            self.assertIn(f'previous_vadc_uv={direct}', previous)
            self.assertTrue(high.startswith(f'UNPAIRED STOP linux_uv={stop} '))
            self.assertEqual(comparison, f'previous_refs_only_uv={estimate} '
                                         f'difference_from_previous_vadc_uv={delta}')
        for invalid in [lines[1:], lines[:-1], [lines[0], lines[-1]], lines + lines,
                        lines[:-1] + [lines[0], lines[-1]],
                        lines[:-1] + ['OPENFLIP_WEB_POWER_STOP 2 4439400 0'],
                        lines[:-1] + ['OPENFLIP_WEB_POWER_STOP 2 4265400 1']]:
            with self.assertRaises(ValueError):
                calc['usb_stop'](invalid)

    def test_replay(self):
        self.assertEqual(calc['codes'](4455600), (14852, 4351175, 4351158))
        self.assertEqual(calc['codes'](4339800)[0], 14466)
        with self.assertRaises(ValueError):
            calc['codes'](4455601)

    def test_two_references(self):
        # The BMS has already subtracted the ADC offset. VADC has not.
        self.assertEqual(calc['paired'](4320000, 38976, 30976, 37376), (4218750, 4218750))
        self.assertEqual(calc['paired'](4320000, 38990, 30976, 37376), (4222851, 4218750))
        for args in [(0x6000, 30976, 37376), (0xa800, 30976, 37376), (38976, 37376, 30976),
                     (38976, 30976, 30976), (38976, 0x6000, 37376), (38976, 30976, 0xa800)]:
            with self.assertRaises(ValueError):
                calc['paired'](4320000, *args)
        with self.assertRaises(ValueError):
            calc['report']('OPENFLIP_VADC 4320000 38976 30976 37376 extra')

    def test_wifi_guard_with_calibrated_fifo(self):
        source = r"""
#include "power.h"
#include "probe/voltage.h"
#include <stdio.h>
int main(void) {
    struct power_snapshot p;
    char line[64], capture[BMS_RECORD_SIZE];
    int result = web_voltage(line, &p);
    web_bms_record(capture, &p);
    if (!result) { fputs(capture, stdout); puts(line); }
    return result;
}
"""
        with tempfile.TemporaryDirectory() as t:
            root = Path(t)
            exe = root / 'wifi-guard'
            subprocess.run([os.getenv('VADC_CC', 'cc'), '-std=c11', '-Wall', '-Wextra', '-Werror',
                            '-Os', '-static', '-Inative', '-DOPENFLIP_WEB_RAM', '-DOPENFLIP_WIFI',
                            '-DPOWER_SUPPLY_ROOT="."', '-DVADC_ROOT="."', 'native/power.c',
                            'native/probe/voltage.c', '-x', 'c', '-', '-o', exe],
                           cwd=ROOT, input=source, text=True, check=True)
            bat, usb, adc = [root / n for n in ('pm8916-bms-vm', 'pm8916-lbc-chgr', 'iio:device3')]
            for path in (bat, usb, adc):
                path.mkdir()
            (bat / 'type').write_text('Battery\n')
            (usb / 'type').write_text('USB\n')
            (usb / 'online').write_text('1\n')
            record = '2 1 661 6694 14698 39287 31128 37495 4273893 4277721\n'
            (bat / 'openflip_sample').write_text(record)
            for n, label in [(6, 'VBAT_SNS'), (9, 'REF_625MV'), (10, 'REF_1250MV'),
                             (14, 'GND_REF'), (15, 'VDD_VADC')]:
                (adc / f'in_voltage{n}_label').write_text(label + '\n')
            (adc / 'in_voltage9_raw').write_text('31128\n')
            (adc / 'in_voltage10_raw').write_text('37495\n')
            def run(uv, vb, status):
                (bat / 'voltage_now').write_text(f'{uv}\n')
                (adc / 'in_voltage6_raw').write_text(f'{vb}\n')
                result = subprocess.run([*shlex.split(os.getenv('VADC_RUN', '')), exe], cwd=root,
                                        timeout=10, text=True, capture_output=True)
                self.assertEqual(result.returncode, status, result.stderr)
                return result.stdout
            self.assertEqual(run(4273893, 39287, 0), 'OPENFLIP_BMS ' + record +
                             'OPENFLIP_VADC_LIVE 4273893 39287 31128 37495\n')
            run(4405000, 39287, 0)
            run(4405001, 39287, 2)
            run(3399999, 39287, 2)
            run(4273893, 39800, 2)
            run(4273893, 36000, 2)
            run('unavailable', 39287, 5)
            (adc / 'in_voltage9_raw').write_text('31450\n')
            run(4273893, 39287, 1)

    def test_reader(self):
        with tempfile.TemporaryDirectory() as t:
            root = Path(t)
            bat = root / 'pm8916-bms-vm'
            sensor = root / 'iio:device3'
            bat.mkdir()
            sensor.mkdir()
            exe = root / 'read-pair'
            subprocess.run([os.getenv('VADC_CC', 'cc'), '-std=c11', '-Wall', '-Wextra', '-Werror',
                            '-Os', '-static', f'-DPOWER_SUPPLY_ROOT="{root}"', f'-DVADC_ROOT="{root}"',
                            'native/power.c', 'native/probe/voltage.c', '-o', exe], check=True, cwd=ROOT)

            def run(code):
                p = subprocess.run([*shlex.split(os.getenv('VADC_RUN', '')), exe], text=True,
                                   capture_output=True, timeout=10)
                self.assertEqual(p.returncode, code, p.stderr)
                if code:
                    self.assertEqual(p.stdout, '')
                return p.stdout

            (bat / 'type').write_text('Battery\n')
            (bat / 'voltage_now').write_text('4320000\n')
            for n, label in [(6, 'VBAT_SNS'), (9, 'REF_625MV'), (10, 'REF_1250MV'),
                             (14, 'GND_REF'), (15, 'VDD_VADC')]:
                (sensor / f'in_voltage{n}_label').write_text(label + '\n')
            for n, value in [(9, 30976), (10, 37376), (6, 38976)]:
                (sensor / f'in_voltage{n}_raw').write_text(f'{value}\n')
            line = run(0)
            self.assertEqual(line, 'OPENFLIP_VADC 4320000 38976 30976 37376\n')
            self.assertIn('paired_difference_uv=0', calc['report'](line))
            (bat / 'voltage_now').write_text('4455600\n')
            run(2)
            (bat / 'voltage_now').write_text('4320000\n')
            for raw in (39800, 34000):
                (sensor / 'in_voltage6_raw').write_text(f'{raw}\n')
                run(2)
            for bad in ['24576\n', '43008\n', 'x0000\n', '38976\0\n', '38976']:
                (sensor / 'in_voltage6_raw').write_text(bad)
                run(1)
            (sensor / 'in_voltage6_raw').write_text('38976\n')
            shutil.copytree(sensor, root / 'iio:device4')
            run(1)
            (sensor / 'in_voltage6_label').write_text('VPH_PWR\n')
            run(0)
            (bat / 'present').write_text('0\n')
            run(2)


if __name__ == '__main__':
    unittest.main()
