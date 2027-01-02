"""Start the phone's real system in QEMU: every program and unit of the image.

usage: python3 tests/handset-image.py HANDSET [--ram] [--keep DIR]

HANDSET is the folder of scripts/handset-kernel.py and scripts/handset-root.py
after `handset-root.py root`. The kernel, early start, dm-verity, systemd, the
services and the screens are the real ones, on a made-up disk with the phone's
partition map. Only one unit is added, which looks around and reports. QEMU has
none of the phone's chips, only the name of its camera: udev has to load the driver
for it, which then finds no hardware. An image with a browser also has to show a
page through the real socket, unit and sandbox. So this finds programs, units,
accounts and rules that don't fit together, and nothing about the hardware.

--ram sends the test system of `handset-root.py set --test` over Linux's own
dummy USB controller instead, collects the report of scripts/send-root.py and
waits for the end. That comes after four minutes here, and after ten on the phone.
"""
import argparse
from pathlib import Path
import re
import runpy
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from hashlib import sha256

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts')]
import slot_store as slots
EARLY = runpy.run_path(str(ROOT / 'tests/early-init.py'), run_name='early')
INITRAMFS, run, check = EARLY['INITRAMFS'], EARLY['run'], EARLY['check']
SENDER = EARLY['SENDER']
RELEASE = 100000099    # 1.0.0
UNIT = '''[Unit]
Description=Look around
After=openflip-health.target
DefaultDependencies=no
[Service]
ExecStart=/bin/sh /usr/libexec/openflip/qemu-check.sh
StandardOutput=tty
StandardError=tty
TTYPath=/dev/ttyAMA0
'''
CHECK = r'''
say() { echo "TEST $1=$2"; }
state() { systemctl is-active "$1"; }
bus() { busctl --system call org.openflip.Device1 /org/openflip/Device1 org.openflip.Device1 "$@" 2>&1 | tr -d '\n'; }
sleep 12
# Now, because the questions below can take longer than the screen stays on.
lit=$(cat /sys/class/drm/card*-*/dpms)
say screen ready
sleep 3
say system "$(systemctl is-system-running)"
say failed "$(systemctl --failed --no-legend --plain | cut -d' ' -f1 | tr '\n' ' ')"
for unit in openflip-health.target openflip.service openflip-device.service openflip-phone.service dbus.service \
    openflip-swap.service systemd-journald.service systemd-udevd.service; do say "$unit" "$(state $unit)"; done
say fb "$(cat /sys/class/graphics/fb0/virtual_size)"
say id "$(cat /etc/machine-id)"
say swap "$(grep -c zram0 /proc/swaps) $(grep -o "\[.*\]" /sys/block/zram0/comp_algorithm)"
say device "$(bus GetState | cut -c1-60)"
say journal "$(ls /var/log/journal | tr '\n' ' ')"
say sockets "$(ss -lntuH 2>/dev/null || netstat -lntu | tail -n +3 | tr '\n' ';')"
say memory "$(awk '/MemTotal|MemAvailable/ { printf "%s ", $2 }' /proc/meminfo)"
say ran "$(systemctl list-units --no-legend --plain --state=active | wc -l)"
# The modem's storage, with made-up memory: it has to get its port and read its partitions.
systemctl start openflip-rmtfs; sleep 2
say rmtfs "$(state openflip-rmtfs) $(systemctl show -P NRestarts openflip-rmtfs) $(ls /run/openflip-rmtfs | wc -l) $(wc -c < /run/openflip-rmtfs/tunning)"
say camera "$(grep -c '^msm8905_cam ' /proc/modules)"
say media "$(openflip-media --self-test)"
say media_socket "$(state openflip-media.socket) $(state openflip-film.socket)"
# The first question starts the mail service as its own user. Without an account there's nothing to do.
say mail "$(busctl --system call org.openflip.Mail1 /org/openflip/Mail1 org.openflip.Mail1 Check xiss 0 0 UTC0 UTC 2>&1 | tr -d '\n')"
say mail_service "$(state openflip-mail.service) $(ls -ld "/proc/$(systemctl show -P MainPID openflip-mail.service)" | awk '{ print $3 }')"
say mail_folder "$(ls -ld /var/lib/openflip-mail /var/lib/openflip-mail/mail.db | awk '{ printf "%s %s:%s ", $1, $3, $4 }')"
# It may keep the phone awake and nothing else there.
for call in "Inhibit s mail" GetState; do
    say "mail_may_${call%% *}" "$(systemd-run --quiet --wait --pipe --uid=openflip-mail busctl --system call org.openflip.Device1 \
        /org/openflip/Device1 org.openflip.Device1 $call 2>&1 | tr -d '\n')"
done
say mail_memory "$(systemctl show -P MemoryPeak openflip-mail.service)"
# Spotify's service is the same kind. Without an account it waits, and then it ends.
say spotify "$(busctl --system call org.openflip.Spotify1 /org/openflip/Spotify1 org.openflip.Spotify1 Get 2>&1 | tr -d '\n')"
say spotify_service "$(state openflip-spotify.service) $(ls -ld "/proc/$(systemctl show -P MainPID openflip-spotify.service)" | awk '{ print $3 }')"
say spotify_folder "$(ls -ld /var/lib/openflip-spotify | awk '{ printf "%s %s:%s ", $1, $3, $4 }')"
for call in "Inhibit s spotify" GetState; do
    say "spotify_may_${call%% *}" "$(systemd-run --quiet --wait --pipe --uid=openflip-spotify busctl --system call org.openflip.Device1 \
        /org/openflip/Device1 org.openflip.Device1 $call 2>&1 | tr -d '\n')"
done
say spotify_other "$(systemd-run --quiet --wait --pipe --uid=openflip-find busctl --system call org.openflip.Spotify1 \
    /org/openflip/Spotify1 org.openflip.Spotify1 Get 2>&1 | tr -d '\n')"
# Spotify's player comes as this kind of archive, and has to run from there.
mkdir -p /run/spotify /var/lib/openflip-spotify/test
printf '#!/bin/sh\necho player\n' > /run/spotify/soloist
chmod 755 /run/spotify/soloist
say spotify_archive "$(tar -cf - -C /run/spotify soloist | gzip | gzip -dc | tar -xf - -C /var/lib/openflip-spotify/test soloist 2>&1; /var/lib/openflip-spotify/test/soloist 2>&1)"
say spotify_memory "$(systemctl show -P MemoryPeak openflip-spotify.service)"
# GeoClue starts with the first who wants to know where the phone is. Here nothing can tell.
openflip-device location > /dev/null 2>&1 & places=$!
for _ in 1 2 3 4 5 6 7 8 9 10; do sleep 2; [ "$(state geoclue.service)" = active ] && break; done; sleep 4
say geoclue "$(state geoclue.service) $(ls -ld "/proc/$(systemctl show -P MainPID geoclue.service)" | awk '{ print $3 }')"
say geoclue_trouble "$(journalctl -b -u openflip-device -u geoclue --no-pager -o cat | grep -i geoclue | grep -v '^St' | tr '\n' ' ')"
say geoclue_memory "$(systemctl show -P MemoryPeak geoclue.service)"
kill $places
say kept "$(cat /var/lib/openflip/test-mark /var/lib/openflip-mail/test-mark 2>/dev/null)"
say timers "$(systemctl list-timers --no-legend --plain --all | awk '{ print $(NF-1) }' | tr '\n' ' ')"
echo TEST_LIST
systemctl list-units --no-legend --plain --state=active --type=service,mount,socket | cut -c1-90
journalctl -b -p warning --no-pager -o cat | sort | uniq -c | sort -rn | head -40
echo TEST_LIST_END
case "$(cat /proc/cmdline)" in
*test.do=crash*)
    kill -9 "$(systemctl show -P MainPID openflip.service)"
    sleep 4
    say health_after "$(state openflip-health.target)"
    say shell_after "$(state openflip.service)" ;;
*test.do=erase*)
    echo mine > /var/lib/openflip/test-mark
    echo mine > /var/lib/openflip-mail/test-mark
    mkdir -p /var/lib/openflip/firmware && echo fw > /var/lib/openflip/firmware/x
    bus FactoryReset; sleep 20 ;;
*test.do=web*)
    # GStreamer's list for every page: made once by root, for all to read.
    systemctl start openflip-web-early.service
    say web_films "$(ls -ld /run/openflip-gst /run/openflip-gst/registry.bin 2>&1 | awk '{ printf "%s %s ", $1, $3 }')$(grep -ac libgstopenflipfilm.so /run/openflip-gst/registry.bin)"
    openflip-web-client
    sleep 5
    say web_after "$(systemctl list-units --no-legend --plain 'openflip-web@*' | wc -l)"
    journalctl -b --no-pager -o cat -u 'openflip-web@*' -u openflip-web.socket | tail -20
    dmesg | grep -iE 'seccomp|audit|denied|segfault|oom' | tail ;;
*test.do=mark*)
    say firmware "$(cat /var/lib/openflip/firmware/x 2>/dev/null)" ;;
*test.do=dark*)
    say lit "$lit"
    sleep 30
    say dark "$(cat /sys/class/drm/card*-*/dpms)" ;;
esac
sync
echo TEST_DONE
systemctl poweroff
'''


