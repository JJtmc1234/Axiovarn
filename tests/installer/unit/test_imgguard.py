#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Host tests for imgguard. Scratch: private mkdtemp under $AXIOVARN_SCRATCH (default ~/.cache/axiovarn/scratch), removed after each test. No device node is opened
(devices are only named in paths that must be refused by stat/path)."""
import os, shutil, socket, sys, tempfile, unittest
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "..", "tools", "installer"))
import imgguard as G

BASE = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))


class T(unittest.TestCase):
    def setUp(self):
        os.makedirs(BASE, exist_ok=True)
        self.d = tempfile.mkdtemp(dir=BASE)
        self.addCleanup(shutil.rmtree, self.d, True)

    def p(self, n): return os.path.join(self.d, n)

    def refused(self, path, code, **kw):
        with self.assertRaises(G.ImgGuardError) as c:
            fd, _ = G.open_image_output(path, **kw)
            os.close(fd)
        self.assertEqual(c.exception.code, code)

    def test_new_file(self):
        fd, ident = G.open_image_output(self.p("a.img"))
        G.stamp_marker(fd); os.close(fd)
        self.assertEqual(oct(os.stat(self.p("a.img")).st_mode & 0o777), "0o600")
        G.check_still_same(self.p("a.img"), ident)

    def test_dev_paths(self):
        for x in ("/dev/null", "/dev/sda", "/dev/disk/by-id/x", "/dev/shm/x.img", "/dev/../dev/zero"):
            self.refused(x, "DEV_PATH", overwrite=True)
        self.refused("/dev", "DEV_PATH")

    def test_symlink_to_dev_and_to_file(self):
        os.symlink("/dev/null", self.p("l")); self.refused(self.p("l"), "SYMLINK", overwrite=True)
        open(self.p("r"), "w").close(); os.symlink(self.p("r"), self.p("l2"))
        self.refused(self.p("l2"), "SYMLINK", overwrite=True)
        os.symlink(self.p("nonexist"), self.p("dangling")); self.refused(self.p("dangling"), "SYMLINK")
        self.assertFalse(os.path.exists(self.p("nonexist")))

    def test_symlinked_parent_into_dev(self):
        os.symlink("/dev", self.p("dd")); self.refused(self.p("dd/x.img"), "DEV_PATH")

    def test_fifo_socket_dir(self):
        os.mkfifo(self.p("f")); self.refused(self.p("f"), "FIFO", overwrite=True)
        s = socket.socket(socket.AF_UNIX); s.bind(self.p("s")); self.addCleanup(s.close)
        self.refused(self.p("s"), "SOCKET", overwrite=True)
        os.mkdir(self.p("dir")); self.refused(self.p("dir"), "DIRECTORY", overwrite=True)
        self.refused(self.p("dir") + "/", "DIRECTORY")

    def test_existing_requires_flag(self):
        open(self.p("e"), "w").close(); self.refused(self.p("e"), "EXISTS")

    def test_existing_foreign_file(self):
        with open(self.p("doc"), "wb") as f: f.write(b"precious")
        self.refused(self.p("doc"), "NOT_IMAGE", overwrite=True)
        with open(self.p("doc"), "rb") as f: self.assertEqual(f.read(), b"precious")

    def test_overwrite_empty_and_marked(self):
        open(self.p("e"), "w").close()
        fd, _ = G.open_image_output(self.p("e"), overwrite=True); os.close(fd)
        fd, _ = G.open_image_output(self.p("m")); G.stamp_marker(fd)
        os.pwrite(fd, b"x" * 100, 0x20000); os.close(fd)
        fd, _ = G.open_image_output(self.p("m"), overwrite=True); os.close(fd)
        self.assertEqual(os.path.getsize(self.p("m")), 0)

    def test_marker_wrong_offset_refused(self):
        with open(self.p("w"), "wb") as f:
            f.write(G.IMAGE_MARKER)
        self.refused(self.p("w"), "NOT_IMAGE", overwrite=True)

    def test_bad_paths(self):
        for x in ("", "a\0b", None, 5):
            self.refused(x, "BAD_PATH")

    def test_recheck_detects_swap(self):
        fd, ident = G.open_image_output(self.p("a")); os.close(fd)
        os.unlink(self.p("a")); os.symlink("/dev/null", self.p("a"))
        with self.assertRaises(G.ImgGuardError) as c: G.check_still_same(self.p("a"), ident)
        self.assertEqual(c.exception.code, "SYMLINK")
        os.unlink(self.p("a")); open(self.p("a"), "w").close()
        with self.assertRaises(G.ImgGuardError) as c: G.check_still_same(self.p("a"), ident)
        self.assertEqual(c.exception.code, "RACE")

    def test_hardlink_refused(self):
        fd, _ = G.open_image_output(self.p("m")); G.stamp_marker(fd); os.close(fd)
        os.link(self.p("m"), self.p("m2"))
        self.refused(self.p("m"), "HARDLINK"); self.refused(self.p("m"), "HARDLINK", overwrite=True)
        self.refused(self.p("m2"), "HARDLINK", overwrite=True)

    def test_hardlink_detected_on_recheck(self):
        fd, ident = G.open_image_output(self.p("a")); os.close(fd)
        os.link(self.p("a"), self.p("b"))
        with self.assertRaises(G.ImgGuardError): G.check_still_same(self.p("a"), ident)

    def test_symlinked_parent_allowed(self):
        os.mkdir(self.p("real")); os.symlink(self.p("real"), self.p("lnk"))
        fd, _ = G.open_image_output(self.p("lnk/x.img")); os.close(fd)
        self.assertTrue(os.path.exists(self.p("real/x.img")))

    def test_relative_dot_dotdot_slashes(self):
        os.mkdir(self.p("sub"))
        old = os.getcwd(); os.chdir(self.d); self.addCleanup(os.chdir, old)
        fd, _ = G.open_image_output("./sub/../r.img"); os.close(fd)
        fd, _ = G.open_image_output("sub//s.img"); os.close(fd)
        self.assertTrue(os.path.exists(self.p("r.img")) and os.path.exists(self.p("sub/s.img")))
        self.assertEqual(G.resolve_output_path("sub//s.img"), os.path.realpath(self.p("sub/s.img")))
        for bad in (".", "..", "sub/.", "sub/.."):
            self.refused(bad, "DIRECTORY")

    def test_dev_spellings(self):
        for x in ("//dev/x", "///dev/x", "/dev//x", "/dev/./x", "/dev/../dev/x", "/./dev/x", "/tmp/../dev/x"):
            self.refused(x, "DEV_PATH", overwrite=True)
        os.chdir("/dev"); self.addCleanup(os.chdir, os.path.expanduser("~"))
        self.refused("x.img", "DEV_PATH"); self.refused("../dev/x.img", "DEV_PATH")

    def test_dotdot_through_symlink_uses_kernel_meaning(self):
        # lnk -> /dev ; lnk/../x.img means /x.img for the kernel, not self.d/x.img
        os.symlink("/dev", self.p("lnk"))
        self.assertEqual(G.resolve_output_path(self.p("lnk/../x.img")), "/x.img")

    def test_hardlink_added_between_lstat_and_open(self):
        # simulate the race: the link appears after lstat, before the reopen
        fd, _ = G.open_image_output(self.p("m")); G.stamp_marker(fd); os.close(fd)
        real, n = os.open, []
        def hook(p, fl, *a, **k):
            if fl & G.O_PATH and not n:
                n.append(1); os.link(self.p("m"), self.p("m2"))
            return real(p, fl, *a, **k)
        os.open = hook
        try: self.refused(self.p("m"), "HARDLINK", overwrite=True)
        finally: os.open = real
        self.assertGreater(os.path.getsize(self.p("m")), 0)   # not truncated

    def test_sys_proc_run_refused_and_untouched(self):
        real, seen = os.open, []
        def spy(p, *a, **k): seen.append(str(p)); return real(p, *a, **k)
        names = ("/sys/block/x.img", "/proc/axiovarn-fake.img", "/run/x.img", "/sys", "/proc/self/x", "/run/./x",
                 "//run/x.img", "/tmp/../run/x.img", "/sys/../proc/x.img")
        os.open = spy
        try:
            for x in names:
                for ow in (False, True):
                    self.refused(x, "DEV_PATH", overwrite=ow)
            for top in ("/sys", "/proc", "/run"):
                ln = self.p("to" + top[1:]); os.symlink(top, ln)
                self.refused(ln + "/axiovarn-fake.img", "DEV_PATH")
                self.refused(ln + "/sub/../axiovarn-fake.img", "DEV_PATH")
        finally:
            os.open = real
        self.assertEqual(seen, [])
        for x in ("/proc/axiovarn-fake.img", "/run/x.img", "/sys/block/x.img"):
            self.assertFalse(os.path.lexists(x), x)

    def test_never_opens_device(self):
        # spy on os.open: no refused path may reach it
        real, seen = os.open, []
        def spy(p, *a, **k): seen.append(str(p)); return real(p, *a, **k)
        os.open = spy
        try:
            for x in ("/dev/null", "/dev/zero"):
                try: G.open_image_output(x, overwrite=True)
                except G.ImgGuardError: pass
            os.symlink("/dev/null", self.p("l"))
            try: G.open_image_output(self.p("l"), overwrite=True)
            except G.ImgGuardError: pass
        finally:
            os.open = real
        self.assertEqual(seen, [])


if __name__ == "__main__":
    unittest.main()
