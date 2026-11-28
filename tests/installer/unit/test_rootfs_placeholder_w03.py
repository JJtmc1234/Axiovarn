#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Host tests for tools/installer/rootfs_placeholder.py and detect.py AXIOVARN_OWN (T038, L09-W03).
Evidence: host-tested on scratch image FILES made with sgdisk. No QEMU, no block device.
A missing sgdisk FAILS the run (it is not skipped). Run: sh tests/installer/unit/run.sh
"""
import importlib.util, os, shutil, struct, subprocess, sys, tempfile, unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
SCRATCH = os.environ.get("AXIOVARN_SCRATCH") or os.path.expanduser("~/.cache/axiovarn/scratch")


def load(rel, name):
    sys.path.insert(0, os.path.join(ROOT, "tools/installer"))
    s = importlib.util.spec_from_file_location(name, os.path.join(ROOT, rel))
    m = importlib.util.module_from_spec(s)
    s.loader.exec_module(m)
    return m


def _ensure_imgguard():
    """imgguard (W04) is a hard dependency of rootfs_placeholder. Prefer the in-repo copy; else
    $AXIOVARN_INSTALLER_TOOLS; else fetch W04's branch into scratch (like the mkfakedisk fallback). Missing => fail loudly."""
    if os.path.isfile(os.path.join(ROOT, "tools/installer/imgguard.py")):
        return
    for d in (os.environ.get("AXIOVARN_INSTALLER_TOOLS") or "").split(":"):
        if d and os.path.isfile(os.path.join(d, "imgguard.py")):
            sys.path.insert(0, d)
            return
    try:
        src = subprocess.run(["git", "-C", ROOT, "show", "agent/L09-W04-T038:tools/installer/imgguard.py"],
                             capture_output=True, check=True).stdout
    except Exception as e:
        raise RuntimeError("imgguard.py not found (tools/installer, $AXIOVARN_INSTALLER_TOOLS, agent/L09-W04-T038)") from e
    os.makedirs(SCRATCH, exist_ok=True)
    dd = tempfile.mkdtemp(prefix="l09w03-ig.", dir=SCRATCH)
    with open(os.path.join(dd, "imgguard.py"), "wb") as f:
        f.write(src)
    sys.path.insert(0, dd)
    import atexit
    atexit.register(shutil.rmtree, dd, True)      # the fetched imgguard copy is ours to remove


_ensure_imgguard()
rp = load("tools/installer/rootfs_placeholder.py", "rootfs_placeholder")
ig = rp.imgguard
det = rp.detect
MIB = 1 << 20
LAYOUT = {  # default-shaped small image from docs/installer/15-stage1-layout.md (esp 34, root 8)
    "esp_mib": 34, "root_mib": 8, "total": (1 + 34 + 1 + 8 + 1) * MIB}
PART3 = {"index": 3, "name": "ROOT", "start_byte": 73728 * 512, "size_bytes": 8 * MIB,
         "first_lba": 73728, "last_lba": 90111}


