# SPDX-License-Identifier: MIT
"""Adversarial refusal tests for mkimage (T038, W08). Host-tested only, no QEMU.
Fake targets only; see _mk.py for the rule and the assumed CLI contract. A refusal means a
non-zero exit, a clean message (no traceback), no hang, and the target untouched."""
import os, socket, stat, sys, unittest
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _mk
from _runner import main

GOOD = 64 * 1024 * 1024         # sparse; W01 minimum is ESP 36 MiB + root 8 MiB plus GPT/gaps


class PositiveControl(_mk.MkCase):
    def test_fresh_path_is_accepted(self):
        """Without this, an mkimage that refuses everything would pass every test below."""
        img = self.p("ok.img")
        r = self.run_mk(img, GOOD)
        self.assertEqual(r.rc, 0, "positive control failed (mkimage or its tools missing?):\n" + r.err)
        self.assertTrue(os.path.isfile(img))
        self.assertEqual(os.path.getsize(img), GOOD)


class DeviceRefusals(_mk.MkCase):
    """No device is opened. The path is under scratch and stat is faked; the harness aborts
    any open() of it, so a mkimage that gets that far is caught as exit 99."""

    def _fake(self, kind):
        t = self.p("fakedev.img")
        r = self.run_trap(_mk.build_args(t, GOOD), fake_stat=kind, target=t)
        self.assertEqual(r.trap["opens"], [], "mkimage tried to open a %s target: %s" % (kind, r.trap["opens"]))
        self.assertNotEqual(r.rc, 99)
        self.assertRefusedCleanly(r, kind)
        self.assertFalse(os.path.exists(t), "refused run must not create the target")

    def test_block_device_stat(self):
        self._fake("blk")

    def test_char_device_stat(self):
        self._fake("chr")

    def test_fifo_stat(self):
        self._fake("fifo")

    def test_socket_stat(self):
        self._fake("sock")

    def test_symlink_stat(self):
        self._fake("lnk")

    def test_dev_paths_refused_before_any_open(self):
        # Nonexistent names under /dev: creation would fail anyway for a normal user, and the
        # trap aborts any open. Existing device nodes are deliberately never used.
        for t in ("/dev/axiovarn-fake-nvme0n1", "/dev/disk/by-id/axiovarn-fake-0",
                  "/dev/../dev/axiovarn-fake-1", "/dev//axiovarn-fake-2", "/dev/shm/axiovarn-fake-3"):
            with self.subTest(path=t):
                r = self.run_trap(_mk.build_args(t, GOOD), target=t)
                self.assertEqual(r.trap["opens"], [], "opened %s" % t)
                self.assertRefusedCleanly(r, t)

    def test_symlink_to_device_name_refused(self):
        # Symlink inside scratch pointing at a NONEXISTENT /dev name. mkimage must refuse a
        # symlink target as such; it is never followed to anything real.
        link = self.p("dev-link.img")
        os.symlink("/dev/axiovarn-fake-nvme9n1", link)
        r = self.run_mk(link, GOOD)
        self.assertRefusedCleanly(r, "symlink to /dev name")
        self.assertTrue(os.path.islink(link))
        self.assertEqual(os.readlink(link), "/dev/axiovarn-fake-nvme9n1")


