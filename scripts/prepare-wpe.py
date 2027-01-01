"""Prepare OpenFlip's ARM32 engine from the WPE release and a fixed patch list."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile

work = Path(sys.argv[1]).resolve()
project = Path(__file__).resolve().parents[1]
patches = project / "webkit"
base = "wpewebkit-2.54.6"
ox62 = "55a19af7afc797eb4e6e2ee10203744fcbaf871a"
archive = work / "downloads" / (base + ".tar.xz")
target = work / "webkit-src" / f"{base}-{ox62[:7]}"
archive_sha = "4f13364740c9fb2d406fb838f5d0369cfc7e9e8037fee5f42b3c7283ac36ffcb"


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


archive.parent.mkdir(parents=True, exist_ok=True)
if not archive.exists():
    partial = archive.with_suffix(".part")
    subprocess.run(["curl", "-fL", "--retry", "3", "-o", partial,
                    "https://wpewebkit.org/releases/" + archive.name], check=True)
    if digest(partial) != archive_sha:
        sys.exit("Invalid WPE archive checksum")
    partial.replace(archive)
if digest(archive) != archive_sha:
    sys.exit("WPE source archive checksum mismatch")

series = []
changed = set()
for line in (patches / "series.sha256").read_text().splitlines():
    sha, name = line.split(maxsplit=1)
    patch = patches / name
    if digest(patch) != sha:
        sys.exit("Changed patch: " + name)
    series.append(patch)
    for header in patch.read_bytes().splitlines():
        if header.startswith((b"--- a/Source/", b"+++ b/Source/")):
            changed.add(header.split()[1][2:].decode())
if not series or not changed:
    sys.exit("No WebKit patches selected")

target.parent.mkdir(parents=True, exist_ok=True)
# Reconstruct the files affected by the patch set independently on a repeat
# invocation. Do not edit a live tree or rely on a stale 'patched' marker.
with tempfile.TemporaryDirectory(dir=target.parent, prefix=".openflip-") as tmp:
    tree = Path(tmp) / base
    existing = target.is_dir()
    names = {base + "/" + f for f in changed}
    with tarfile.open(archive, "r|xz") as tar:
        for member in tar:
            if not existing or member.name in names:
                tar.extract(member, tmp, filter="data")
    env = dict(os.environ, GIT_CEILING_DIRECTORIES=tmp)
    for patch in series:
        # The release tarball excludes JSTests and some developer tools.
        subprocess.run(["git", "apply", "--whitespace=nowarn", "--include=Source/*", patch],
                       cwd=tree, env=env, check=True)
    if existing:
        for path in sorted(changed):
            old, new = target / path, tree / path
            if old.exists() != new.exists() or (old.exists() and digest(old) != digest(new)):
                sys.exit(f"Cached engine differs at {path}. Use a fresh WORK directory.")
    else:
        tree.rename(target)

(work / "webkit-src" / "openflip-source.json").write_text(json.dumps({
    "release": base, "archive_sha256": archive_sha,
    "ox62": ox62, "source": target.name,
    "series_sha256": digest(patches / "series.sha256"), "patches": len(series),
    "files": {p: digest(target / p) for p in sorted(changed) if (target / p).is_file()}
}, indent=2) + "\n")
print(f"OpenFlip {base}: verified {len(series)} patches and {len(changed)} source paths")
