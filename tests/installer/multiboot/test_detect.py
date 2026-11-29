#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Host tests for tools/installer/detect.py (T015, L09-W03). Evidence level: host-tested (fake image files only).

Covers MB-01, 02, 03, 04, 05, 06, 09, 13 of docs/installer/03-multiboot.md plus INV-27 (inconsistent tables).
NOT covered here (need plan/guard/apply code, not detection): MB-07, 08, 10, 11, 12, 14.

Needs mkfakedisk (W02): tools/installer/mkfakedisk, or $AXI_MKFAKEDISK, else `git show agent/L09-W02:...`.
Run: python3 -I tests/installer/multiboot/test_detect.py   (exit 3 if tests were skipped; --allow-skip to accept)
"""
import hashlib, importlib.machinery, importlib.util, os, shutil, struct, subprocess, sys, tempfile, unittest, zlib

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
SCRATCH = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))


def load(path, name):
    l = importlib.machinery.SourceFileLoader(name, path)
    s = importlib.util.spec_from_loader(name, l)
    m = importlib.util.module_from_spec(s)
    l.exec_module(m)
    return m


def find_mkfakedisk():
    for p in (os.environ.get("AXI_MKFAKEDISK"), os.path.join(ROOT, "tools/installer/mkfakedisk")):
        if p and os.path.isfile(p):
            return p
    try:
        src = subprocess.run(["git", "-C", ROOT, "show", "agent/L09-W02:tools/installer/mkfakedisk"],
                             capture_output=True, check=True).stdout
    except Exception:
        return None
    os.makedirs(SCRATCH, exist_ok=True)
    d = tempfile.mkdtemp(dir=SCRATCH)
    p = os.path.join(d, "mkfakedisk")
    with open(p, "wb") as f:
        f.write(src)
    return p


MK_PATH = find_mkfakedisk()
det = load(os.path.join(ROOT, "tools/installer/detect.py"), "detect")
mk = load(MK_PATH, "mkfakedisk") if MK_PATH else None


def serial_of(imgpath):
    """Fake serial comes from the sidecar, never hardcoded (no real or real-looking serials in the repo)."""
    import json
    with open(os.path.splitext(imgpath)[0] + ".json") as f:
        return json.load(f)["serial"]


def sha(p):
    with open(p, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def flip(path, off):
    """Invert one byte in a scratch COPY (guaranteed to change it)."""
    with open(path, "r+b") as f:
        f.seek(off)
        b = f.read(1)
        f.seek(off)
        f.write(bytes([b[0] ^ 0xFF]))


def poke(path, off, data):
    """Test fixture mutation on a COPY. Never used on anything but our own scratch images."""
    with open(path, "r+b") as f:
        f.seek(off)
        f.write(data)


@unittest.skipIf(mk is None, "mkfakedisk not found; install W02's tool or set AXI_MKFAKEDISK")
class Detect(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        os.makedirs(SCRATCH, exist_ok=True)
        cls.base = tempfile.mkdtemp(dir=SCRATCH)
        for n in ("win-linux-esp", "protected-other-os", "mbr-windows", "unknown-parts", "blank"):
            mk.build(mk.PRESETS[n], cls.base, seed=0)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.base, ignore_errors=True)

    def copy(self, name, newname=None):
        d = tempfile.mkdtemp(dir=self.base)
        for ext in (".img", ".json"):
            shutil.copy(os.path.join(self.base, name + ext), os.path.join(d, (newname or name) + ext))
        return os.path.join(d, (newname or name) + ".img")

    def img(self, name):
        return os.path.join(self.base, name + ".img")

    def classes(self, r):
        return [p["class"] for p in r["partitions"]]

    # basic classification
    def test_dualboot(self):
        r = det.detect(self.img("win-linux-esp"))
        self.assertEqual(r["status"], "OK")
        self.assertEqual(self.classes(r), ["ESP", "WINDOWS_MSR", "WINDOWS_SYSTEM", "LINUX_FS", "LINUX_SWAP"])
        self.assertEqual(r["serial"], "FAKE-DUALBOOT-0001")
        self.assertTrue(r["free_ranges"])
        self.assertTrue(all(p["touchable"] is False for p in r["partitions"]))

    def test_mbr_and_unknown_and_blank(self):
        self.assertEqual(self.classes(det.detect(self.img("mbr-windows"))), ["WINDOWS_SYSTEM", "LINUX_FS"])
        self.assertEqual(self.classes(det.detect(self.img("unknown-parts"))), ["UNKNOWN", "UNKNOWN"])
        b = det.detect(self.img("blank"))
        self.assertEqual((b["status"], b["partitions"]), ("OK", []))
        self.assertEqual(len(b["free_ranges"]), 1)

    def test_4k_sectors(self):
        spec = {"name": "k4", "serial": "FAKE-4K-1", "size_mib": 256, "table": "gpt", "sector_size": 4096,
                "partitions": [{"type": "windows", "size_mib": 64, "fs": "ntfs"}, {"type": "linux", "size_mib": 64, "fs": "ext4"}]}
        mk.build(spec, self.base, seed=0)
        r = det.detect(self.img("k4"))
        self.assertEqual(r["sector_size"], 4096)
        self.assertEqual(self.classes(r), ["WINDOWS_SYSTEM", "LINUX_FS"])

    # MB-01: detection cannot write
    def test_mb01_readonly(self):
        p = self.img("win-linux-esp")
        before = sha(p)
        flags = []
        real = os.open
        os.open = lambda path, fl, *a, **k: (flags.append((path, fl)), real(path, fl, *a, **k))[1]
        try:
            det.detect(p)
        finally:
            os.open = real
        self.assertTrue(flags)
        self.assertTrue(all(fl & os.O_ACCMODE == os.O_RDONLY for _, fl in flags))
        self.assertEqual(sha(p), before)
        for m in ("write", "pwrite", "truncate", "flush", "writelines"):
            self.assertFalse(hasattr(det.ReadOnlyImage, m))

    def test_mb01_refuses_devices_and_symlinks(self):
        for bad in ("/dev/null", "/dev/zero", "/dev/loop0", "/sys/class", "/proc/self/mem"):
            with self.assertRaises(det.DetectError):
                det.detect(bad)
        ln = os.path.join(self.base, "link.img")
        if os.path.lexists(ln):
            os.unlink(ln)
        os.symlink(self.img("blank"), ln)
        with self.assertRaises(det.DetectError):
            det.detect(ln)
        with self.assertRaises(det.DetectError):
            det.detect(self.base)  # directory

    # MB-01 (hardening): the image is only ever opened non-O_PATH after an O_PATH|O_NOFOLLOW regular-file check
    def _spy_open(self):
        calls, real = [], os.open

        def spy(path, flags, *a, **k):
            calls.append((path, flags))
            return real(path, flags, *a, **k)
        os.open = spy
        self.addCleanup(setattr, os, "open", real)
        return calls

    @staticmethod
    def _real_opens(calls):
        return [c for c in calls if not (c[1] & getattr(os, "O_PATH", 0o10000000))]

    def test_mb01_open_sequence_o_path_then_proc_fd_readonly(self):
        p = self.img("win-linux-esp")
        calls = self._spy_open()
        det.detect(p, protected_serials=())
        self.assertTrue(calls)
        for path, fl in calls:
            if fl & getattr(os, "O_PATH", 0o10000000):
                self.assertTrue(fl & os.O_NOFOLLOW, (path, fl))             # name opened O_PATH|O_NOFOLLOW only
                self.assertEqual(os.path.abspath(path), os.path.abspath(p))
            else:
                self.assertTrue(str(path).startswith("/proc/self/fd/"), (path, fl))   # never reopened by name
                self.assertEqual(fl & os.O_ACCMODE, os.O_RDONLY)

    def test_readonlyimage_exposes_pinned_fd(self):
        p = self.img("blank")
        with det.ReadOnlyImage(p) as img:
            self.assertEqual(img.path, os.path.abspath(p))              # real path kept (sidecar lookup uses it)
            self.assertEqual(img.proc_path, "/proc/self/fd/%d" % img.fd)
            self.assertEqual(os.fstat(img.fd).st_ino, os.stat(p).st_ino)
            fd2 = os.open(img.proc_path, os.O_RDONLY)
            try:
                self.assertEqual(os.read(fd2, 8), img.read(0, 8))
            finally:
                os.close(fd2)

    def test_mb01_block_device_mock_never_opened(self):
        import stat as st_
        p = self.img("blank")
        calls = self._spy_open()
        real_fstat = os.fstat

        def fake(fd):
            r = real_fstat(fd)
            return os.stat_result((st_.S_IFBLK | 0o600,) + tuple(r)[1:])   # same inode, but claims to be a block device
        os.fstat = fake
        try:
            with self.assertRaises(det.DetectError):
                det.detect(p, protected_serials=())
        finally:
            os.fstat = real_fstat
        self.assertEqual(self._real_opens(calls), [])      # only the O_PATH open happened (it opens nothing)

    def test_mb01_fifo_never_opened(self):
        d = tempfile.mkdtemp(dir=self.base)
        f = os.path.join(d, "fifo.img")
        os.mkfifo(f)
        calls = self._spy_open()
        with self.assertRaises(det.DetectError):
            det.detect(f, protected_serials=())
        self.assertEqual(calls, [])                         # refused by lstat, no open() of any kind

    def test_mb01_symlink_swapped_in_after_check_never_opened(self):
        d = tempfile.mkdtemp(dir=self.base)
        p = os.path.join(d, "x.img")
        shutil.copy(self.img("blank"), p)
        target = os.path.join(d, "other.img")
        shutil.copy(self.img("win-linux-esp"), target)
        real = det.check_path

        def swapped(path):
            r = real(path)
            os.symlink(target, p + ".ln")
            os.replace(p + ".ln", p)                        # after the check the name is a symlink to another file
            return r
        det.check_path = swapped
        calls = self._spy_open()
        try:
            with self.assertRaises(det.DetectError):
                det.detect(p, protected_serials=())
        finally:
            det.check_path = real
        self.assertEqual(self._real_opens(calls), [])

    # MB-02: identity by serial, duplicates/missing refused
    def test_mb02_serial_resolution(self):
        a = self.img("win-linux-esp")
        b = self.copy("win-linux-esp", "clone")      # same serial in its sidecar
        c = self.img("blank")
        self.assertEqual(det.resolve([a, c], "FAKE-DUALBOOT-0001"), a)
        with self.assertRaises(det.DetectError):
            det.resolve([a, b, c], "FAKE-DUALBOOT-0001")   # duplicate => ambiguous
        with self.assertRaises(det.DetectError):
            det.resolve([a, c], "NOPE")                    # missing
        # file name never identifies a device: renaming does not change the serial
        self.assertEqual(det.detect(self.copy("win-linux-esp", "whatever"))["serial"], "FAKE-DUALBOOT-0001")

    # MB-03: protected by serial
    def test_mb03_protected(self):
        r = det.detect(self.img("protected-other-os"), protected_serials={serial_of(self.img("protected-other-os"))})
        self.assertTrue(r["protected"])
        self.assertFalse(r["auto_partition_allowed"])
        self.assertTrue(all(p["touchable"] is False and p["shrink_eligible"] is False for p in r["partitions"]))
        # matching is by serial only, not by file name
        r2 = det.detect(self.copy("protected-other-os", "innocent-name"), protected_serials={serial_of(self.img("protected-other-os"))})
        self.assertTrue(r2["protected"])
        self.assertFalse(det.detect(self.img("protected-other-os"), protected_serials={"x"})["protected"])

    # INV-24 (new wording): no default permission; override only per partition, never on a protected device
    def test_inv24_override_eligibility(self):
        r = det.detect(self.img("win-linux-esp"), protected_serials=())
        self.assertTrue(all(p["touchable"] is False for p in r["partitions"]))
        self.assertTrue(all(p["override_possible"] for p in r["partitions"]))
        hl = {p["class"]: p["hard_list"] for p in r["partitions"]}
        self.assertTrue(hl["WINDOWS_SYSTEM"] and hl["WINDOWS_MSR"] and not hl["ESP"] and not hl["LINUX_FS"])
        rp = det.detect(self.img("protected-other-os"), protected_serials={serial_of(self.img("protected-other-os"))})
        self.assertTrue(all(p["touchable"] is False and p["override_possible"] is False for p in rp["partitions"]))
        # serial matching ignores case and surrounding spaces: a formatting difference must never unprotect a disk
        rn = det.detect(self.img("protected-other-os"), protected_serials={" " + serial_of(self.img("protected-other-os")).lower() + " "})
        self.assertTrue(rn["protected"])

    # INV-57: protected list missing => fail closed
    def test_inv57_missing_protected_list_fails_closed(self):
        r = det.detect(self.img("win-linux-esp"))
        self.assertFalse(r["auto_partition_allowed"])
        self.assertTrue(any("INV-57" in x for x in r["problems"]))
        r = det.detect(self.img("win-linux-esp"), protected_serials=())
        self.assertTrue(r["auto_partition_allowed"])

    # MB-04: type/content conflict => UNKNOWN
    def test_mb04_conflict_is_unknown(self):
        p = self.copy("win-linux-esp")
        r0 = det.detect(p)
        esp = r0["partitions"][0]
        poke(p, esp["start_lba"] * 512, b"\0" * 512)
        poke(p, esp["start_lba"] * 512 + 3, b"NTFS    ")
        self.assertEqual(det.detect(p)["partitions"][0]["class"], "UNKNOWN")

    # MB-05 / INV-27: damaged, hybrid, inconsistent tables
    def test_mb05_damaged_gpt_not_repaired(self):
        p = self.copy("win-linux-esp")
        flip(p, 2 * 512 + 40)                      # corrupt an entry byte, CRC now wrong
        before = sha(p)
        r = det.detect(p)
        self.assertEqual(r["status"], "DAMAGED_TABLE")
        self.assertFalse(r["auto_partition_allowed"])
        self.assertIsNone(r["free_ranges"])
        self.assertEqual(sha(p), before)           # no auto repair

    def test_mb05_backup_mismatch_and_hybrid(self):
        p = self.copy("win-linux-esp")
        size = os.path.getsize(p)
        flip(p, size - 512 + 16)                   # break backup header CRC
        self.assertEqual(det.detect(p)["status"], "DAMAGED_TABLE")
        h = self.copy("win-linux-esp")
        poke(h, 446 + 16 + 4, b"\x83")             # real MBR entry next to protective one
        poke(h, 446 + 16 + 8, struct.pack("<II", 2048, 2048))
        r = det.detect(h)
        self.assertEqual(r["status"], "HYBRID_MBR")
        self.assertFalse(r["auto_partition_allowed"])

    def test_inv27_overlap_refuses_auto_partitioning(self):
        p = self.copy("win-linux-esp")
        # make entry 2 start inside entry 1; CRCs left stale on purpose, overlap must still be reported
        e2 = 2 * 512 + 128
        poke(p, e2 + 32, struct.pack("<Q", det.detect(self.img("win-linux-esp"))["partitions"][0]["start_lba"] + 8))
        r = det.detect(p)
        self.assertTrue(any("overlap" in x for x in r["problems"]), r["problems"])
        self.assertIsNone(r["free_ranges"])
        self.assertFalse(r["auto_partition_allowed"])

    def test_inv27_duplicate_guid(self):
        p = self.copy("win-linux-esp")
        e1 = det.detect(p)["partitions"]
        with open(p, "rb") as f:
            f.seek(2 * 512 + 16)
            g = f.read(16)
        poke(p, 2 * 512 + 128 + 16, g)
        r = det.detect(p)
        self.assertTrue(any("duplicate partition GUID" in x for x in r["problems"]))
        self.assertFalse(r["auto_partition_allowed"])

    def test_mbr_extended_loop(self):
        p = self.copy("mbr-windows")
        # slot 3: extended partition at LBA 4096 whose EBR links to itself
        poke(p, 446 + 32 + 4, b"\x05")
        poke(p, 446 + 32 + 8, struct.pack("<II", 4096, 4096))
        ebr = bytearray(512)
        ebr[446 + 4] = 0x83
        struct.pack_into("<II", ebr, 446 + 8, 1, 100)
        ebr[462 + 4] = 0x05
        struct.pack_into("<II", ebr, 462 + 8, 0, 0)   # link rel 0 => chain ends
        ebr[510:512] = b"\x55\xaa"
        poke(p, 4096 * 512, bytes(ebr))
        self.assertEqual(det.detect(p)["table"], "mbr")
        # now a real loop: link points back to the same EBR (relative offset 0 is "end", so use ext_start+0 via nonzero rel to itself)
        struct.pack_into("<II", ebr, 462 + 8, 1, 1)
        poke(p, 4096 * 512, bytes(ebr))
        poke(p, (4096 + 1) * 512, bytes(ebr))   # second EBR links to rel 1 == itself
        r = det.detect(p)
        self.assertTrue(any("loop" in x for x in r["problems"]), r["problems"])

    def test_no_table_cases(self):
        d = tempfile.mkdtemp(dir=self.base)
        z = os.path.join(d, "zero.img")
        with open(z, "wb") as f:
            f.truncate(64 << 20)
        self.assertEqual(det.detect(z)["status"], "EMPTY")
        poke(z, 1024 + 56, struct.pack("<H", 0xEF53))
        r = det.detect(z)
        self.assertEqual((r["status"], r["content_signature"]), ("WHOLE_DISK_CONTENT", "ext4"))
        self.assertFalse(r["auto_partition_allowed"])
        n = os.path.join(d, "noise.img")
        with open(n, "wb") as f:
            f.truncate(64 << 20)
        poke(n, (64 << 20) - 100, b"x")      # unrecognised data in the last MiB => not empty
        self.assertEqual(det.detect(n)["status"], "WHOLE_DISK_CONTENT")

    # MB-06: digest drift
    def test_mb06_digest_changes(self):
        p = self.copy("win-linux-esp")
        a = det.detect(p)["table_digest"]
        self.assertEqual(a, det.detect(p)["table_digest"])
        flip(p, 2 * 512 + 40)
        self.assertNotEqual(a, det.detect(p)["table_digest"])

    # MB-09: containers classified, never shrink-eligible
    def test_mb09_containers_and_no_shrink(self):
        p = self.copy("win-linux-esp")
        ps = det.detect(p)["partitions"]
        win, lin = ps[2], ps[3]
        poke(p, win["start_lba"] * 512, b"\0" * 16)
        poke(p, win["start_lba"] * 512 + 3, b"-FVE-FS-")
        poke(p, lin["start_lba"] * 512 + 1024 + 56, b"\0\0")
        poke(p, lin["start_lba"] * 512, b"LUKS\xba\xbe")
        r = det.detect(p)
        self.assertEqual(r["partitions"][2]["class"], "BITLOCKER")
        self.assertEqual(r["partitions"][3]["class"], "LUKS")
        for pp in r["partitions"]:
            self.assertFalse(pp["shrink_eligible"])
        for c in ("WINDOWS_SYSTEM", "LINUX_FS", "ESP", "UNKNOWN"):
            self.assertFalse(det.shrink_eligible(c))   # deferred in 0.x (L09 decision)

    # MB-13: scanning several disks only ever opens read-only
    def test_mb13_multi_disk_scan_readonly(self):
        flags = []
        real = os.open
        os.open = lambda path, fl, *a, **k: (flags.append(fl), real(path, fl, *a, **k))[1]
        hashes = {n: sha(self.img(n)) for n in ("win-linux-esp", "protected-other-os", "mbr-windows")}
        try:
            for n in hashes:
                det.detect(self.img(n))
        finally:
            os.open = real
        self.assertTrue(all(f & os.O_ACCMODE == os.O_RDONLY for f in flags))
        self.assertEqual(hashes, {n: sha(self.img(n)) for n in hashes})


if __name__ == "__main__":
    # A run where tests were skipped (e.g. mkfakedisk missing) is NOT a pass: exit 3 unless --allow-skip.
    allow = "--allow-skip" in sys.argv
    if allow:
        sys.argv.remove("--allow-skip")
    res = unittest.main(exit=False).result
    if not res.wasSuccessful():
        sys.exit(1)
    if res.skipped and not allow:
        print(f"FAIL: {len(res.skipped)} test(s) skipped (mkfakedisk missing?); not a pass. Use --allow-skip to accept.", file=sys.stderr)
        sys.exit(3)
