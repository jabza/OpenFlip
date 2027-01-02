"""Which libraries of a staged root stay. No ARM files needed: only names count."""
from pathlib import Path
import runpy
import tempfile
import unittest

TOOL = runpy.run_path(str(Path(__file__).resolve().parents[1] / 'scripts/unused-libraries.py'))


class UnusedLibraries(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name).resolve()
        (self.root / 'usr/lib/plugins').mkdir(parents=True)
        (self.root / 'usr/bin').mkdir()

    def library(self, name, *needs):
        """A library with the links a package installs: libone.so.1 and libone.so."""
        real = self.root / 'usr/lib' / f'{name}.so.1.2.0'
        real.write_bytes(b'\0'.join([f'{name}.so.1'.encode(), *(need.encode() for need in needs), b'']))
        for end in ('.so.1', '.so'):
            (self.root / 'usr/lib' / (name + end)).symlink_to(real.name)

    def dropped(self):
        return sorted(path.name for path in TOOL['unused'](self.root))

    def test_keeps_what_programs_and_plugins_reach(self):
        self.library('libone', 'libtwo.so.1')
        self.library('libtwo')
        self.library('libthree')
        (self.root / 'usr/bin/program').write_bytes(b'x\0libone.so.1\0')
        (self.root / 'usr/lib/plugins/plugin.so').write_bytes(b'\0libthree.so\0')     # opened while running
        self.assertEqual(self.dropped(), [])

    def test_drops_a_group_that_only_names_itself(self):
        self.library('libone', 'libtwo.so.1')
        self.library('libtwo', 'libone.so.1')
        (self.root / 'usr/bin/program').write_bytes(b'\0libone.so.10\0mylibrary\0')
        self.assertEqual(self.dropped(), ['libone.so.1.2.0', 'libtwo.so.1.2.0'])
        links = TOOL['unused'](self.root)[self.root / 'usr/lib/libone.so.1.2.0']
        self.assertEqual([path.name for path in links], ['libone.so', 'libone.so.1', 'libone.so.1.2.0'])

    def test_a_link_with_another_name_goes_with_its_library(self):
        self.library('libone')
        link = self.root / 'usr/lib/one-proxy.so'
        link.symlink_to('libone.so.1')
        self.assertIn(link, TOOL['unused'](self.root)[self.root / 'usr/lib/libone.so.1.2.0'])
        (self.root / 'usr/bin/program').write_bytes(b'\0one-proxy.so\0')
        self.assertEqual(self.dropped(), [])

    def test_keeps_what_the_c_library_asks_for(self):
        for name in ('libnss_resolve.so.2', 'libpthread.so.0'):
            (self.root / 'usr/lib' / name).write_bytes(b'')
        self.assertEqual(self.dropped(), [])


if __name__ == '__main__':
    unittest.main()