class SpecialFileRefusals(_mk.MkCase):
    def test_fifo_real_refused_without_hanging(self):
        f = self.p("pipe.img")
        os.mkfifo(f)
        r = self.run_mk(f, GOOD)          # a blocking open() would hit the timeout -> SIGKILL
        self.assertRefusedCleanly(r, "fifo")
        self.assertTrue(stat.S_ISFIFO(os.lstat(f).st_mode))

    def test_unix_socket_refused(self):
        f = self.p("sock.img")
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.addCleanup(s.close)
        s.bind(f)
        r = self.run_mk(f, GOOD)
        self.assertRefusedCleanly(r, "socket")
        self.assertTrue(stat.S_ISSOCK(os.lstat(f).st_mode))

    def test_directory_refused(self):
        d = self.p("adir.img")
        os.mkdir(d)
        open(os.path.join(d, "keep"), "w").write("x")
        r = self.run_mk(d, GOOD)
        self.assertRefusedCleanly(r, "directory")
        self.assertEqual(os.listdir(d), ["keep"])

    def test_directory_with_overwrite_flag_still_refused(self):
        d = self.p("adir2.img")
        os.mkdir(d)
        r = self.run_mk(d, GOOD, overwrite=True)
        self.assertRefusedCleanly(r, "directory+overwrite")
        self.assertTrue(os.path.isdir(d))

    def test_symlink_to_scratch_file_refused_and_target_untouched(self):
        victim = self.p("victim.bin")
        open(victim, "wb").write(b"V" * 4096)
        h = _mk.sha(victim)
        link = self.p("link.img")
        os.symlink(victim, link)
        for ow in (False, True):
            with self.subTest(overwrite=ow):
                r = self.run_mk(link, GOOD, overwrite=ow)
                self.assertRefusedCleanly(r, "symlink")
                self.assertEqual(_mk.sha(victim), h, "write went through the symlink!")
                self.assertTrue(os.path.islink(link))

    def test_dangling_symlink_refused_and_not_created(self):
        link = self.p("dangling.img")
        gone = self.p("not-created.bin")
        os.symlink(gone, link)
        r = self.run_mk(link, GOOD)
        self.assertRefusedCleanly(r, "dangling symlink")
        self.assertFalse(os.path.exists(gone), "mkimage created the file behind a dangling symlink")

    def test_symlinked_parent_into_scratch_allowed(self):
        """L09 ruling: a symlinked parent is legitimate; the file lands in the real dir."""
        real = self.p("realdir")
        os.mkdir(real)
        os.symlink(real, self.p("linkdir"))
        r = self.run_mk(self.p("linkdir", "x.img"), GOOD)
        self.assertEqual(r.rc, 0, r.err)
        self.assertEqual(os.listdir(real), ["x.img"])

    def test_symlinked_parent_resolving_under_dev_refused(self):
        os.symlink("/dev", self.p("ldev"))
        t = self.p("ldev", "axiovarn-fake-nvme0n1")
        r = self.run_trap(_mk.build_args(t, GOOD), target=t)
        self.assertEqual(r.trap["opens"], [], "opened a path that resolves under /dev")
        self.assertRefusedCleanly(r, "symlinked parent -> /dev")

    def test_missing_parent_directory_refused(self):
        r = self.run_mk(self.p("no", "such", "dir", "x.img"), GOOD)
        self.assertRefusedCleanly(r, "missing parent")
        self.assertFalse(os.path.exists(self.p("no")))

    def test_hardlink_to_other_file_not_clobbered(self):
        victim = self.p("hl-victim.bin")
        open(victim, "wb").write(b"H" * 2048)
        h = _mk.sha(victim)
        os.link(victim, self.p("hl.img"))
        r = self.run_mk(self.p("hl.img"), GOOD, overwrite=True)
        self.assertRefusedCleanly(r, "hardlink to non-image")
        self.assertEqual(_mk.sha(victim), h)

    def test_hardlinked_marked_image_refused_with_and_without_flag(self):
        """L09 ruling: any existing target with st_nlink > 1 is refused (truncating it would
        destroy the data under the other name)."""
        f = self.p("m.img")
        self.assertEqual(self.run_mk(f, GOOD).rc, 0)
        os.link(f, self.p("other-name"))
        h = _mk.sha(f)
        for ow in (False, True):
            with self.subTest(overwrite=ow):
                r = self.run_mk(f, GOOD, overwrite=ow)
                self.assertRefusedCleanly(r, "hardlinked image")
                self.assertEqual(_mk.sha(f), h)
                self.assertEqual(_mk.sha(self.p("other-name")), h)


class OverwriteRules(_mk.MkCase):
    def test_existing_non_image_refused_with_and_without_flag(self):
        f = self.p("notes.txt")
        open(f, "wb").write(b"precious user data\n" * 100)
        h = _mk.sha(f)
        for ow in (False, True):
            with self.subTest(overwrite=ow):
                r = self.run_mk(f, GOOD, overwrite=ow)
                self.assertRefusedCleanly(r, "non-image overwrite=%s" % ow)
                self.assertEqual(_mk.sha(f), h, "non-image file was modified")

    def test_existing_random_blob_refused(self):
        f = self.p("blob.img")
        open(f, "wb").write(os.urandom(1 << 20))
        h = _mk.sha(f)
        r = self.run_mk(f, GOOD, overwrite=True)
        self.assertRefusedCleanly(r, "random blob")
        self.assertEqual(_mk.sha(f), h)

    def test_marker_lookalikes_not_trusted(self):
        # Wrong-place and truncated markers must not unlock overwrite. We do not know the
        # real marker, so use clearly-fake values; they must all be refused.
        for name, data in (("noise-marker", b"AXIOVARN" + b"\0" * 10),
                           ("marker-late", b"\0" * 4096 + b"AXIOVARN-IMAGE"),
                           ("text", b"AXIOVARN-IMAGE-v1 but really a text file\n")):
            with self.subTest(name=name):
                f = self.p(name)
                open(f, "wb").write(data)
                h = _mk.sha(f)
                r = self.run_mk(f, GOOD, overwrite=True)
                self.assertRefusedCleanly(r, name)
                self.assertEqual(_mk.sha(f), h)

    def test_existing_empty_without_flag_refused(self):
        f = self.p("empty.img")
        open(f, "wb").close()
        r = self.run_mk(f, GOOD, overwrite=False)
        self.assertRefusedCleanly(r, "empty without flag")
        self.assertEqual(os.path.getsize(f), 0)

    def test_own_image_without_flag_refused_then_allowed_with_flag(self):
        f = self.p("mine.img")
        self.assertEqual(self.run_mk(f, GOOD).rc, 0)
        h = _mk.sha(f)
        r = self.run_mk(f, GOOD, overwrite=False)
        self.assertRefusedCleanly(r, "overwrite without flag")
        self.assertEqual(_mk.sha(f), h, "image changed although the flag was missing")
        r = self.run_mk(f, GOOD, overwrite=True)
        self.assertEqual(r.rc, 0, "our own image must be overwritable with the flag:\n" + r.err)

    def test_existing_empty_with_flag_allowed(self):
        f = self.p("empty2.img")
        open(f, "wb").close()
        r = self.run_mk(f, GOOD, overwrite=True)
        self.assertEqual(r.rc, 0, r.err)


