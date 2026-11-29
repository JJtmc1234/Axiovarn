#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Host tests for tools/installer/mkimage.py (T038 stage 1 core). HOST-TESTED ONLY, no QEMU.

Image FILES only. Scratch: private mkdtemp under $AXIOVARN_SCRATCH (default
~/.cache/axiovarn/scratch), removed after each test. No device node is opened:
device paths appear only as strings that mkimage must refuse by name and by stat.
Needs sgdisk. A missing tool FAILS the test (never skipped).
"""
import json, os, re, shutil, subprocess, sys, tempfile, unittest

TOOLS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools", "installer")
sys.path.insert(0, TOOLS)
import imgguard as G
import mkimage as M

BASE = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
MIB = 1024 * 1024
GUID = "11111111-2222-3333-4444-555555555555"


class Base(unittest.TestCase):
    def setUp(self):
        os.makedirs(BASE, exist_ok=True)
        self.d = tempfile.mkdtemp(dir=BASE, prefix="mkimage.")
        self.addCleanup(shutil.rmtree, self.d, True)

    def p(self, n):
        return os.path.join(self.d, n)


class TestPlan(unittest.TestCase):
    def test_default_order_and_alignment(self):
        size, parts = M.plan_layout(1024, 64)
        self.assertEqual([p.name for p in parts], ["BIOSBOOT", "ESP", "ROOT"])
        self.assertEqual(parts[0].first_lba, 2048)
        for a, b in zip(parts, parts[1:]):
            self.assertEqual(b.first_lba, a.last_lba + 1)
        for p in parts:
            self.assertEqual(p.start_byte % MIB, 0)
            self.assertEqual(p.size_bytes % MIB, 0)
        self.assertEqual([p.size_bytes // MIB for p in parts], [1, 1024, 64])
        self.assertEqual((parts[1].first_lba, parts[1].last_lba), (4096, 2101247))
        self.assertEqual((parts[2].first_lba, parts[2].last_lba), (2101248, 2232319))
        self.assertEqual(size // 512, 2234368)   # W03 doc: T for the default layout
        self.assertEqual(size, (1 + 1024 + 1 + 64 + 1) * MIB)   # W03: 1 MiB head, parts, 1 MiB tail

    def test_type_guids(self):
        _, parts = M.plan_layout(36, 8)
        self.assertEqual(parts[0].type_guid, "21686148-6449-6E6F-744E-656564454649")
        self.assertEqual(parts[1].type_guid, "C12A7328-F81F-11D2-BA4B-00A0C93EC93B")
        self.assertEqual(parts[2].type_guid, "7F25C547-6C7D-4307-8637-B347D81CE3BA")

    def test_refusals_before_any_io(self):
        bad = [dict(esp_mib=33, root_mib=8), dict(esp_mib=0, root_mib=8), dict(esp_mib=8, root_mib=7), dict(esp_mib=True, root_mib=8),
               dict(esp_mib=36, root_mib=8, size_bytes=1000), dict(esp_mib=36, root_mib=8, size_bytes=513), dict(esp_mib=36, root_mib=8, size_bytes=(1 + 36 + 1 + 8 + 1) * MIB + 512),
               dict(esp_mib=36, root_mib=8, size_bytes=M.MAX_IMAGE_BYTES + MIB),
               dict(esp_mib=36, root_mib=8, size_bytes=(1 + 36 + 1 + 8 + 1) * MIB - 512)]
        for kw in bad:
            with self.assertRaises(M.MkimageError, msg=str(kw)) as c:
                M.plan_layout(**kw)
            self.assertEqual(c.exception.code, "BAD_SIZE")

    def test_esp_floor_is_34(self):
        M.plan_layout(34, 8)
        with self.assertRaises(M.MkimageError):
            M.plan_layout(33, 8)

    def test_exact_minimum_ok_and_max_ok(self):
        M.plan_layout(36, 8, (1 + 36 + 1 + 8 + 1) * MIB)
        M.plan_layout(36, 8, M.MAX_IMAGE_BYTES)


class TestCreate(Base):
    def make(self, name="a.img", **kw):
        kw.setdefault("esp_mib", 36)
        kw.setdefault("root_mib", 8)
        kw.setdefault("disk_guid", GUID)
        return M.create_image(self.p(name), guard=G, **kw)

    def sgdisk_print(self, path):
        return subprocess.run(["sgdisk", "-p", path], capture_output=True, text=True, env=dict(os.environ, LC_ALL="C"), check=True).stdout

    def test_create_and_independent_readback(self):
        lay = self.make()
        out = self.sgdisk_print(lay.path)
        self.assertEqual(M.parse_disk_guid(out), GUID)
        self.assertEqual(lay.disk_guid, GUID)
        for p in lay.partitions:
            self.assertRegex(out, r"\n\s+%d\s+%d\s+%d\s" % (p.index, p.first_lba, p.last_lba))
        st = os.stat(lay.path)
        self.assertEqual(st.st_size, lay.size_bytes)
        self.assertLess(st.st_blocks * 512, 1 * MIB)   # sparse: only metadata allocated
        self.assertEqual(st.st_mode & 0o777, 0o600)

    def test_marker_survives_partitioning(self):
        lay = self.make()
        with open(lay.path, "rb") as f:
            f.seek(G.MARKER_OFFSET)
            self.assertEqual(f.read(len(G.IMAGE_MARKER)), G.IMAGE_MARKER)
        self.assertLess(G.MARKER_OFFSET, lay.partitions[0].start_byte)

    def test_backup_gpt_at_end(self):
        lay = self.make()
        out = self.sgdisk_print(lay.path)
        last_usable = int(re.search(r"last usable sector is (\d+)", out).group(1))
        self.assertEqual(last_usable, lay.size_bytes // 512 - 34)
        self.assertGreater(last_usable, lay.partitions[-1].last_lba)

    def test_layout_json_has_offsets(self):
        lay = self.make()
        d = json.loads(lay.to_json())
        self.assertEqual(d["partitions"][0]["start_byte"], 1 * MIB)
        self.assertEqual(d["partitions"][1]["start_byte"], 2 * MIB)
        self.assertEqual(d["partitions"][2]["name"], "ROOT")

    def test_overwrite_rules(self):
        lay = self.make()
        with self.assertRaises(G.ImgGuardError) as c:
            self.make()                       # exists, no overwrite flag
        self.assertEqual(c.exception.code, "EXISTS")
        self.make(overwrite=True)             # stamped image: allowed
        junk = self.p("junk.img")
        with open(junk, "xb") as f:
            f.write(b"not an image")
        with self.assertRaises(G.ImgGuardError):
            M.create_image(junk, esp_mib=36, root_mib=8, overwrite=True, guard=G)
        with open(junk, "rb") as f:
            self.assertEqual(f.read(), b"not an image")   # untouched

    def test_refusals_create_nothing(self):
        cases = [("/dev/null", "DEV_PATH"), ("/dev/sda", "DEV_PATH"), ("/dev/disk/by-id/x", "DEV_PATH")]
        for path, code in cases:
            with self.assertRaises(G.ImgGuardError) as c:
                M.create_image(path, esp_mib=36, root_mib=8, overwrite=True, guard=G)
            self.assertEqual(c.exception.code, code)
        os.mkdir(self.p("dir"))
        os.mkfifo(self.p("fifo"))
        os.symlink(self.p("nowhere"), self.p("dangling"))
        for n in ("dir", "fifo", "dangling"):
            with self.assertRaises(G.ImgGuardError, msg=n):
                M.create_image(self.p(n), esp_mib=36, root_mib=8, overwrite=True, guard=G)
        self.assertTrue(os.path.isdir(self.p("dir")))
        self.assertFalse(os.path.exists(self.p("nowhere")))

    def test_bad_size_creates_no_file(self):
        with self.assertRaises(M.MkimageError):
            M.create_image(self.p("small.img"), size_bytes=MIB, esp_mib=36, root_mib=8, guard=G)
        self.assertFalse(os.path.exists(self.p("small.img")))

    def test_missing_sgdisk_fails_loudly_and_creates_no_file(self):
        old = os.environ["PATH"]
        os.environ["PATH"] = self.d            # empty dir: no sgdisk
        try:
            with self.assertRaises(M.MkimageError) as c:
                M.create_image(self.p("x.img"), esp_mib=36, root_mib=8, guard=G)
        finally:
            os.environ["PATH"] = old
        self.assertEqual(c.exception.code, "MISSING_TOOL")
        self.assertFalse(os.path.exists(self.p("x.img")))

    def test_swap_between_steps_is_detected(self):
        lay = self.make()
        os.rename(lay.path, self.p("moved.img"))
        with open(lay.path, "xb"):
            pass                                 # a different file now sits at the path
        with self.assertRaises(G.ImgGuardError):
            M.run_steps(lay, [lambda path, layout: None], guard=G)

    def test_run_steps_checks_marker(self):
        lay = self.make()
        seen = []
        M.run_steps(lay, [lambda path, layout: seen.append(layout.part("ESP").start_byte)], guard=G)
        self.assertEqual(seen, [2 * MIB])


class TestHardening(Base):
    """W10 review items: no blocking opens, no option injection, pinned inode, early GUID check, tool paths."""

    def make(self, name="h.img", **kw):
        kw.setdefault("esp_mib", 36)
        kw.setdefault("root_mib", 8)
        return M.create_image(self.p(name), guard=G, **kw)

    def test_verify_marker_swapped_in_fifo_does_not_hang(self):
        lay = self.make()
        os.unlink(lay.path)
        os.mkfifo(lay.path)
        import signal
        def boom(*a):
            raise AssertionError("verify_marker blocked on a FIFO")
        old = signal.signal(signal.SIGALRM, boom)
        signal.alarm(10)
        try:
            with self.assertRaises(M.MkimageError) as c:
                M.verify_marker(lay.path, G, ident=lay.ident)
        finally:
            signal.alarm(0)
            signal.signal(signal.SIGALRM, old)
        self.assertEqual(c.exception.code, "NOT_REGULAR")

    def test_verify_marker_symlink_not_followed(self):
        lay = self.make()
        os.rename(lay.path, self.p("real.img"))
        os.symlink(self.p("real.img"), lay.path)
        with self.assertRaises(M.MkimageError) as c:   # O_PATH|O_NOFOLLOW opens the link itself, fstat says symlink
            M.verify_marker(lay.path, G, ident=lay.ident)
        self.assertEqual(c.exception.code, "NOT_REGULAR")

    def test_verify_marker_never_opens_a_non_regular_file(self):
        """Device-like swap: fstat is faked to report a block device. Only O_PATH opens may happen."""
        import stat as st_mod
        from unittest import mock
        lay = self.make()
        real_open, real_fstat = os.open, os.fstat
        flags_seen = []

        def spy_open(p, flags, *a, **k):
            flags_seen.append(flags)
            return real_open(p, flags, *a, **k)

        def fake_fstat(fd):
            r = real_fstat(fd)
            vals = list(r)
            vals[0] = st_mod.S_IFBLK | 0o600
            return os.stat_result(vals)

        with mock.patch.object(M.os, "open", spy_open), mock.patch.object(M.os, "fstat", fake_fstat):
            with self.assertRaises(M.MkimageError) as c:
                M.verify_marker(lay.path, G, ident=lay.ident)
        self.assertEqual(c.exception.code, "NOT_REGULAR")
        o_path = getattr(os, "O_PATH", 0o10000000)
        self.assertTrue(flags_seen)
        for fl in flags_seen:
            self.assertTrue(fl & o_path, "a non-O_PATH open happened: 0x%x" % fl)

    def test_verify_marker_refuses_a_different_file(self):
        lay = self.make()
        with self.assertRaises(M.MkimageError) as c:
            M.verify_marker(lay.path, G, ident=(lay.ident[0], lay.ident[1] + 1))
        self.assertEqual(c.exception.code, "RACE")

    def test_verify_marker_needs_fd_or_ident(self):
        lay = self.make()
        with self.assertRaises(M.MkimageError) as c:
            M.verify_marker(lay.path, G)
        self.assertEqual(c.exception.code, "BAD_CALL")

    def test_name_starting_with_dash_cannot_become_an_option(self):
        r = subprocess.run([sys.executable, os.path.join(TOOLS, "mkimage.py"), "create", "--esp-mib", "36", "--root-mib", "8", "--", "-x.img"],
                           capture_output=True, text=True, cwd=self.d, env=dict(os.environ, PYTHONDONTWRITEBYTECODE="1"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue(os.path.isfile(self.p("-x.img")))
        lay = M.create_image(self.p("-x.img"), esp_mib=36, root_mib=8, overwrite=True, guard=G)
        self.assertTrue(os.path.isabs(lay.path))

    def test_sgdisk_gets_the_pinned_fd_path(self):
        lay = self.make()
        fd, ident = G.open_image_output(lay.path, overwrite=True)
        try:
            os.ftruncate(fd, lay.size_bytes)
            G.stamp_marker(fd)
            out = M._run(G, lay.path, ident, [lay.tools["sgdisk"], "--print", "--", M.FD_PATH], fd=fd)
        finally:
            os.close(fd)
        self.assertIn("/proc/self/fd/%d" % fd, out)       # the tool named the fd, not the file name
        self.assertNotIn(lay.path, out)

    def test_guard_without_resolve_output_path_is_a_hard_error(self):
        import types
        fake = types.SimpleNamespace(**{k: getattr(G, k) for k in dir(G) if k != "resolve_output_path" and not k.startswith("__")})
        with self.assertRaises(M.MkimageError) as c:
            M.create_image(self.p("n.img"), esp_mib=36, root_mib=8, guard=fake)
        self.assertEqual(c.exception.code, "BAD_GUARD")
        self.assertFalse(os.path.exists(self.p("n.img")))

    def test_bad_disk_guid_refused_before_any_file(self):
        with self.assertRaises(M.MkimageError) as c:
            self.make("g.img", disk_guid="not-a-guid")
        self.assertEqual(c.exception.code, "BAD_GUID")
        self.assertFalse(os.path.exists(self.p("g.img")))

    def test_tool_path_resolved_once_and_reported(self):
        lay = self.make()
        self.assertTrue(os.path.isabs(lay.tools["sgdisk"]))
        self.assertIn("sgdisk", json.loads(lay.to_json())["tools"])

    def test_tool_env_override_and_bad_override(self):
        real = M.resolve_tool("sgdisk")
        old = os.environ.get("AXIOVARN_SGDISK")
        try:
            os.environ["AXIOVARN_SGDISK"] = real
            self.assertEqual(M.resolve_tool("sgdisk"), real)
            os.environ["AXIOVARN_SGDISK"] = self.p("no-such-tool")
            with self.assertRaises(M.MkimageError) as c:
                M.resolve_tool("sgdisk")
            self.assertEqual(c.exception.code, "MISSING_TOOL")
            os.environ["AXIOVARN_SGDISK"] = "sgdisk"       # relative: refused, no PATH search
            with self.assertRaises(M.MkimageError):
                M.resolve_tool("sgdisk")
        finally:
            if old is None:
                os.environ.pop("AXIOVARN_SGDISK", None)
            else:
                os.environ["AXIOVARN_SGDISK"] = old


class TestCli(Base):
    def run_cli(self, *args):
        return subprocess.run([sys.executable, os.path.join(TOOLS, "mkimage.py")] + list(args), capture_output=True, text=True, env=dict(os.environ, PYTHONDONTWRITEBYTECODE="1"))

    def test_create_ok_exit_0_json(self):
        r = self.run_cli("create", self.p("c.img"), "--esp-mib", "36", "--root-mib", "8", "--json", "--disk-guid", GUID)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(json.loads(r.stdout)["partitions"][1]["name"], "ESP")

    def test_refusal_exit_2(self):
        r = self.run_cli("create", "/dev/null", "--overwrite")
        self.assertEqual(r.returncode, 2)
        self.assertIn("REFUSED", r.stderr)

    def test_bad_size_exit_2_and_no_file(self):
        r = self.run_cli("create", self.p("s.img"), "--size", "1M", "--esp-mib", "36", "--root-mib", "8")
        self.assertEqual(r.returncode, 2)
        self.assertFalse(os.path.exists(self.p("s.img")))
        r = self.run_cli("create", self.p("s.img"), "--size", "garbage")
        self.assertEqual(r.returncode, 2)

    def test_empty_and_odd_size_values_refused(self):
        for val in ("", " ", "0", "-1", "1.5G", "1T", "0x10", "G"):
            r = self.run_cli("create", self.p("e.img"), "--size=%s" % val, "--esp-mib", "36", "--root-mib", "8")
            self.assertEqual(r.returncode, 2, (val, r.stdout, r.stderr))
            self.assertIn("REFUSED", r.stderr)
            self.assertFalse(os.path.exists(self.p("e.img")), val)

    def test_usage_errors_use_refusal_format_and_create_nothing(self):
        for args in (["create", self.p("u.img"), "--size", "--1"], ["create", self.p("u.img"), "--esp-mib", "x"],
                     ["create", self.p("u.img"), "--bogus"], ["create"], ["nosuchcmd"]):
            r = self.run_cli(*args)
            self.assertEqual(r.returncode, 2, (args, r.stderr))
            self.assertIn("mkimage: REFUSED USAGE:", r.stderr)
            self.assertNotIn("Traceback", r.stderr)
        self.assertFalse(os.path.exists(self.p("u.img")))

    def test_missing_tool_exit_3(self):
        env = dict(os.environ, PATH=self.d, PYTHONDONTWRITEBYTECODE="1")
        r = subprocess.run([sys.executable, os.path.join(TOOLS, "mkimage.py"), "create", self.p("m.img"), "--esp-mib", "36", "--root-mib", "8"], capture_output=True, text=True, env=env)
        self.assertEqual(r.returncode, 3, r.stderr)
        self.assertFalse(os.path.exists(self.p("m.img")))


if __name__ == "__main__":
    unittest.main()
