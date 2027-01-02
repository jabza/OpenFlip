"""Everything that a build script fetches by a pinned digest goes into a release's sources."""
import re
import unittest
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'


class ReleaseSources(unittest.TestCase):
    def test_every_pinned_source_is_collected(self):
        text = (SCRIPTS / 'release-sources.sh').read_text()
        collected = re.search(r'^for name in (.+); do$', text, re.M)[1].split()
        listed = re.search(r'`outside-buildroot`: (.+)', text)[1].lower()
        fetched = set()
        for script in SCRIPTS.glob('*-build.sh'):
            source = script.read_text()
            fetched |= set(re.findall(r'^\w+=([a-z0-9]+)-[\d.]+(?:-source)?$', source, re.M))
            fetched |= set(re.findall(r'^archive="\$work/([a-z0-9]+)-', source, re.M))
        self.assertLessEqual({'quirc', 'mupdf', 'libwebp', 'ffmpeg'}, fetched)
        self.assertEqual(sorted(fetched), sorted(collected))
        for name in fetched:
            self.assertIn(name, listed)


if __name__ == '__main__':
    unittest.main()