class Image:
    """Names that the Phone class of early-init.py uses."""

    def __init__(self, handset, directory):
        self.dir, self.kernel = directory, handset
        tree = directory / 'root'
        run('cp', '-a', '--reflink=auto', handset / 'system', tree)
        (tree / 'usr/libexec/openflip/qemu-check.sh').write_text(CHECK)
        (tree / 'usr/lib/systemd/system/openflip-qemu.service').write_text(UNIT)
        # QEMU's disk is no eMMC, and no modem asks for its storage here
        rules = tree / 'usr/lib/udev/rules.d/61-openflip-radio.rules'
        rules.write_text(rules.read_text().replace('ATTRS{type}=="MMC", ENV{ID_PART_ENTRY_NAME}=="modemst1', 'ENV{ID_PART_ENTRY_NAME}=="modemst1'))
        alone = tree / 'usr/lib/systemd/system/openflip-rmtfs.service.d'
        alone.mkdir()
        (alone / 'qemu.conf').write_text('[Unit]\nConditionKernelCommandLine=\nStopWhenUnneeded=no\n')
        self.web = (tree / 'usr/bin/openflip-web-host').exists()
        self.films = (tree / 'usr/bin/openflip-web-plugins').exists()
        if self.web:
            run('arm-linux-gnueabihf-gcc', '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-unused-result', '-static', '-I', ROOT / 'native',
                ROOT / 'tests/web-client.c', '-o', tree / 'usr/bin/openflip-web-client')
        wants = tree / 'etc/systemd/system/multi-user.target.wants'
        (wants / 'openflip-modem.service').unlink()    # waits 90 seconds for the modem's partitions
        (wants / 'openflip-qemu.service').symlink_to('/usr/lib/systemd/system/openflip-qemu.service')
        run('mksquashfs', tree, directory / 'root.squashfs', '-noappend', '-no-progress', '-quiet', '-all-root', '-no-xattrs',
            '-comp', 'zstd', '-Xcompression-level', '3', '-b', '128K', stdout=subprocess.DEVNULL)
        shutil.rmtree(tree)
        bundle = runpy.run_path(str(ROOT / 'scripts/release-bundle.py'))
        self.image, self.words = bundle['root_image']((directory / 'root.squashfs').read_bytes())
        INITRAMFS['compile_init'](directory / 'init', INITRAMFS['build_epoch']())
        self.board = directory / 'board.dtb'
        (directory / 'initramfs').write_bytes(INITRAMFS['archive']({'init': (directory / 'init').read_bytes()}))


