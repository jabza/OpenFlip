"""Materialize the exact shared ARM32 WebKit commit without updating any branch."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

PIN = Path(__file__).resolve().parents[1] / "webkit/revision"
REPOSITORY = "https://github.com/jabza/webkit-wpe-arm32.git"
UPSTREAM = "5bc83b47b348071004f7a448ad3b07b684ffebe4 2.54.6+4"
REQUIRED = (
    "CMakeLists.txt", "Source/cmake/OptionsWPE.cmake",
    "Source/JavaScriptCore/CMakeLists.txt", "Source/WebKit/CMakeLists.txt",
    "Source/WTF/wtf/PlatformEnable.h", "arm32/UPSTREAM",
    "arm32/profiles/arm32.cmake", "arm32/profiles/msm8905.cmake", "arm32/profiles/buildroot-clang.cmake",
    "arm32/profiles/browsing.cmake", "arm32/profiles/browsing.tar.xz",
    "arm32/test/bench.js", "arm32/test/wasmops.js",
    "arm32/profiles/msm8905.env", "arm32/test/regexp-random.js", "arm32/test/wasm-random.js",
)
# The shared tree contains a CRLF solution marked as text. The engine build
# consumes the actual blobs, even when global Git conversion filters are set.
ATTRIBUTES = b"* -text -eol -crlf -filter -ident -working-tree-encoding\n"


def git(tree, *args, protocol=None):
    env = os.environ.copy()
    # This may run under another checkout's hook or worktree environment.
    for key in ("GIT_DIR", "GIT_WORK_TREE", "GIT_COMMON_DIR", "GIT_INDEX_FILE",
                "GIT_OBJECT_DIRECTORY", "GIT_ALTERNATE_OBJECT_DIRECTORIES",
                "GIT_QUARANTINE_PATH", "GIT_SHALLOW_FILE", "GIT_NAMESPACE"):
        env.pop(key, None)
    env.update(GIT_NO_REPLACE_OBJECTS="1", GIT_NO_LAZY_FETCH="1", GIT_OPTIONAL_LOCKS="0",
               GIT_TERMINAL_PROMPT="0", GIT_CEILING_DIRECTORIES=str(tree.parent))
    if protocol:
        env["GIT_ALLOW_PROTOCOL"] = protocol
    command = ["git", "-c", "core.autocrlf=false", "-c", "core.fsmonitor=false",
               "-c", "core.untrackedCache=false", "-c", "core.hooksPath=" + os.devnull,
               *args]
    result = subprocess.run(command, cwd=tree, env=env, stdin=subprocess.DEVNULL,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if result.returncode:
        hint = " Check Git access and the pinned commit." if args[0] == "fetch" else ""
        raise ValueError(f"Git {args[0]} failed (exit {result.returncode}).{hint}")
    return result.stdout


def checkout(tree, revision, mirror):
    tree.mkdir()
    git(tree, "init", "--quiet", "--template=", "--object-format=sha1")
    info = tree / ".git/info"
    info.mkdir(exist_ok=True)
    (info / "attributes").write_bytes(ATTRIBUTES)
    # Fetch by object ID without saving the URL, tokens, remote refs or a
    # FETCH_HEAD. Private access uses the caller's Git credential helper.
    git(tree, "fetch", "--quiet", "--no-tags", "--no-recurse-submodules", "--depth=1",
        "--no-write-fetch-head", "--", mirror.as_uri() if mirror else REPOSITORY, revision,
        protocol="file" if mirror else "https")
    git(tree, "checkout", "--quiet", "--no-recurse-submodules", "--detach", revision, "--")


def verify(tree, revision):
    metadata = tree / ".git"
    attrs = metadata / "info/attributes"
    if (tree.is_symlink() or not tree.is_dir() or metadata.is_symlink() or
            not metadata.is_dir() or attrs.is_symlink() or not attrs.is_file() or
            attrs.read_bytes() != ATTRIBUTES):
        raise ValueError("Unexpected cached WebKit checkout or conversion settings")
    if (metadata / "HEAD").read_text(encoding="ascii").strip() != revision:
        raise ValueError("Cached WebKit HEAD is not the detached pin")
    if git(tree, "rev-parse", "--verify", "HEAD^{commit}").strip() != revision.encode():
        raise ValueError("Cached WebKit revision mismatch")
    # Status can miss paths marked assume-unchanged or skip-worktree. Reject
    # those flags as well as staged, unstaged, untracked and ignored files.
    if (any(not row.startswith(b"H ") for row in git(tree, "ls-files", "-v").splitlines())
            or git(tree, "status", "--porcelain=v1", "--ignored", "--untracked-files=all",
                   "--ignore-submodules=none")):
        raise ValueError("Cached WebKit tree is dirty. Use a fresh WORK directory.")
    for name in REQUIRED:
        path = tree / name
        if path.is_symlink() or not path.is_file() or not path.stat().st_size:
            raise ValueError(f"Missing shared WebKit input: {name}")
    if (tree / "arm32/UPSTREAM").read_text(encoding="ascii").splitlines() != [UPSTREAM]:
        raise ValueError("Unexpected shared WebKit upstream revision or version")


def prepare(work):
    pin = PIN.read_text(encoding="ascii")
    if not re.fullmatch(r"[0-9a-f]{40}\n", pin):
        raise ValueError("webkit/revision must contain one lowercase full SHA and newline")
    revision = pin.strip()
    override = os.environ.get("OPENFLIP_WEBKIT_REPO")
    mirror = None
    if override is not None:
        mirror = Path(override)
        if not mirror.is_absolute() or override.startswith(("//", "\\\\")):
            raise ValueError("OPENFLIP_WEBKIT_REPO must be an absolute local repository path")
        mirror = mirror.resolve(strict=True)
        if not mirror.is_dir():
            raise ValueError("OPENFLIP_WEBKIT_REPO must be a directory")

    root = work / "webkit-src"
    if root.is_symlink():
        raise ValueError("Refusing a symlinked webkit-src directory")
    root.mkdir(parents=True, exist_ok=True)
    target = root / ("wpe-arm32-" + revision)
    manifest = {"source": target.name, "revision": revision, "upstream": UPSTREAM,
                "repository": REPOSITORY}
    with tempfile.TemporaryDirectory(dir=root, prefix=".openflip-") as scratch:
        temp = Path(scratch)
        if not target.exists() and not target.is_symlink():
            incoming = temp / "incoming"
            checkout(incoming, revision, mirror)
            verify(incoming, revision)
            if target.exists() or target.is_symlink():
                raise ValueError("WebKit checkout appeared during fetch. Retry the prepare step.")
            incoming.rename(target)
        else:
            verify(target, revision)
        # Publish the pointer last. A failed fetch or validation leaves the
        # previous manifest, other revisions and running builds untouched.
        marker = temp / "openflip-source.json"
        marker.write_text(json.dumps(manifest, indent=2) + "\n", encoding="ascii", newline="\n")
        marker.replace(root / marker.name)
    print(f"OpenFlip WebKit verified {target.name} ({UPSTREAM})")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("Usage: prepare-wpe.py WORK")
    try:
        prepare(Path(sys.argv[1]).resolve())
    except (OSError, ValueError) as exc:
        sys.exit(f"prepare-wpe: {exc}")
