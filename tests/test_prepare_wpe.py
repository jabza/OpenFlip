"""Offline source preparation tests. Only local temporary Git fixtures are used."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "scripts/prepare-wpe.py"
REPOSITORY = "https://github.com/jabza/webkit-wpe-arm32.git"
UPSTREAM = "5bc83b47b348071004f7a448ad3b07b684ffebe4 2.54.6+4"
SOLUTION = "Source/bmalloc/mimalloc/mimalloc/ide/vs2022/mimalloc.sln"
RAW = b"Microsoft Visual Studio Solution File\r\nTest\r\n"


class PrepareWPE(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temporary = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temporary.cleanup)
        cls.temp = Path(temporary.name).resolve()
        cls.repo = cls.temp / "local shared ARM32"
        cls.repo.mkdir()
        cls.env = {key: value for key, value in os.environ.items() if not key.startswith("GIT_")}
        cls.env.update(GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1", GIT_ALLOW_PROTOCOL="file",
                       OPENFLIP_WEBKIT_REPO=str(cls.repo), GIT_AUTHOR_NAME="Fixture",
                       GIT_COMMITTER_NAME="Fixture", GIT_AUTHOR_EMAIL="test@example.invalid",
                       GIT_COMMITTER_EMAIL="test@example.invalid")
        git = cls.git
        git(cls.repo, "init", "-q", "--template=", "-b", "main")
        git(cls.repo, "config", "core.autocrlf", "false")
        for path in ("CMakeLists.txt", "Source/cmake/OptionsWPE.cmake",
                     "Source/JavaScriptCore/CMakeLists.txt", "Source/WebKit/CMakeLists.txt",
                     "Source/WTF/wtf/PlatformEnable.h", "arm32/profiles/arm32.cmake",
                     "arm32/profiles/msm8905.cmake", "arm32/profiles/buildroot-clang.cmake", "arm32/profiles/msm8905.env",
                     "arm32/profiles/browsing.cmake", "arm32/profiles/browsing.tar.xz",
                     "arm32/test/bench.js", "arm32/test/wasmops.js",
                     "arm32/test/regexp-random.js", "arm32/test/wasm-random.js"):
            target = cls.repo / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(b"fixture\n")
        (cls.repo / "arm32/UPSTREAM").write_bytes((UPSTREAM + "\n").encode())
        (cls.repo / ".gitignore").write_bytes(b"*.ignored\n")
        (cls.repo / ".gitattributes").write_bytes(b"*.sln text\n")
        git(cls.repo, "add", "-A")
        # Reproduce the real upstream CRLF blob despite the text attribute.
        blob = git(cls.repo, "hash-object", "-w", "--no-filters", "--stdin", data=RAW)
        git(cls.repo, "update-index", "--add", "--cacheinfo", f"100644,{blob},{SOLUTION}")
        cls.first = cls.commit("initial")
        (cls.repo / "CMakeLists.txt").write_bytes(b"new revision\n")
        cls.second = cls.commit("second")
        (cls.repo / "arm32/UPSTREAM").write_bytes((UPSTREAM[:-1] + "5\n").encode())
        cls.bad_upstream = cls.commit("changed upstream")
        (cls.repo / "arm32/UPSTREAM").write_bytes((UPSTREAM + "\n").encode())
        (cls.repo / "arm32/profiles/msm8905.cmake").unlink()
        cls.tip = cls.commit("missing profile")

    @classmethod
    def git(cls, tree, *args, data=None):
        return subprocess.check_output(["git", *args], cwd=tree, env=cls.env, input=data).decode().strip()

    @classmethod
    def commit(cls, message):
        if message != "initial":
            cls.git(cls.repo, "add", "-A", "--", "CMakeLists.txt", "arm32")
        cls.git(cls.repo, "commit", "-qm", message)
        return cls.git(cls.repo, "rev-parse", "HEAD")

    def setUp(self):
        self.project = Path(tempfile.mkdtemp(dir=self.temp))
        (self.project / "scripts").mkdir()
        (self.project / "webkit").mkdir()
        self.script = self.project / "scripts/prepare-wpe.py"
        shutil.copyfile(SCRIPT, self.script)
        self.pin = self.project / "webkit/revision"
        self.pin.write_bytes((self.first + "\n").encode())
        self.work = self.project / "work"
        self.root = self.work / "webkit-src"
        self.target = self.root / ("wpe-arm32-" + self.first)
        self.marker = self.root / "openflip-source.json"

    def run_prepare(self, *, fail=None, mirror=None):
        env = self.env.copy()
        if mirror is not None:
            env["OPENFLIP_WEBKIT_REPO"] = str(mirror)
        result = subprocess.run([sys.executable, "-B", self.script, self.work], cwd=self.project,
                                env=env, text=True, capture_output=True, timeout=30)
        if fail:
            self.assertNotEqual(result.returncode, 0, result.stdout)
            self.assertIn(fail, result.stderr)
        else:
            self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(list(self.root.glob(".openflip-*")))

    def test_exact_detached_pin_raw_blobs_and_offline_reuse(self):
        self.run_prepare()
        self.assertEqual(json.loads(self.marker.read_text()), {
            "source": self.target.name, "revision": self.first,
            "upstream": UPSTREAM, "repository": REPOSITORY,
        })
        self.assertEqual(self.git(self.target, "rev-parse", "HEAD"), self.first)
        self.assertEqual(self.git(self.target, "branch", "--show-current"), "")
        self.assertEqual(self.git(self.target, "remote"), "")
        self.assertFalse((self.target / ".git/FETCH_HEAD").exists())
        self.assertNotIn("local shared ARM32", (self.target / ".git/config").read_text())
        self.assertEqual((self.target / SOLUTION).read_bytes(), RAW)
        self.assertEqual(self.git(self.target, "status", "--porcelain", "--ignored"), "")
        self.run_prepare(mirror=self.work)  # Existing directory, no repository to fetch from.
        self.assertEqual(self.git(self.repo, "rev-parse", "refs/heads/main"), self.tip)
        self.assertEqual(self.git(self.repo, "branch", "--show-current"), "main")

    def test_new_pin_does_not_rewrite_old_tree(self):
        self.run_prepare()
        self.pin.write_bytes((self.second + "\n").encode())
        self.run_prepare()
        new = self.root / ("wpe-arm32-" + self.second)
        self.assertEqual(json.loads(self.marker.read_text())["source"], new.name)
        self.assertEqual((new / "CMakeLists.txt").read_bytes(), b"new revision\n")
        self.assertEqual((self.target / "CMakeLists.txt").read_bytes(), b"fixture\n")

    def test_invalid_shared_tree_keeps_last_good_pointer(self):
        self.run_prepare()
        previous = self.marker.read_bytes()
        for commit, error in [(self.bad_upstream, "upstream"), (self.tip, "msm8905.cmake"),
                              ("0" * 40, "fetch failed")]:
            with self.subTest(commit=commit):
                self.pin.write_bytes((commit + "\n").encode())
                self.run_prepare(fail=error)
                self.assertEqual(self.marker.read_bytes(), previous)
                self.assertFalse((self.root / ("wpe-arm32-" + commit)).exists())

    def test_dirty_cache_is_never_repaired_in_place(self):
        self.run_prepare()
        previous = self.marker.read_bytes()
        for name in ("untracked", "hidden.ignored"):
            file = self.target / name
            file.write_bytes(b"unrelated data")
            self.run_prepare(fail="dirty")
            self.assertEqual(file.read_bytes(), b"unrelated data")
            file.unlink()
        self.git(self.target, "update-index", "--assume-unchanged", "CMakeLists.txt")
        file = self.target / "CMakeLists.txt"
        file.write_bytes(b"hidden change")
        self.run_prepare(fail="dirty")
        self.git(self.target, "update-index", "--no-assume-unchanged", "CMakeLists.txt")
        self.run_prepare(fail="dirty")
        self.git(self.target, "add", "CMakeLists.txt")
        self.run_prepare(fail="dirty")
        self.assertEqual(file.read_bytes(), b"hidden change")
        self.assertEqual(self.marker.read_bytes(), previous)

    def test_cache_identity_and_attributes(self):
        self.run_prepare()
        self.git(self.target, "switch", "-qc", "local-work")
        self.run_prepare(fail="detached pin")
        self.git(self.target, "switch", "--detach", "-q")
        (self.target / ".git/info/attributes").write_bytes(b"")
        self.run_prepare(fail="conversion settings")

    def test_malformed_pin_or_nonlocal_mirror_rejected(self):
        for value in ("main\n", self.first[:12] + "\n", self.first.upper() + "\n",
                      self.first, self.first + "\n\n"):
            self.pin.write_bytes(value.encode())
            self.run_prepare(fail="full SHA")
        self.pin.write_bytes((self.first + "\n").encode())
        for value in ("relative", "https://example.invalid/repo.git", "//server/mirror"):
            self.run_prepare(fail="absolute local", mirror=value)
        self.assertFalse(self.root.exists())


if __name__ == "__main__":
    unittest.main()
