#!/usr/bin/env python3
"""Which of the browser's files web-early.sh reads, on a made up phone."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / 'board/nokia-beatles/handset/rootfs/usr/libexec/openflip/web-early.sh'


class Early(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.top = Path(scratch.name)
        self.put('bin/cat', f'#!/bin/sh\necho "$1" >> {self.top}/read\n', 0o755)
        self.put('lib/ld-linux-armhf.so.3', f'#!/bin/sh\necho "$2" > {self.top}/asked\nprintf "%s\\n" "\tlinux-vdso.so.1 (0x1)" '
                 f'"\tlibone.so.1 => /lib/libone.so.1 (0x2)" "\tlibicudata.so.78 => /lib/libicudata.so.78 (0x3)" '
                 f'"\t/lib/ld-linux-armhf.so.3 (0x4)"\n', 0o755)
        for name in ('usr/bin/openflip-web-host', 'usr/lib/libgallium-26.2.8.so', 'usr/lib/gstreamer-1.0/film.so'):
            self.put(name, '')

    def put(self, name, text, mode=0o644):
        path = self.top / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        path.chmod(mode)

    def run_with(self, free):
        self.put('meminfo', f'MemTotal: 500000 kB\nMemAvailable:   {free} kB\n')
        env = {'PATH': f'{self.top}/bin:{os.environ["PATH"]}', 'OPENFLIP_ROOT': str(self.top), 'OPENFLIP_MEMINFO': str(self.top / 'meminfo')}
        subprocess.run(['sh', SCRIPT], env=env, check=True, stderr=subprocess.DEVNULL)
        read = self.top / 'read'
        return sorted(read.read_text().split()) if read.exists() else []

    def test_reads_linked_and_opened_files_once_but_not_the_icu_data(self):
        top = str(self.top)
        self.assertEqual(self.run_with(300000), sorted(['/lib/libone.so.1', f'{top}/usr/bin/openflip-web-host',
                         f'{top}/usr/lib/gstreamer-1.0/film.so', f'{top}/usr/lib/libgallium-26.2.8.so']))
        self.assertEqual((self.top / 'asked').read_text().strip(), f'{top}/usr/bin/openflip-web-host')

    def test_leaves_it_when_memory_is_short(self):
        self.assertEqual(self.run_with(150000), [])


if __name__ == '__main__':
    unittest.main()
