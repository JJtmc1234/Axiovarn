# SPDX-License-Identifier: MIT
"""Host tests for tools/ax/axstage.py (T039, W04).

Run: python3 -m unittest tests/ax/test_axstage.py
Scratch: ~/.cache/axiovarn/ax-tests (override AX_TEST_TMP), private mkdtemp subdir,
removed in tearDown. Kills use SIGKILL only. Nothing touches the host root.
Evidence label: host-tested (no QEMU). W09 owns the transaction-level tests.
"""
import os
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.join(os.path.dirname(os.path.dirname(HERE)), "tools", "ax")
sys.path.insert(0, TOOLS)
import axpkg  # noqa: E402
import axstage as S  # noqa: E402

try:
    import axsandbox  # noqa: E402
except ImportError:  # W01's module may not be on this branch yet
    axsandbox = None

MAGIC = "axiovarn-ax-root 1\n"
AXINFO = ("Format: 1\nName: hello\nVersion: 1.0-1\nArch: x86_64\nSummary: t\n"
          "License: MIT\nMaintainer: a <a@b.c>\n")


def put(path, text):
    with open(path, "w") as f:
        f.write(text)


def scratch_base():
    base = os.path.expanduser(os.environ.get("AX_TEST_TMP", "~/.cache/axiovarn/ax-tests"))
    os.makedirs(base, exist_ok=True)
    return base


