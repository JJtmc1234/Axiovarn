# SPDX-License-Identifier: MIT
"""imgguard-level adversarial tests (T038, W08): drive imgguard.open_image_output directly.
Same rules as test_mkimage_refusals.py: fake targets, no device opened (device cases fake
stat under scratch). Locates imgguard.py via AXIOVARN_IMGGUARD, AXIOVARN_INSTALLER_TOOLS
or tools/installer; missing = FAIL. Host-tested only."""
import importlib.util, os, socket, stat, sys, unittest
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _mk
from _runner import main


def load():
    c = [os.environ.get("AXIOVARN_IMGGUARD")]
    for d in (os.environ.get("AXIOVARN_INSTALLER_TOOLS") or "").split(":"):
        c.append(os.path.join(d, "imgguard.py") if d else None)
    c.append(os.path.join(_mk.REPO, "tools/installer/imgguard.py"))
    for p in c:
        if p and os.path.isfile(p):
            sp = importlib.util.spec_from_file_location("imgguard_under_test", p)
            m = importlib.util.module_from_spec(sp)
            sp.loader.exec_module(m)
            return m
    return None


class G(unittest.TestCase):
    def setUp(self):
        import shutil, tempfile
        self.g = load()
        self.assertIsNotNone(self.g, "imgguard.py not found: FAIL, not skip")
        self.d = tempfile.mkdtemp(prefix="mkadv-g-", dir=_mk.scratch_root())
        self.addCleanup(shutil.rmtree, self.d, True)

    def p(self, *a):
        return os.path.join(self.d, *a)

    def refuse(self, path, overwrite=False, code=None):
        with self.assertRaises(self.g.ImgGuardError, msg="not refused: %r" % (path,)) as cm:
            fd, _ = self.g.open_image_output(path, overwrite)
            os.close(fd)
        if code:
            self.assertEqual(cm.exception.code, code)

    def ok(self, path, overwrite=False):
        fd, ident = self.g.open_image_output(path, overwrite)
        os.close(fd)
        return ident

    # --- control
    def test_control_new_file(self):
        self.ok(self.p("a.img"))
        self.assertEqual(stat.S_IMODE(os.stat(self.p("a.img")).st_mode), 0o600)

    # --- special files (real FIFO/socket/dir under scratch)
    def test_fifo_socket_dir(self):
        os.mkfifo(self.p("f"))
        s = socket.socket(socket.AF_UNIX); self.addCleanup(s.close); s.bind(self.p("s"))
        os.mkdir(self.p("d"))
        for n, c in (("f", "FIFO"), ("s", "SOCKET"), ("d", "DIRECTORY")):
            for ow in (False, True):
                self.refuse(self.p(n), ow, c)

    def test_device_types_via_fake_lstat(self):
        t = self.p("fake.img")
        real = os.lstat
        for mode, code in ((stat.S_IFBLK, "DEVICE"), (stat.S_IFCHR, "DEVICE")):
            def fl(p, *a, _m=mode, **k):
                if os.fspath(p) == t:
                    return os.stat_result((_m | 0o600,) + tuple(real(self.d))[1:])
                return real(p, *a, **k)
            opened = []
            ro = os.open
            def fo(p, *a, **k):
                if not isinstance(p, int) and os.fspath(p) == t:
                    opened.append(p); raise AssertionError("opened faked device")
                return ro(p, *a, **k)
            os.lstat, os.open = fl, fo
            try:
                self.refuse(t, True, code)
            finally:
                os.lstat, os.open = real, ro
            self.assertEqual(opened, [])

    def test_symlinks_never_followed(self):
        v = self.p("victim"); open(v, "wb").write(b"V" * 999)
        os.symlink(v, self.p("l")); os.symlink(self.p("gone"), self.p("dl"))
        os.symlink("/dev/axiovarn-fake-nvme9n1", self.p("dv"))
        for n in ("l", "dl", "dv"):
            for ow in (False, True):
                self.refuse(self.p(n), ow)
        self.assertEqual(open(v, "rb").read(), b"V" * 999)
        self.assertFalse(os.path.exists(self.p("gone")))

    def test_dev_names_refused(self):
        for t in ("/dev/axiovarn-fake-0", "/dev/disk/by-id/axiovarn-fake", "/dev/../dev/axiovarn-fake",
                  "/dev//axiovarn-fake", "/dev/shm/axiovarn-fake", "/dev", "/dev/"):
            self.refuse(t, True)

    def test_bad_paths(self):
        for t in ("", self.p("x") + "/", "\0", self.p("a\0b"), None, 5):
            self.refuse(t)

    # --- overwrite rules
    def test_non_image_never_overwritten(self):
        f = self.p("n.txt"); open(f, "wb").write(b"user data" * 50); h = _mk.sha(f)
        for ow in (False, True):
            self.refuse(f, ow)
            self.assertEqual(_mk.sha(f), h)

    def test_marker_rules(self):
        M, O = self.g.IMAGE_MARKER, self.g.MARKER_OFFSET
        for name, data in (("early", M + b"\0" * 200000), ("trunc", b"\0" * O + M[:-1]),
                           ("wrongcase", b"\0" * O + M.lower()), ("off1", b"\0" * (O + 1) + M)):
            f = self.p(name); open(f, "wb").write(data); h = _mk.sha(f)
            self.refuse(f, True, "NOT_IMAGE")
            self.assertEqual(_mk.sha(f), h, name)
        f = self.p("real"); open(f, "wb").write(b"\0" * O + M + b"\0" * 100)
        self.refuse(f, False, "EXISTS")
        self.ok(f, True)
        self.assertEqual(os.path.getsize(f), 0)

    def test_empty_file(self):
        f = self.p("e"); open(f, "wb").close()
        self.refuse(f, False, "EXISTS")
        self.ok(f, True)

    def test_create_stamp_then_reuse(self):
        f = self.p("m.img"); fd, _ = self.g.open_image_output(f)
        os.ftruncate(fd, 1 << 20); self.g.stamp_marker(fd); os.close(fd)
        self.refuse(f, False, "EXISTS"); self.ok(f, True)

    # --- L09 rulings: normalise first, then check; hardlinks refused; symlinked parent allowed
    def test_relative_paths_normalised_and_work(self):
        old = os.getcwd(); os.chdir(self.d); os.mkdir("sub")
        try:
            for t in ("rel.img", "./rel2.img", "sub/rel3.img"):
                self.ok(t)
                self.assertTrue(os.path.isfile(self.p(os.path.normpath(t))))
        finally:
            os.chdir(old)

    def test_dotdot_dot_doubleslash_normalised(self):
        os.mkdir(self.p("a"))
        for t, f in ((self.p("a", "..", "n1.img"), "n1.img"), (self.d + "/./n2.img", "n2.img"),
                     (self.d + "//n3.img", "n3.img")):
            self.ok(t)
            self.assertTrue(os.path.isfile(self.p(f)), f)

    def test_dev_spellings_refused_after_normalisation(self):
        for t in ("/dev/../dev/axiovarn-fake", "/dev/./axiovarn-fake", "/tmp/../dev/axiovarn-fake",
                  "../" * 40 + "dev/axiovarn-fake", "/dev/shm/../axiovarn-fake", "/dev/."):
            self.refuse(t, True)

    def test_relative_dev_spelling_from_cwd_dev_refused(self):
        # chdir into /dev only to resolve a relative name; nothing under /dev is opened
        # (a missing name there is refused before creation). Skipped never: /dev always exists.
        old = os.getcwd(); os.chdir("/dev")
        try:
            self.refuse("axiovarn-fake-rel", True, "DEV_PATH")
            self.refuse("../dev/axiovarn-fake-rel", True, "DEV_PATH")
        finally:
            os.chdir(old)

    def test_symlinked_parent_into_scratch_allowed(self):
        os.mkdir(self.p("real")); os.symlink(self.p("real"), self.p("ld"))
        self.ok(self.p("ld", "x.img"))
        self.assertEqual(os.listdir(self.p("real")), ["x.img"])

    def test_symlinked_parent_resolving_under_dev_refused(self):
        os.symlink("/dev", self.p("ldev"))
        self.refuse(self.p("ldev", "axiovarn-fake-nvme0n1"), True, "DEV_PATH")
        self.refuse(self.p("ldev", "..", "dev", "axiovarn-fake-2"), True)

    def test_hardlinked_existing_refused_with_and_without_flag(self):
        v = self.p("hv"); open(v, "wb").write(b"\0" * self.g.MARKER_OFFSET + self.g.IMAGE_MARKER)
        os.link(v, self.p("hl.img")); h = _mk.sha(v)
        for ow in (False, True):
            self.refuse(self.p("hl.img"), ow)
            self.assertEqual(_mk.sha(v), h)
            self.assertEqual(_mk.sha(self.p("hl.img")), h)

    # --- TOCTOU
    def test_toctou_swap_after_lstat_new_file(self):
        v = self.p("victim"); open(v, "wb").write(b"V" * 4096); h = _mk.sha(v)
        t = self.p("t.img"); real = os.lstat
        done = []
        def fl(p, *a, **k):
            try:
                return real(p, *a, **k)
            finally:
                if not isinstance(p, int) and os.fspath(p) == t and not done:
                    done.append(1); os.symlink(v, t)    # appears right after the "missing" lstat
        os.lstat = fl
        try:
            self.refuse(t)
        finally:
            os.lstat = real
        self.assertEqual(_mk.sha(v), h)

    def test_toctou_swap_existing_for_symlink(self):
        v = self.p("victim"); open(v, "wb").write(b"V" * 4096); h = _mk.sha(v)
        t = self.p("t2.img"); open(t, "wb").close(); real = os.lstat
        done = []
        def fl(p, *a, **k):
            r = real(p, *a, **k)
            if not isinstance(p, int) and os.fspath(p) == t and not done:
                done.append(1); os.unlink(t); os.symlink(v, t)
            return r
        os.lstat = fl
        try:
            self.refuse(t, True)
        finally:
            os.lstat = real
        self.assertEqual(_mk.sha(v), h)

    def test_check_still_same(self):
        f = self.p("c.img"); fd, ident = self.g.open_image_output(f); os.close(fd)
        self.g.check_still_same(f, ident)
        os.unlink(f); open(f, "wb").close()
        with self.assertRaises(self.g.ImgGuardError):
            self.g.check_still_same(f, ident)
        os.unlink(f); os.symlink(self.p("zz"), f)
        with self.assertRaises(self.g.ImgGuardError):
            self.g.check_still_same(f, ident)


if __name__ == "__main__":
    main()
