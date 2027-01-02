#!/usr/bin/env python3
"""Take libraries out of a staged root that no file in it names.

    unused-libraries.py ROOT [--dry-run]

Buildroot installs all libraries of a package, and WebKit's packages bring some that
only their own tools use. A library stays if its name stands in any file that stays:
programs and libraries name what they link, and also what they open while running.
"""
import argparse
from pathlib import Path
import re

NAME = re.compile(rb'lib[A-Za-z0-9_+.-]{1,80}?\.so(?:\.[0-9]+)*(?![A-Za-z0-9_.])')
# The C library puts the first names together from /etc/nsswitch.conf. The others are empty
# since glibc 2.34, but a program built with an older one still asks for them.
ALWAYS = re.compile(r'lib(nss_.*|anl|dl|pthread|rt|util)\.so\..*')


def unused(root):
    """The files to drop: libraries in usr/lib that nothing names, with their links."""
    folder = root / 'usr/lib'
    links = {}
    for path in folder.glob('*.so*'):
        real = path.resolve()
        if real.name.startswith('lib') and real.parent == folder.resolve() and real.is_file():
            links.setdefault(real, set()).add(path)
    owner = {path.name.encode(): real for real, paths in links.items() for path in paths}
    other = [name for name in owner if not name.startswith(b'lib')]     # links such as p11-kit-proxy.so
    queue = [path for path in root.rglob('*') if path.is_file() and not path.is_symlink() and path.resolve() not in links]
    queue += [real for real, paths in links.items() if any(ALWAYS.fullmatch(path.name) for path in paths)]
    used = set(queue)
    while queue:
        data = queue.pop().read_bytes()
        for name in {*NAME.findall(data), *(name for name in other if name in data)}:
            real = owner.get(name)
            if real and real not in used:
                used.add(real)
                queue.append(real)
    return {real: sorted(paths | {real}) for real, paths in links.items() if real not in used}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('root', type=Path)
    parser.add_argument('--dry-run', action='store_true', help='only say which')
    args = parser.parse_args()
    root = args.root.resolve()
    if root == Path('/') or not (root / 'usr/lib').is_dir():
        parser.error('specify a staged root')
    found = unused(root)
    size = sum(real.stat().st_size for real in found)
    if not args.dry_run:
        for paths in found.values():
            for path in paths:
                path.unlink(missing_ok=True)
    print(f'OPENFLIP_UNUSED_LIBRARIES_OK {len(found)} with {size:,} bytes: ' + ' '.join(sorted(real.name for real in found)))


if __name__ == '__main__':
    main()