class T(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if shutil.which("sgdisk") is None:
            raise RuntimeError("sgdisk not found: this suite needs it (missing tool fails loudly)")
        os.makedirs(SCRATCH, exist_ok=True)
        cls.d = tempfile.mkdtemp(prefix="l09w03.", dir=SCRATCH)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.d, ignore_errors=True)

    def mkimg(self, name="i.img", p3type=None, marked=True):
        p = os.path.join(self.d, name)
        if os.path.lexists(p):
            os.unlink(p)                    # earlier tests may leave a symlink or an old image under this name
        with open(p, "wb") as f:
            f.truncate(LAYOUT["total"])
        t3 = p3type or rp.ROOT_TYPE_GUID
        subprocess.run(["sgdisk", "-o", "-n", "1:2048:+1M", "-t", "1:ef02", "-c", "1:BIOSBOOT",
                        "-n", "2:4096:+34M", "-t", "2:ef00", "-c", "2:ESP",
                        "-n", "3:0:+8M", "-t", "3:" + t3, "-c", "3:ROOT", p],
                       check=True, capture_output=True)
        if marked:
            with open(p, "r+b") as f:       # fixture: stamp the image marker like mkimage does (scratch file only)
                f.seek(ig.MARKER_OFFSET)
                f.write(ig.IMAGE_MARKER)
        return p

    def test_layout_matches_doc(self):
        p = self.mkimg()
        r = det.detect(p, protected_serials=())
        got = [(x["index"], x["start_lba"], x["end_lba"]) for x in r["partitions"]]
        self.assertEqual(got, [(1, 2048, 4095), (2, 4096, 73727), (3, 73728, 90111)])
        self.assertEqual(r["status"], "OK")

    def test_populate_then_check(self):
        p = self.mkimg()
        self.assertTrue(rp.check(p, PART3))        # not populated yet: problems reported
        rp.root_populate(p, PART3)
        self.assertEqual(rp.check(p, PART3), [])
        with open(p, "rb") as f:
            f.seek(PART3["start_byte"])
            self.assertEqual(f.read(16), b"AXIOVARN-ROOTFS\0")
            self.assertEqual(f.read(len(rp.TEXT)), rp.TEXT)
            f.seek(PART3["start_byte"] + PART3["size_bytes"] - 16)
            self.assertEqual(f.read(16), b"AXV-ROOTFS-END!!")

    def test_writes_only_inside_partition(self):
        p = self.mkimg()
        with open(p, "rb") as f:
            before = f.read()
        rp.root_populate(p, PART3)
        with open(p, "rb") as f:
            after = f.read()
        diff = [i for i in range(len(before)) if before[i] != after[i]]
        lo, hi = PART3["start_byte"], PART3["start_byte"] + PART3["size_bytes"]
        self.assertTrue(diff and all(lo <= i < hi for i in diff))
        self.assertLessEqual(len(diff), 4096 + 16)

    def test_detect_classifies_own(self):
        p = self.mkimg()
        self.assertEqual(det.detect(p, protected_serials=())["partitions"][2]["class"], "UNKNOWN")   # no marker yet
        rp.root_populate(p, PART3)
        r = det.detect(p, protected_serials=())["partitions"][2]
        self.assertEqual((r["class"], r["hard_list"], r["touchable"]), ("AXIOVARN_OWN", False, False))

    def test_sentinel_detects_clipping_and_corruption(self):
        p = self.mkimg()
        rp.root_populate(p, PART3)
        with open(p, "r+b") as f:       # scratch copy only
            f.seek(PART3["start_byte"] + PART3["size_bytes"] - 1)
            f.write(b"\0")
        self.assertTrue(any("sentinel" in x for x in rp.check(p, PART3)))
        rp.root_populate(p, PART3)
        with open(p, "r+b") as f:
            f.seek(PART3["start_byte"] + 3)
            f.write(b"X")
        self.assertTrue(any("magic" in x for x in rp.check(p, PART3)))

    def test_refusals(self):
        p = self.mkimg()
        bad = []
        bad.append(dict(PART3, start_byte=PART3["start_byte"] + 512, first_lba=PART3["first_lba"] + 1))  # off GPT entry
        bad.append(dict(PART3, size_bytes=PART3["size_bytes"] - 512, last_lba=PART3["last_lba"] - 1))
        bad.append(dict(PART3, size_bytes=LAYOUT["total"] * 2))                                           # outside file
        bad.append(dict(PART3, start_byte=0, first_lba=0))
        bad.append({"start_byte": "x"})
        bad.append(dict(PART3, size_bytes=4 * MIB, last_lba=PART3["first_lba"] + 8191))                   # too small
        for b in bad:
            with self.assertRaises((ValueError, KeyError, TypeError)):
                rp.root_populate(p, b)
        for path in ("/dev/null", "/dev/zero", "/proc/self/mem", self.d):
            with self.assertRaises(det.DetectError):
                rp.root_populate(path, PART3)
        ln = os.path.join(self.d, "ln.img")
        os.symlink(p, ln)
        with self.assertRaises(det.DetectError):
            rp.root_populate(ln, PART3)

    def test_inode_swap_between_validation_and_write_refused(self):
        p = self.mkimg()
        other = self.mkimg("other2.img")
        real = rp._range

        def swapped(path, part, **kw):
            r = real(path, part, **kw)
            os.replace(other, p)            # the name now points at a different inode (scratch files only)
            return r
        rp._range = swapped
        try:
            with self.assertRaises(ValueError):
                rp.root_populate(p, PART3)
        finally:
            rp._range = real
        with open(p, "rb") as f:
            f.seek(PART3["start_byte"])
            self.assertEqual(f.read(16), b"\0" * 16)      # nothing written

    def test_unmarked_image_refused_and_untouched(self):
        p = self.mkimg("unmarked.img", marked=False)
        self.assertEqual(det.detect(p, protected_serials=())["status"], "OK")   # valid GPT, partition 3 has our type GUID
        with open(p, "rb") as f:
            before = f.read()
        with self.assertRaises(ValueError) as cm:
            rp.root_populate(p, PART3)
        self.assertIn("marker", str(cm.exception))
        with open(p, "rb") as f:
            self.assertEqual(f.read(), before)                                  # byte-identical
        self.assertTrue(rp.check(p, PART3))                                     # check() stays read-only and reports

    def test_wrong_marker_refused(self):
        p = self.mkimg()
        with open(p, "r+b") as f:
            f.seek(ig.MARKER_OFFSET)
            f.write(b"AXIOVARN-IMAGE-V0\n")
        with self.assertRaises(ValueError):
            rp.root_populate(p, PART3)

    def _spy(self):
        """Record every os.open; returns (restore, calls)."""
        calls, real = [], os.open

        def spy(path, flags, *a, **k):
            calls.append((os.fspath(path) if not isinstance(path, int) else path, flags))
            return real(path, flags, *a, **k)
        os.open = spy
        self.addCleanup(setattr, os, "open", real)
        return calls

    @staticmethod
    def _write_opens(calls):
        return [c for c in calls if (c[1] & os.O_ACCMODE) in (os.O_WRONLY, os.O_RDWR)]

    def test_swapped_symlink_writes_nothing(self):
        p = self.mkimg()
        victim = self.mkimg("victim.img")
        with open(victim, "rb") as f:
            v0 = f.read()
        real = rp._range

        def swapped(path, part, **kw):
            r = real(path, part, **kw)
            ln = p + ".ln"
            os.symlink(victim, ln)
            os.replace(ln, p)                       # the validated name is now a symlink to another image
            return r
        rp._range = swapped
        calls = self._spy()
        try:
            with self.assertRaises(ValueError):
                rp.root_populate(p, PART3)
        finally:
            rp._range = real
        self.assertEqual(self._write_opens(calls), [])           # nothing was ever opened for writing
        with open(victim, "rb") as f:
            self.assertEqual(f.read(), v0)

    def test_block_device_mode_writes_nothing(self):
        import stat as st_
        p = self.mkimg()
        with open(p, "rb") as f:
            before = f.read()
        real_fstat = os.fstat

        def fake(fd):
            r = real_fstat(fd)
            return os.stat_result((st_.S_IFBLK | 0o600,) + tuple(r)[1:])     # same dev/inode, but "block device"
        calls = self._spy()
        os.fstat = fake
        try:
            with self.assertRaises(ValueError):
                rp.root_populate(p, PART3)
        finally:
            os.fstat = real_fstat
        self.assertEqual(self._write_opens(calls), [])
        with open(p, "rb") as f:
            self.assertEqual(f.read(), before)

    def test_ident_from_mkimage_layout(self):
        p = self.mkimg()
        st = os.lstat(p)
        rp.root_populate(p, PART3, ident=(st.st_dev, st.st_ino))          # correct ident: works
        self.assertEqual(rp.check(p, PART3), [])
        q = self.mkimg("q.img")
        with open(q, "rb") as f:
            before = f.read()
        with self.assertRaises(ValueError):                              # ident of another file: refused, untouched
            rp.root_populate(q, PART3, ident=(st.st_dev, st.st_ino))
        with open(q, "rb") as f:
            self.assertEqual(f.read(), before)

    def test_write_opens_go_through_proc_self_fd(self):
        p = self.mkimg()
        calls = self._spy()
        rp.root_populate(p, PART3)
        w = self._write_opens(calls)
        self.assertEqual(len(w), 1)
        self.assertTrue(str(w[0][0]).startswith("/proc/self/fd/"), w)    # never opened for writing by name

    def test_wrong_type_guid_refused(self):
        p = self.mkimg("other.img", p3type="0FC63DAF-8483-4772-8E79-3D69D8477DE4")
        with self.assertRaises(ValueError):
            rp.root_populate(p, PART3)
        with open(p, "rb") as f:        # nothing written
            f.seek(PART3["start_byte"])
            self.assertEqual(f.read(16), b"\0" * 16)

    def test_damaged_gpt_refused(self):
        p = self.mkimg()
        with open(p, "r+b") as f:
            f.seek(2 * 512 + 40)
            b = f.read(1)
            f.seek(2 * 512 + 40)
            f.write(bytes([b[0] ^ 0xFF]))
        with self.assertRaises(ValueError):
            rp.root_populate(p, PART3)

    def test_not_a_filesystem(self):
        p = self.mkimg()
        rp.root_populate(p, PART3)
        r = det.detect(p, protected_serials=())["partitions"][2]
        self.assertEqual(r["fs"], "axiovarn_placeholder")   # and no real fs signature matched first


if __name__ == "__main__":
    res = unittest.main(exit=False).result
    sys.exit(0 if res.wasSuccessful() and not res.skipped else (1 if not res.wasSuccessful() else 3))