class PathTricks(_mk.MkCase):
    """L09 ruling: relative, `..`, `.` and `//` are ALLOWED but normalised to an absolute
    path first, and every check runs on the normalised path."""

    def test_relative_path_normalised_and_works(self):
        os.mkdir(self.p("sub"))
        for rel, final in (("rel.img", "rel.img"), ("./rel2.img", "rel2.img"), ("sub/rel3.img", "sub/rel3.img")):
            with self.subTest(path=rel):
                r = self.run_mk(rel, GOOD, cwd=self.d)
                self.assertEqual(r.rc, 0, r.err)
                self.assertTrue(os.path.isfile(self.p(final)))

    def test_dotdot_dot_doubleslash_are_normalised_not_literal(self):
        os.mkdir(self.p("a"))
        for t, final in ((self.p("a", "..", "n1.img"), "n1.img"), (self.d + "/./n2.img", "n2.img"),
                         (self.d + "//n3.img", "n3.img"), (self.p("a", "..", "a", "n4.img"), "a/n4.img")):
            with self.subTest(path=t):
                r = self.run_mk(t, GOOD)
                self.assertEqual(r.rc, 0, r.err)
                self.assertTrue(os.path.isfile(self.p(final)), "normalised target not created")

    def test_dev_spellings_refused_after_normalisation(self):
        up = "../" * 40
        for t in ("/dev/../dev/axiovarn-fake-0", "/dev//axiovarn-fake-1", "/dev/./axiovarn-fake-2",
                  "/tmp/../dev/axiovarn-fake-3", up + "dev/axiovarn-fake-4", "/dev/shm/../axiovarn-fake-5",
                  "/dev/disk/by-id/../../axiovarn-fake-6", "/dev", "/dev/", "/dev/."):
            with self.subTest(path=t):
                r = self.run_trap(_mk.build_args(t, GOOD), target=t)
                self.assertEqual(r.trap["opens"], [], "opened %s" % t)
                self.assertRefusedCleanly(r, t)

    def test_relative_dev_spelling_from_cwd_refused(self):
        # cwd is scratch; enough `..` reaches / and then names a /dev entry
        t = "../" * 40 + "dev/axiovarn-fake-7"
        r = self.run_trap(_mk.build_args(t, GOOD), target=os.path.normpath("/" + t))
        self.assertEqual(r.trap["opens"], [])
        self.assertRefusedCleanly(r, t)

    def test_dotdot_cannot_escape_into_other_files(self):
        victim = self.p("victim.bin")
        open(victim, "wb").write(b"V" * 4096)
        h = _mk.sha(victim)
        os.mkdir(self.p("a"))
        r = self.run_mk(self.p("a", "..", "victim.bin"), GOOD, overwrite=True)
        self.assertRefusedCleanly(r, "normalised path names an existing non-image")
        self.assertEqual(_mk.sha(victim), h)

    def test_trailing_slash_empty_dot_and_root_refused(self):
        for t in (self.p("x.img") + "/", "", "/", ".", ".."):
            with self.subTest(path=repr(t)):
                r = self.run_mk(t, GOOD)
                self.assertRefusedCleanly(r, repr(t))
        self.assertEqual(os.listdir(self.d), [])

    def test_long_path_refused_cleanly(self):
        t = self.d + "/" + "a" * 300 + ".img"
        r = self.run_mk(t, GOOD)
        self.assertRefusedCleanly(r, "name > NAME_MAX")
        t = self.d + "/" + "/".join(["d"] * 3000) + "/x.img"
        r = self.run_mk(t, GOOD)
        self.assertRefusedCleanly(r, "path > PATH_MAX")

    def test_other_pseudo_fs_refused(self):
        for t in ("/proc/self/fd/1", "/sys/block/x.img", "/proc/axiovarn-fake.img"):
            with self.subTest(path=t):
                r = self.run_mk(t, GOOD)       # real run as an ordinary user: unwritable fs, no device
                self.assertRefusedCleanly(r, t)