class Base(unittest.TestCase):
    def setUp(self):
        self.T = tempfile.mkdtemp(prefix="axstage-", dir=scratch_base())
        self.addCleanup(shutil.rmtree, self.T, True)
        self.root = os.path.join(self.T, "root")
        os.makedirs(os.path.join(self.root, "var/lib/ax/staging"))
        with open(os.path.join(self.root, ".ax-root"), "w") as f:
            f.write(MAGIC)
        self.pkg = self.build_pkg()
        self.stage = os.path.join(self.root, "var/lib/ax/staging/t1")
        self.undo = os.path.join(self.root, "var/lib/ax/snapshots/t1/undo")

    def build_pkg(self, links=()):
        src = os.path.join(self.T, "src")
        os.makedirs(src + "/root/usr/bin")
        os.makedirs(src + "/root/etc")
        os.makedirs(src + "/scripts")
        with open(src + "/root/usr/bin/hello", "w") as f:
            f.write("#!/bin/sh\necho hi\n")
        os.chmod(src + "/root/usr/bin/hello", 0o755)
        with open(src + "/root/etc/hello.conf", "w") as f:
            f.write("a=1\n")
        os.symlink("hello", src + "/root/usr/bin/hi")
        for name, target in links:
            os.symlink(target, src + "/root/usr/bin/" + name)
        with open(src + "/scripts/post-install", "w") as f:
            f.write("#!/bin/sh\ntrue\n")
        os.chmod(src + "/scripts/post-install", 0o755)
        with open(src + "/AXINFO", "w") as f:
            f.write(AXINFO)
        with open(src + "/AXCONFIG", "w") as f:
            f.write("/etc/hello.conf\n")
        out = os.path.join(self.T, "out")
        os.makedirs(out)
        return axpkg.build(src, out)

    def extract(self):
        return S.extract(self.pkg, self.stage, self.root)

    def entry(self, m, rel):
        return [e for e in m.files if e.rel == rel][0]

    def read(self, rel):
        with open(os.path.join(self.root, rel)) as f:
            return f.read()

    def write(self, rel, text):
        p = os.path.join(self.root, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w") as f:
            f.write(text)

    def leftovers(self):
        """Everything under root except the fixture (.ax-root and var/)."""
        out = []
        for d, ds, fs in os.walk(self.root):
            for n in ds + fs:
                rel = os.path.relpath(os.path.join(d, n), self.root)
                if rel != ".ax-root" and rel.split("/")[0] != "var":
                    out.append(rel)
        return sorted(out)


class ExtractPlace(Base):
    def test_extract_manifest(self):
        m = self.extract()
        self.assertEqual([e.rel for e in m.config_entries()], ["etc/hello.conf"])
        self.assertEqual(m.scripts, ["post-install"])
        self.assertEqual(S.load_manifest(self.stage).info["Name"], "hello")
        self.assertEqual([e.kind for e in m.order()][-1], "l")

    def test_place_then_full_rollback_leaves_clean_root(self):
        m = self.extract()
        for e in m.order():
            S.place(self.root, self.stage, e, self.undo)
        self.assertIn("echo hi", self.read("usr/bin/hello"))
        self.assertEqual(stat.S_IMODE(os.stat(self.root + "/usr/bin/hello").st_mode), 0o755)
        self.assertEqual(os.readlink(self.root + "/usr/bin/hi"), "hello")
        for e in reversed(m.order()):
            S.undo_place(self.root, e.rel, self.undo)
        self.assertEqual(self.leftovers(), [])
        for e in reversed(m.order()):  # idempotent
            self.assertEqual(S.undo_place(self.root, e.rel, self.undo), "noop")

    def test_replace_existing_then_undo_restores_old(self):
        m = self.extract()
        self.write("usr/bin/hello", "OLD\n")
        S.place(self.root, self.stage, self.entry(m, "usr/bin/hello"), self.undo)
        self.assertIn("echo hi", self.read("usr/bin/hello"))
        self.assertEqual(S.undo_place(self.root, "usr/bin/hello", self.undo), "restored")
        self.assertEqual(self.read("usr/bin/hello"), "OLD\n")

    def test_axnew_and_axsave(self):
        m = self.extract()
        self.write("etc/hello.conf", "user\n")
        cfg = m.config_entries()[0]
        S.place(self.root, self.stage, cfg, self.undo, suffix=".axnew")
        self.assertEqual(self.read("etc/hello.conf"), "user\n")
        self.assertEqual(self.read("etc/hello.conf.axnew"), "a=1\n")
        self.assertEqual(S.copy_aside(self.root, "etc/hello.conf", ".axsave", self.undo), "copied")
        self.assertEqual(self.read("etc/hello.conf.axsave"), "user\n")
        self.assertEqual(S.copy_aside(self.root, "etc/none", ".axsave", self.undo), "missing")
        self.assertEqual(S.undo_place(self.root, "etc/hello.conf", self.undo, suffix=".axnew"), "removed")
        self.assertFalse(os.path.exists(self.root + "/etc/hello.conf.axnew"))

    def test_reserved_suffix_rejected(self):
        e = S.Entry("etc/x.axnew", "f", 0o644, "0")
        with self.assertRaises(S.StageError) as c:
            S.place(self.root, self.stage, e, self.undo)
        self.assertEqual(c.exception.code, "E_PATH")

    def test_unplace_and_undo(self):
        m = self.extract()
        h = self.entry(m, "usr/bin/hello")
        self.write("usr/bin/hello", "OLD\n")
        self.assertEqual(S.unplace(self.root, "usr/bin/hello", self.undo, expect_sha256=h.sha256), "removed-modified")
        self.assertFalse(os.path.exists(self.root + "/usr/bin/hello"))
        self.assertEqual(S.undo_unplace(self.root, "usr/bin/hello", self.undo), "restored")
        self.assertEqual(self.read("usr/bin/hello"), "OLD\n")
        self.assertEqual(S.unplace(self.root, "usr/bin/zzz", self.undo), "missing")
        self.assertEqual(S.unplace(self.root, "usr/bin", self.undo), "kept")

    def test_directory_unplace_and_undo(self):
        os.makedirs(self.root + "/opt/x", mode=0o750)
        self.assertEqual(S.unplace(self.root, "opt/x", self.undo), "removed")
        self.assertFalse(os.path.exists(self.root + "/opt/x"))
        self.assertEqual(S.undo_unplace(self.root, "opt/x", self.undo), "restored")
        self.assertEqual(stat.S_IMODE(os.stat(self.root + "/opt/x").st_mode), 0o750)


class Refusals(Base):
    def code(self, fn, *a, **k):
        with self.assertRaises(S.StageError) as c:
            fn(*a, **k)
        return c.exception.code

    def test_symlink_in_destination_path(self):
        m = self.extract()
        h = self.entry(m, "usr/bin/hello")
        os.symlink("/", self.root + "/evil")
        e = S.Entry("evil/x", "f", 0o644, h.sha256, h.size)
        self.assertEqual(self.code(S.place, self.root, self.stage, e, self.undo), "E_PATH")

    def test_symlink_obstacle_is_always_e_path(self):
        """L12 ruling: a symlink anywhere in a payload path is E_PATH in place,
        unplace and lstat_in_root; E_PLACE is for non-symlink clashes."""
        m = self.extract()
        h = self.entry(m, "usr/bin/hello")
        os.makedirs(self.root + "/real/bin")
        os.symlink("real", self.root + "/usr")          # /usr is a symlink
        # package directory entry whose path is a symlink
        self.assertEqual(self.code(S.place, self.root, self.stage, self.entry(m, "usr"), self.undo), "E_PATH")
        # file below the symlinked directory
        self.assertEqual(self.code(S.place, self.root, self.stage, h, self.undo), "E_PATH")
        self.assertEqual(self.code(S.unplace, self.root, "usr/bin/hello", self.undo), "E_PATH")
        self.assertEqual(self.code(S.unplace, self.root, "usr", self.undo, kind="d"), "E_PATH")
        self.assertEqual(self.code(S.lstat_in_root, self.root, "usr/bin/hello"), "E_PATH")
        self.assertTrue(os.path.islink(self.root + "/usr"))       # untouched
        self.assertEqual(os.listdir(self.root + "/real/bin"), [])  # nothing written through it
        # a symlink at a deeper component
        os.unlink(self.root + "/usr")
        os.makedirs(self.root + "/usr")
        os.symlink("../real/bin", self.root + "/usr/bin")
        self.assertEqual(self.code(S.place, self.root, self.stage, h, self.undo), "E_PATH")
        self.assertEqual(self.code(S.lstat_in_root, self.root, "usr/bin/hello"), "E_PATH")

    def test_non_symlink_clashes_stay_e_place(self):
        m = self.extract()
        h = self.entry(m, "usr/bin/hello")
        self.write("usr", "i am a file\n")                 # parent component is a regular file
        self.assertEqual(self.code(S.place, self.root, self.stage, h, self.undo), "E_PLACE")
        self.assertEqual(self.code(S.place, self.root, self.stage, self.entry(m, "usr"), self.undo), "E_PLACE")
        self.assertEqual(self.code(S.lstat_in_root, self.root, "usr/bin/hello"), "E_PLACE")
        self.assertEqual(S.unplace(self.root, "usr/bin/hello", self.undo), "missing")

    def test_lstat_in_root(self):
        self.write("etc/a", "x")
        self.assertTrue(stat.S_ISREG(S.lstat_in_root(self.root, "etc/a").st_mode))
        self.assertIsNone(S.lstat_in_root(self.root, "etc/missing"))
        self.assertIsNone(S.lstat_in_root(self.root, "nodir/x"))
        os.symlink("a", self.root + "/etc/l")              # final component symlink is returned, not followed
        self.assertTrue(stat.S_ISLNK(S.lstat_in_root(self.root, "etc/l").st_mode))

    def test_directory_in_the_way(self):
        m = self.extract()
        h = self.entry(m, "usr/bin/hello")
        os.makedirs(self.root + "/blocker")
        e = S.Entry("blocker", "f", 0o644, h.sha256, h.size)
        self.assertEqual(self.code(S.place, self.root, self.stage, e, self.undo), "E_PLACE")

    def test_host_root_refused(self):
        m = self.extract()
        self.assertEqual(self.code(S.place, "/", self.stage, self.entry(m, "usr/bin/hello"), self.undo), "E_PATH")

    def test_stagedir_outside_staging(self):
        self.assertEqual(self.code(S.extract, self.pkg, os.path.join(self.T, "elsewhere"), self.root), "E_STAGE")

    def test_stagedir_not_empty(self):
        os.makedirs(self.stage)
        open(os.path.join(self.stage, "x"), "w").close()
        self.assertEqual(self.code(S.extract, self.pkg, self.stage, self.root), "E_STAGE")

    def test_escaping_relative_symlink(self):
        pkg = self.build_pkg_links([("l", "../../../../etc/passwd")])
        self.assertEqual(self.code(S.extract, pkg, self.stage, self.root), "E_PATH")
        self.assertFalse(os.path.exists(self.stage))

    def test_absolute_symlink_target(self):
        pkg = self.build_pkg_links([("l", "/etc/passwd")])
        self.assertEqual(self.code(S.extract, pkg, self.stage, self.root), "E_PATH")

    def test_inside_relative_symlink_ok(self):
        pkg = self.build_pkg_links([("l", "../lib/x")])
        S.extract(pkg, self.stage, self.root)

    def test_tampered_archive_is_refused(self):
        with open(self.pkg, "r+b") as f:
            f.seek(-40, os.SEEK_END)
            b = f.read(1)
            f.seek(-40, os.SEEK_END)
            f.write(bytes([b[0] ^ 0xFF]))
        self.assertIn(self.code(S.extract, self.pkg, self.stage, self.root), ("E_VERIFY", "E_STAGE"))
        self.assertFalse(os.path.exists(self.stage))

    def build_pkg_links(self, links):
        shutil.rmtree(os.path.join(self.T, "src"), ignore_errors=True)
        shutil.rmtree(os.path.join(self.T, "out"), ignore_errors=True)
        return self.build_pkg(links)


class MarkerRules(Base):
    """axstage must refuse exactly the roots axsandbox refuses."""

    def make_roots(self):
        roots = {}
        d = os.path.join(self.T, "r-nomarker")
        os.makedirs(d)
        roots["no marker"] = d
        d = os.path.join(self.T, "r-empty")
        os.makedirs(d)
        open(os.path.join(d, ".ax-root"), "w").close()
        roots["empty marker"] = d
        d = os.path.join(self.T, "r-wrongmagic")
        os.makedirs(d)
        with open(os.path.join(d, ".ax-root"), "w") as f:
            f.write("something else\n")
        roots["wrong magic"] = d
        d = os.path.join(self.T, "r-dirmarker")
        os.makedirs(os.path.join(d, ".ax-root"))
        roots["marker is a directory"] = d
        d = os.path.join(self.T, "r-linkmarker")
        os.makedirs(d)
        good = os.path.join(self.T, "goodmarker")
        with open(good, "w") as f:
            f.write(MAGIC)
        os.symlink(good, os.path.join(d, ".ax-root"))
        roots["marker is a symlink"] = d
        roots["host root"] = "/"
        return roots

    def test_bad_roots_refused(self):
        for label, r in self.make_roots().items():
            with self.assertRaises(S.StageError, msg=label):
                S._root_path(r)

    def test_good_root_accepted(self):
        self.assertEqual(S._root_path(self.root), os.path.realpath(self.root))

    @unittest.skipIf(axsandbox is None, "tools/ax/axsandbox.py (W01) is not on this branch")
    def test_same_verdict_as_axsandbox(self):
        for label, r in self.make_roots().items():
            with self.assertRaises(axsandbox.SandboxError, msg="axsandbox accepted: " + label):
                axsandbox.Root(r)
        axsandbox.Root(self.root)


class Sweep(Base):
    def test_sweep_nothing_logged(self):
        self.assertEqual(S.sweep(self.root), [])

    def test_sweep_removes_stray_temp_after_place(self):
        m = self.extract()
        S.place(self.root, self.stage, self.entry(m, "usr"), self.undo)
        S.place(self.root, self.stage, self.entry(m, "usr/bin"), self.undo)
        S.place(self.root, self.stage, self.entry(m, "usr/bin/hello"), self.undo)
        stray = self.root + "/usr/bin/.axtmp-123-abcdef"
        put(stray, "partial")
        other = self.root + "/usr/bin/.axtmpfoo"  # not our prefix pattern with dash: must survive
        put(other, "keep")
        self.assertEqual(S.sweep(self.root), ["usr/bin/.axtmp-123-abcdef"])
        self.assertFalse(os.path.exists(stray))
        self.assertTrue(os.path.exists(other))
        self.assertEqual(S.sweep(self.root), [])

    def test_sweep_after_sigkill_mid_write(self):
        m = self.extract()
        S.place(self.root, self.stage, self.entry(m, "usr"), self.undo)
        S.place(self.root, self.stage, self.entry(m, "usr/bin"), self.undo)
        code = (
            "import os, signal, sys\n"
            "sys.path.insert(0, %r)\n"
            "import axstage as S\n"
            "def die(src, pfd, tmp, *a):\n"
            "    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600, dir_fd=pfd)\n"
            "    os.write(fd, b'half')\n"
            "    os.kill(os.getpid(), signal.SIGKILL)\n"
            "S._copy_to_temp = die\n"
            "m = S.load_manifest(%r)\n"
            "e = [x for x in m.files if x.rel == 'usr/bin/hello'][0]\n"
            "S.place(%r, %r, e, %r)\n" % (TOOLS, self.stage, self.root, self.stage, self.undo))
        p = subprocess.run([sys.executable, "-I", "-c", code])
        self.assertEqual(p.returncode, -signal.SIGKILL)
        left = [n for n in os.listdir(self.root + "/usr/bin") if n.startswith(".axtmp-")]
        self.assertEqual(len(left), 1)
        self.assertEqual(S.sweep(self.root), ["usr/bin/" + left[0]])
        self.assertEqual(os.listdir(self.root + "/usr/bin"), [])
        # the interrupted place is rolled back by undo_place (path was marked new)
        self.assertEqual(S.undo_place(self.root, "usr/bin/hello", self.undo), "removed")


if __name__ == "__main__":
    unittest.main()