def record(phone):
    """What the installation writes: this release in slot A, and nothing in B."""
    root = sha256(phone.build.image).digest()
    entry = RELEASE, 4096, len(phone.build.image), sha256(bytes(4096)).digest(), root
    block = slots.State(1, RELEASE, 0, slots.ABSENT, 0, (entry, None)).encode()
    with phone.disk.open('r+b') as disk:
        for copy in (0, 1):
            disk.seek(slots.REGIONS['state', copy][0])
            disk.write(block)


def start(phone, words='', picture=None):
    build = phone.build
    monitor = build.dir / 'monitor'
    monitor.unlink(missing_ok=True)
    machine = ('-cpu', 'cortex-a7', '-smp', '2', '-m', '512M', '-display', 'none', '-nic', 'none',
               '-drive', f'file={phone.disk},format=raw,if=none,id=emmc,discard=unmap', '-device', 'virtio-blk-device,drive=emmc',
               '-device', 'virtio-rng-device', *SCREEN)
    if not build.board.exists():
        run('qemu-system-arm', '-M', f'virt,dumpdtb={build.board}', *machine, stderr=subprocess.DEVNULL)
        run('fdtput', '-c', build.board, '/camera')
        run('fdtput', '-t', 's', build.board, '/camera', 'compatible', 'nokia,beatles-camera')
        memory = '/reserved-memory/rmtfs@5f000000'
        run('fdtput', '-cp', build.board, memory)
        for name, *cells in (('#address-cells', 2), ('#size-cells', 2)):
            run('fdtput', build.board, '/reserved-memory', name, *cells)
        for name, *cells in (('ranges',), ('no-map',)):
            run('fdtput', build.board, '/reserved-memory' if name == 'ranges' else memory, name, *cells)
        run('fdtput', '-t', 's', build.board, memory, 'compatible', 'qcom,rmtfs-mem')
        run('fdtput', '-t', 'x', build.board, memory, 'reg', 0, '5f000000', 0, '300000')
        run('fdtput', build.board, memory, 'qcom,client-id', 1)
    qemu = subprocess.Popen([str(part) for part in (
        'qemu-system-arm', '-M', 'virt', *machine, '-dtb', build.board, '-serial', 'stdio',
        '-monitor', f'unix:{monitor},server,nowait', '-no-reboot', '-kernel', build.kernel / 'zImage',
        '-initrd', build.dir / 'initramfs', '-append',
        f'console=ttyAMA0 rdinit=/init ro loglevel=6 openflip.slot=a openflip.release={RELEASE} openflip.modem=0 video=Virtual-1:240x320 {build.words} {words}')],
        stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    clock = threading.Timer(300, qemu.kill)
    clock.start()
    found, text = {}, []
    begun = time.monotonic()
    try:
        for raw in qemu.stdout:
            line = raw.decode(errors='replace').rstrip()
            text.append(f'{time.monotonic() - begun:6.1f} {line}')
            if match := re.search(r'\bTEST (\S+?)=(.*)', line):
                found[match[1]] = match[2]
            if match := re.search(r'OPENFLIP_BOOT (\d+) (\S+) (\S+)', line):
                found['ms'], found['slot'], found['state'] = match.groups()
            if 'TEST screen=ready' in line and picture:
                with socket.socket(socket.AF_UNIX) as link:
                    link.connect(str(monitor))
                    link.sendall(f'screendump {picture}\n'.encode())
                    time.sleep(1)
            for word, key in (('reboot: Restarting system', 'restart'), ('reboot: Power down', 'off'), ('TEST_DONE', 'done')):
                if word in line:
                    found[key] = True
    finally:
        clock.cancel()
        qemu.kill()
        qemu.wait()
        with phone.log.open('a') as log:
            log.write('\n'.join((f'--- {words}', *text, '')))
    found['text'] = '\n'.join(text)
    return found


def ram(handset, scratch):
    """The RAM test as on the phone: transfer, shell on the cable, end by itself, nothing written."""
    build = EARLY['Build'](handset, handset / 'system', ROOT / 'native/boot', scratch)
    build.squashfs = (handset / 'set-test/root.squashfs').read_bytes()
    phone = EARLY['Phone'](build, 'image')
    phone.data(blocks=16384)
    phone.devices, phone.more, phone.limit = SCREEN, 'video=Virtual-1:240x320 openflip.modem=0 openflip.limit=240', 600
    answers, said = {}, scratch / 'report.txt'

    # The phone's own check of its parts. Here it mostly finds that there are none.
    asks = SENDER['Report'].follow.__globals__
    asks['FIRST'] += '(sh /usr/libexec/openflip/phone-check.sh quick > /dev/null 2>&1 &)',
    # And no RAM test may switch the modem's transmitter on, whoever asks for it.
    asks['LAST'] += ('systemctl start --job-mode=ignore-dependencies ModemManager; systemctl show -p ConditionResult,ActiveState ModemManager',
                     'cat /run/phone-check.txt')

    def chat(port):
        answers.update(SENDER['Report'](port, said, lambda line: None).follow(end=240))

    before = phone.digest()
    seen, _, problem = EARLY['over_usb'](phone, chat=chat)
    for line, answer in answers.items():
        print(f'--- {line}\n{(answer or "NO ANSWER").strip()}')
    check(not problem and seen.get('slot') == 'ram', (problem, seen['text'][-3000:]))
    check(len(answers) == len({*asks['FIRST'], *asks['LAST']}) and None not in answers.values(), 'a question has no answer')
    # It let each of the three programs crash once, and an update isn't kept after that.
    check(answers[SENDER['STATE'][3]].split()[-4:] == ['inactive', *['active'] * 3], answers[SENDER['STATE'][3]])
    check(re.search(r'^ActiveState=inactive\s+ConditionResult=no\b', answers[asks['LAST'][-2]], re.M), answers[asks['LAST'][-2]])
    parts = answers[asks['LAST'][-1]]
    check('PASS health' in parts and re.search(r'PHONE_CHECK_DONE \d+ passed, 0 failed', parts), parts)
    check(re.search(r'OPENFLIP_GUARD time 24\d s', seen['text']) and seen.get('restart'), seen['text'][-3000:])
    changed = sorted(at for at, _ in before.items() ^ phone.digest().items())
    check(not changed, f'the disk was changed at {changed[:8]}')
    print('OPENFLIP_RAM_IMAGE_OK')


SCREEN = ('-global', 'virtio-mmio.force-legacy=false', '-device', 'virtio-keyboard-device',
          '-device', 'virtio-gpu-device,xres=240,yres=320,edid=off')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('handset', type=Path)
    parser.add_argument('--ram', action='store_true', help='the test system over USB')
    parser.add_argument('--keep', type=Path, help='folder for the log and a picture of the screen')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='openflip-image-') as scratch:
        if args.ram:
            ram(args.handset.resolve(), Path(scratch))
            return
        build = Image(args.handset.resolve(), Path(scratch))
        phone = EARLY['Phone'](build, 'image')
        phone.data(blocks=16384)
        record(phone)
        picture = Path(scratch) / 'screen.ppm'
        try:
            first = start(phone, 'test.do=dark', picture=picture)
            check(first.get('done') and first.get('off'), 'the first start did not finish\n' + first['text'][-6000:])
            check(first['state'] == 'grown' and first['slot'] == 'a', first['text'])
            for name in ('openflip-health.target', 'openflip.service', 'openflip-device.service', 'openflip-phone.service',
                         'openflip-swap.service', 'dbus.service'):
                check(first[name] == 'active', f'{name} is {first[name]}')
            check(not first['failed'].strip() and first['system'] in ('running', 'starting'), f"{first['system']}: {first['failed']}")
            check(re.fullmatch('[0-9a-f]{32}', first['id']) and first['id'] in first['journal'], first['id'])
            check(first['swap'] == '1 [zstd]' and 'error' not in first['device'].lower(), first['device'])
            check(first['media'].startswith('OPENFLIP_MEDIA_OK') and first['media_socket'] == 'active active',
                  f"pictures and PDF pages: {first['media']}, {first['media_socket']}")
            check(not first['mail'].strip() and first['mail_service'] == 'active openflip-mail', f"mail: {first['mail']}, {first['mail_service']}")
            check(first['mail_folder'].split() == ['drwxr-x---', 'openflip-mail:openflip-mail', '-rw-r-----', 'openflip-mail:openflip-mail'], first['mail_folder'])
            check(first['mail_may_Inhibit'].startswith('h ') and 'denied' in first['mail_may_GetState'].lower(),
                  f"mail's rights: {first['mail_may_Inhibit']}, {first['mail_may_GetState']}")
            check(not first['spotify'].strip() and first['spotify_service'] == 'active openflip-spotify',
                  f"Spotify: {first['spotify']}, {first['spotify_service']}")
            check(first['spotify_folder'].split() == ['drwxr-x---', 'openflip-spotify:openflip-spotify'], first['spotify_folder'])
            check(first['spotify_may_Inhibit'].startswith('h ') and 'denied' in first['spotify_may_GetState'].lower()
                  and 'denied' in first['spotify_other'].lower(),
                  f"Spotify's rights: {first['spotify_may_Inhibit']}, {first['spotify_may_GetState']}, {first['spotify_other']}")
            check(first['spotify_archive'] == 'player', f"unpacking Spotify's player: {first['spotify_archive']}")
            check(first['geoclue'] == 'active geoclue' and not first['geoclue_trouble'].strip(),
                  f"GeoClue: {first['geoclue']}, {first['geoclue_trouble']}")
            check(first['rmtfs'] == f'active 0 5 {6144 * 512}', f"the modem's storage service: {first['rmtfs']}")
            check(first['camera'] == '1', "udev did not load the camera's driver")
            check((first['lit'], first['dark']) == ('On', 'Off'), f"the screen is {first['lit']}, after 30 seconds {first['dark']}")
            check(not first['sockets'].strip(), f"something listens on the network: {first['sockets']}")
            second = start(phone, 'test.do=crash')
            check(second.get('done') and second['id'] == first['id'] and second['state'] == 'ok', second['text'][-3000:])
            check(second['health_after'] == 'inactive' and second['shell_after'] == 'active',
                  f"after a crash: {second['health_after']}, {second['shell_after']}")
            if build.web:
                browser = start(phone, 'test.do=web')
                check(browser.get('web', '').startswith('page') and browser['web_after'] == '0', browser['text'][-6000:])
                if build.films:
                    check(re.fullmatch(r'drwxr-xr-x root -rw-r--r-- root [1-9]\d*', browser['web_films']), f"GStreamer's list: {browser['web_films']}")
                print(f"Browser: {browser['web']}, {browser['web_programs']} programs, {int(browser['web_memory']) >> 20} MB")
            third = start(phone, 'test.do=erase')
            check(third.get('restart'), 'the phone did not restart for the reset\n' + third['text'][-3000:])
            fourth = start(phone, 'test.do=mark')
            check(fourth.get('done') and not fourth['kept'] and fourth['firmware'] == 'fw' and fourth['id'] != first['id'],
                  fourth['text'][-3000:])
        finally:
            if args.keep:
                args.keep.mkdir(parents=True, exist_ok=True)
                for path in (phone.log, picture):
                    if path.exists():
                        shutil.copy(path, args.keep)
        print(f"OPENFLIP_IMAGE_OK early start {first['ms']} ms, {first['ran']} units, memory {first['memory']}KiB, mail {int(first['mail_memory']) >> 10} KiB, "
              f"Spotify {int(first['spotify_memory']) >> 10} KiB, GeoClue {int(first['geoclue_memory']) >> 10} KiB")


if __name__ == '__main__':
    main()