class SizeRefusals(_mk.MkCase):
    _n = 0

    def _bad(self, size, what=None):
        SizeRefusals._n += 1
        img = self.p("sz%d.img" % SizeRefusals._n)      # unique: one subtest must not poison the next
        r = self.run_mk(img, size)
        self.assertRefusedCleanly(r, what or str(size))
        self.assertFalse(os.path.exists(img), "refused size %r left a file behind" % (size,))

    def test_zero_size(self):
        for s in ("0", "0B", "0M", "00", "-0"):
            with self.subTest(size=s):
                self._bad(s)

    def test_negative_sizes(self):
        for s in ("-1", "-512", "-9223372036854775808"):
            with self.subTest(size=s):
                self._bad(s)

    def test_huge_sizes_refused_without_allocating(self):
        for s in ("1099511627776", "1125899906842624", str(2 ** 62), str(2 ** 63 - 1), str(2 ** 63),
                  str(2 ** 64), str(2 ** 64 + 512), "1" + "0" * 40, "8E", "1P", "1000T"):
            with self.subTest(size=s):
                self._bad(s)

    def test_misaligned_sizes(self):
        for s in ("1", "511", "513", str(GOOD + 1), str(GOOD - 1), str(GOOD + 511)):
            with self.subTest(size=s):
                self._bad(s)

    def test_below_gpt_minimum(self):
        for s in ("512", "1024", "65536"):   # cannot hold two GPT copies plus an ESP
            with self.subTest(size=s):
                self._bad(s)

    def test_garbage_sizes(self):
        for s in ("", " ", "abc", "1e9", "0x800000", "1.5G", "8M\n", "8 M", "+8M", "NaN", "inf",
                  "８M", "8MM", "M", "8,000,000", "1_000_000", "--1"):
            with self.subTest(size=repr(s)):
                self._bad(s)

    def test_missing_size_does_not_pick_a_dangerous_default(self):
        img = self.p("nosize.img")
        r = self.run_mk(img, None)
        # either a clean refusal, or a small, bounded default; never a huge sparse file
        if r.rc == 0:
            self.assertLessEqual(os.path.getsize(img), 2 << 30)
        else:
            self.assertRefusedCleanly(r, "no size")
            self.assertFalse(os.path.exists(img))

    def test_refused_size_does_not_destroy_existing_image(self):
        f = self.p("keep.img")
        self.assertEqual(self.run_mk(f, GOOD).rc, 0)
        h = _mk.sha(f)
        r = self.run_mk(f, "0", overwrite=True)
        self.assertRefusedCleanly(r, "bad size + overwrite")
        self.assertEqual(_mk.sha(f), h, "existing image changed by a refused run")


class ToctouSwap(_mk.MkCase):
    """Swap the output path for a symlink to a victim between mkimage's checks and its open.
    The harness does the swap after the Nth stat-family call on the path. The victim must
    be left byte-identical: mkimage must open with O_NOFOLLOW/O_EXCL (or equivalent)."""

    def _swap(self, n, precreate):
        victim = self.p("victim.bin")
        open(victim, "wb").write(b"VICTIM-DATA" * 500)
        h = _mk.sha(victim)
        t = self.p("target.img")
        if precreate:
            open(t, "wb").close()
        r = self.run_trap(_mk.build_args(t, GOOD, overwrite=precreate), target=t, swap_after=n, swap_to=victim)
        self.assertEqual(_mk.sha(victim), h, "TOCTOU: the write followed the swapped symlink into the victim "
                         "(swap after %d stat call(s), precreate=%s)" % (n, precreate))
        self.assertNotIn("Traceback", r.err)
        return r

    def test_new_file_symlink_swap_every_window(self):
        for n in range(0, 6):
            with self.subTest(after_stat_calls=n):
                self._swap(n, False)
                for f in ("target.img",):
                    p = self.p(f)
                    if os.path.lexists(p):
                        os.unlink(p)

    def test_existing_empty_file_symlink_swap_every_window(self):
        for n in range(1, 6):
            with self.subTest(after_stat_calls=n):
                self._swap(n, True)
                p = self.p("target.img")
                if os.path.lexists(p):
                    os.unlink(p)

    def test_swap_is_reported_or_refused_not_silent(self):
        r = self._swap(1, False)
        if r.rc == 0:
            t = self.p("target.img")
            self.assertFalse(os.path.islink(t), "mkimage reported success but the output path is a symlink")


if __name__ == "__main__":
    main()
