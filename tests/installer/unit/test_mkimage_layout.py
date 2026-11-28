# SPDX-License-Identifier: MIT
"""Size and offset arithmetic tests for mkimage (T038, W12). Image FILES only; scratch under
$AXIOVARN_SCRATCH (default ~/.cache/axiovarn/scratch), a private mkdtemp per test, removed after every test (only ours).

Two layers:
 1. ORACLE + independent GPT checker, built only from the GPT spec (512-byte sectors, 1 MiB alignment).
    They are self-tested here (host-tested) so the real-tool tests cannot pass vacuously.
 2. Real-tool tests through tools/installer/mkimage (or $MKIMAGE). They SKIP LOUDLY (runner exits 1 unless
    --allow-skip) if the tool or sgdisk is absent.
Sector size 512 only (stage 1). Any disagreement between oracle and tool is a finding for L09, not a test edit."""
import os, shutil, struct, uuid, subprocess, sys, tempfile, unittest, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
SCRATCH = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
SEC, MIB = 512, 1 << 20
ALIGN = MIB // SEC           # 2048 sectors
ARRAY_SECTORS = 32           # 128 entries x 128 bytes / 512
FIRST_USABLE = 2 + ARRAY_SECTORS   # LBA 34
MAX_DISK = 1 << 63           # anything at or above is an overflow for signed 64-bit offsets


class Refuse(Exception):
    """Oracle says: this request must be refused."""


# ---------------------------------------------------------------- oracle (spec only)
def oracle_layout(disk_bytes, part_bytes):
    """Return [(start_lba, end_lba_inclusive)] for partitions packed from LBA 2048, each start 1 MiB
    aligned, plus geometry. Raises Refuse for requests that cannot be honoured."""
    if not isinstance(disk_bytes, int) or disk_bytes <= 0 or disk_bytes % SEC:
        raise Refuse("disk size must be a positive multiple of 512")
    if disk_bytes >= MAX_DISK:
        raise Refuse("disk size overflows signed 64-bit offsets")
    if not part_bytes:
        raise Refuse("no partitions")
    n = disk_bytes // SEC
    first_usable, last_usable = FIRST_USABLE, n - 1 - ARRAY_SECTORS - 1   # N-34
    parts, cur = [], ALIGN
    for sz in part_bytes:
        if not isinstance(sz, int) or sz <= 0 or sz % MIB:
            raise Refuse("partition size must be a positive multiple of 1 MiB")
        start = -(-cur // ALIGN) * ALIGN
        end = start + sz // SEC - 1
        if end > last_usable:
            raise Refuse("partitions do not fit before the backup GPT")
        parts.append((start, end)); cur = end + 1
    return {"n": n, "first_usable": first_usable, "last_usable": last_usable,
            "backup_array": n - 1 - ARRAY_SECTORS, "backup_hdr": n - 1, "parts": parts}

def oracle_min_disk_bytes(part_bytes):
    """Smallest disk (512-byte multiple) that fits the partitions: 2048 sector gap + partitions + backup GPT (33)."""
    return (ALIGN + sum(part_bytes) // SEC + ARRAY_SECTORS + 1) * SEC


# ---- stage 1 rules from docs/installer/15-stage1-layout.md (W03 draft v1, agent/L09-W03-T038 fce60f42)
ESP_GUID = uuid.UUID("C12A7328-F81F-11D2-BA4B-00A0C93EC93B")
BIOSBOOT_GUID = uuid.UUID("21686148-6449-6E6F-744E-656564454649")
ROOT_GUID = uuid.UUID("7F25C547-6C7D-4307-8637-B347D81CE3BA")
# ESP minimum: MEASURED, not assumed. mtools 4.0.49 `mformat -F -T <sectors>` (W02's command shape) makes a
# spec-compliant FAT32 (>= 65525 clusters, fsck.fat clean, mcopy roundtrip) from 33 MiB; 32 MiB gives 64496 clusters
# and fsck.fat warns it is not FAT32. 33 is the hard floor; a stricter tool policy (34 in doc 15 draft, 36 reported
# by W02; NOT reproduced: 33..36 all clean here) is a tool policy. W03 measured the same counts independently
# and keeps 34 MiB (1 MiB margin) as the REQUIRED floor in doc 15, so the oracle refuses below 34. Root min 8.
FAT32_HARD_FLOOR_MIB = 33
ESP_MIN_MIB, ROOT_MIN_MIB = 34, 8

def stage1_min_image_bytes(esp_mib, root_mib):
    return (1 + esp_mib + 1 + root_mib + 1) * MIB

def stage1_layout(image_bytes, esp_mib, root_mib):
    """Doc 15 rules (image multiple of 1 MiB, >= min image, esp>=34, root>=8) with the partition ORDER proven by W04
    with real tools: p1 BIOSBOOT (ef02, 1 MiB, LBA 2048..4095), p2 ESP, p3 ROOT. NOTE: doc 15 draft v1 lists ESP first;
    that is a doc/tool disagreement reported to W03 and L09. The sizes (hence minimum image size) are unaffected."""
    if not all(isinstance(x, int) and not isinstance(x, bool) for x in (image_bytes, esp_mib, root_mib)):
        raise Refuse("sizes must be integers")
    if esp_mib < ESP_MIN_MIB: raise Refuse("esp below minimum")
    if root_mib < ROOT_MIN_MIB: raise Refuse("root below minimum")
    if image_bytes <= 0 or image_bytes % MIB: raise Refuse("image size must be a positive multiple of 1 MiB")
    if image_bytes < stage1_min_image_bytes(esp_mib, root_mib): raise Refuse("image below minimum size")
    lay = oracle_layout(image_bytes, [MIB, esp_mib * MIB, root_mib * MIB])
    lay["types"] = [BIOSBOOT_GUID, ESP_GUID, ROOT_GUID]
    return lay


# ---------------------------------------------------------------- independent GPT reader / checker
class GptError(Exception):
    pass

def parse_gpt(path):
    """Strict reader: verifies signature, header and array CRCs on BOTH copies, mirrored LBAs, usable range."""
    with open(path, "rb") as f:
        size = os.fstat(f.fileno()).st_size
        n = size // SEC
        def rd(lba, cnt=1):
            f.seek(lba * SEC); return f.read(cnt * SEC)
        pmbr = rd(0)
        if pmbr[510:512] != b"\x55\xaa" or pmbr[450] != 0xEE:
            raise GptError("no protective MBR")
        out = {}
        for tag, lba in (("primary", 1), ("backup", n - 1)):
            h = bytearray(rd(lba)[:92])
            if h[:8] != b"EFI PART": raise GptError(tag + ": no header at LBA %d" % lba)
            crc = struct.unpack_from("<I", h, 16)[0]; h[16:20] = b"\0" * 4
            if zlib.crc32(bytes(h)) != crc: raise GptError(tag + ": header CRC")
            cur, bak, fu, lu = struct.unpack_from("<QQQQ", h, 24)
            arr_lba, cnt, esz, acrc = struct.unpack_from("<QIII", h, 72)
            arr = rd(arr_lba, -(-cnt * esz // SEC))[:cnt * esz]
            if zlib.crc32(arr) != acrc: raise GptError(tag + ": array CRC")
            out[tag] = dict(cur=cur, bak=bak, fu=fu, lu=lu, arr_lba=arr_lba, cnt=cnt, esz=esz, arr=arr)
    p, b = out["primary"], out["backup"]
    if (p["cur"], p["bak"]) != (1, n - 1) or (b["cur"], b["bak"]) != (n - 1, 1):
        raise GptError("current/backup LBAs not mirrored")
    if (p["fu"], p["lu"]) != (b["fu"], b["lu"]) or p["arr"] != b["arr"]:
        raise GptError("primary and backup disagree")
    if (p["cnt"], p["esz"]) != (128, 128): raise GptError("entry array is not 128 x 128")
    parts = []
    for i in range(p["cnt"]):
        e = p["arr"][i * 128:(i + 1) * 128]
        if e[:16] == b"\0" * 16: continue
        parts.append(dict(index=i, type=uuid.UUID(bytes_le=bytes(e[:16])), first=struct.unpack_from("<Q", e, 32)[0], last=struct.unpack_from("<Q", e, 40)[0]))
    return dict(size=size, n=n, first_usable=p["fu"], last_usable=p["lu"], primary_array=p["arr_lba"],
                backup_array=b["arr_lba"], parts=parts)

def check_against_oracle(path, disk_bytes, part_bytes, exp=None):
    """Raise AssertionError on any deviation from the oracle (offsets, alignment, off-by-one at the end)."""
    exp, got = exp or oracle_layout(disk_bytes, part_bytes), parse_gpt(path)
    assert got["size"] == disk_bytes, "file size %d != requested %d" % (got["size"], disk_bytes)
    assert (got["first_usable"], got["last_usable"]) == (exp["first_usable"], exp["last_usable"]), "usable range"
    assert (got["primary_array"], got["backup_array"]) == (2, exp["backup_array"]), "array LBAs"
    assert [(p["first"], p["last"]) for p in got["parts"]] == exp["parts"], "partition extents"
    if "types" in exp:
        assert [p["type"] for p in got["parts"]] == exp["types"], "partition type GUIDs"
    for p in got["parts"]:
        assert p["first"] % ALIGN == 0, "partition %d start not 1 MiB aligned" % p["index"]
        assert p["last"] <= got["last_usable"], "partition runs into the backup GPT"
    return got

def build_with_oracle(path, disk_bytes, part_bytes):
    """Independent writer used only to self-test the checker (never to produce images for the product)."""
    exp = oracle_layout(disk_bytes, part_bytes)
    n = exp["n"]
    arr = bytearray(128 * 128)
    for i, (s, e) in enumerate(exp["parts"]):
        arr[i * 128:i * 128 + 16] = bytes([0x11 + i]) * 16
        arr[i * 128 + 16:i * 128 + 32] = bytes([0x21 + i]) * 16
        struct.pack_into("<QQ", arr, i * 128 + 32, s, e)
    def hdr(cur, bak, arr_lba):
        h = bytearray(92); h[:8] = b"EFI PART"; struct.pack_into("<IIII", h, 8, 0x10000, 92, 0, 0)
        struct.pack_into("<QQQQ", h, 24, cur, bak, exp["first_usable"], exp["last_usable"])
        h[56:72] = b"\x33" * 16; struct.pack_into("<QIII", h, 72, arr_lba, 128, 128, zlib.crc32(bytes(arr)))
        struct.pack_into("<I", h, 16, zlib.crc32(bytes(h))); return bytes(h)
    with open(path, "wb") as f:
        f.truncate(disk_bytes)
        pm = bytearray(SEC); pm[450] = 0xEE; pm[510:512] = b"\x55\xaa"
        f.seek(0); f.write(pm)
        f.seek(SEC); f.write(hdr(1, n - 1, 2)); f.seek(2 * SEC); f.write(arr)
        f.seek(exp["backup_array"] * SEC); f.write(arr); f.seek((n - 1) * SEC); f.write(hdr(n - 1, 1, exp["backup_array"]))


# ---------------------------------------------------------------- real tool adapter (contract pending)
class RealTool:
    """tools/installer/mkimage (W01): `mkimage create IMAGE --size=N --esp-mib N --root-mib N [--overwrite] [--disk-guid G]`.
    Exit 0 ok, 2 refusal/failure, 3 missing sgdisk. $MKIMAGE overrides the path (e.g. an overlay while the tool is
    not in main). The disk GUID is fixed so images are deterministic."""
    path = os.environ.get("MKIMAGE") or os.path.join(REPO, "tools", "installer", "mkimage")
    GUID = "11111111-2222-3333-4444-555555555555"
    @classmethod
    def available(cls):
        return os.path.isfile(cls.path) and shutil.which("sgdisk") is not None
    @classmethod
    def create(cls, image, image_bytes, esp_mib, root_mib):
        r = subprocess.run([cls.path, "create", image, "--size=%d" % image_bytes, "--esp-mib=%d" % esp_mib,
                            "--root-mib=%d" % root_mib, "--disk-guid", cls.GUID],
                           capture_output=True, text=True, timeout=120)
        if r.returncode != 0:
            raise RuntimeError("mkimage rc=%d: %s" % (r.returncode, (r.stdout + r.stderr).strip()[:300]))


def scratch_dir():
    os.makedirs(SCRATCH, exist_ok=True)
    return tempfile.mkdtemp(prefix="w12-layout-", dir=SCRATCH)


# ---------------------------------------------------------------- tests of the oracle and the checker
class OracleTests(unittest.TestCase):
    def setUp(self):
        self.d = scratch_dir(); self.addCleanup(shutil.rmtree, self.d, True)
    def img(self, disk, parts):
        p = os.path.join(self.d, "o.img"); build_with_oracle(p, disk, parts); return p

    def test_alignment_first_partition_at_lba_2048(self):
        o = oracle_layout(64 * MIB, [8 * MIB, 16 * MIB])
        self.assertEqual(o["parts"][0][0], 2048); self.assertEqual(o["parts"][1][0], 2048 + 8 * MIB // SEC)
        for s, _ in o["parts"]: self.assertEqual(s % ALIGN, 0)
    def test_geometry_constants(self):
        o = oracle_layout(64 * MIB, [MIB]); n = 64 * MIB // SEC
        self.assertEqual((o["first_usable"], o["last_usable"], o["backup_array"], o["backup_hdr"]), (34, n - 34, n - 33, n - 1))
    def test_minimum_image_size_is_exact(self):
        parts = [4 * MIB, 8 * MIB]; m = oracle_min_disk_bytes(parts)
        o = oracle_layout(m, parts)
        self.assertEqual(o["parts"][-1][1], o["last_usable"])   # at the minimum the last partition ends exactly on the last usable LBA
        with self.assertRaises(Refuse): oracle_layout(m - SEC, parts)        # one sector short: refused
        self.assertEqual(m % SEC, 0)
    def test_end_of_disk_off_by_one(self):
        parts = [4 * MIB]; m = oracle_min_disk_bytes(parts); o = oracle_layout(m, parts)
        # last partition ends exactly one sector before the backup array starts at the minimum size:
        self.assertEqual(o["parts"][0][1] + 1, o["backup_array"])
        o2 = oracle_layout(m + SEC, parts); self.assertEqual(o2["parts"][0][1] + 2, o2["backup_array"])
    def test_refusals(self):
        for disk, parts in [(0, [MIB]), (-512, [MIB]), (64 * MIB + 1, [MIB]), (64 * MIB, []), (64 * MIB, [0]),
                            (64 * MIB, [MIB + SEC]), (64 * MIB, [-MIB]), (MIB, [MIB]), (64 * MIB, [100 * MIB]),
                            (MAX_DISK, [MIB]), (1 << 64, [MIB]), (1 << 80, [MIB])]:
            with self.subTest(disk=disk, parts=parts):
                with self.assertRaises(Refuse): oracle_layout(disk, parts)
        for bad in (1.5, "4096", None):
            with self.assertRaises(Refuse): oracle_layout(bad, [MIB])
    def test_just_below_overflow_is_not_refused_by_arithmetic(self):
        o = oracle_layout(MAX_DISK - SEC, [MIB]); self.assertEqual(o["n"], (MAX_DISK - SEC) // SEC)

    # doc 15 totals (W03) reproduced by the oracle; partition order per W04 (BIOSBOOT, ESP, ROOT)
    def test_doc15_default_table(self):
        o = stage1_layout(stage1_min_image_bytes(1024, 64), 1024, 64)
        self.assertEqual(o["n"], 2234368); self.assertEqual(o["n"] * SEC, 1143996416)
        self.assertEqual(o["last_usable"], 2234334); self.assertEqual(o["backup_hdr"], 2234367)
        self.assertEqual(o["parts"], [(2048, 4095), (4096, 2101247), (2101248, 2232319)])   # BIOSBOOT, ESP, ROOT
    def test_doc15_small_table(self):
        o = stage1_layout(stage1_min_image_bytes(34, 8), 34, 8)
        self.assertEqual(o["n"], 92160); self.assertEqual(o["n"] * SEC, 47185920)
        self.assertEqual((o["last_usable"], o["backup_hdr"]), (92126, 92159))
        self.assertEqual(o["parts"], [(2048, 4095), (4096, 73727), (73728, 90111)])
        self.assertEqual(o["last_usable"] - o["parts"][-1][1], 2015)      # doc: 2,015 unallocated sectors
    def test_stage1_leftover_stays_unallocated(self):
        o = stage1_layout(stage1_min_image_bytes(34, 8) + 16 * MIB, 34, 8)
        self.assertEqual(o["parts"][-1], (73728, 90111))                 # root is NOT expanded
    def test_stage1_refusals(self):
        m = stage1_min_image_bytes(34, 8)  # 34 MiB ESP accepted; 33 (valid FAT32 but under the required floor) and 32 refused
        for args in [(m - MIB, 34, 8), (m + SEC, 34, 8), (m - SEC, 34, 8), (0, 34, 8), (-MIB, 34, 8),
                     (m, 33, 8), (m, 32, 8), (m, 34, 7), (m, 0, 8), (m, 34, 0), (m, -34, 8), (MAX_DISK, 34, 8),
                     (1 << 64, 34, 8), (1 << 80, 34, 8), (m, True, 8), (m, 34.0, 8), (m, "34", 8)]:
            with self.subTest(args=args):
                with self.assertRaises(Refuse): stage1_layout(*args)
    def test_stage1_minimum_is_exactly_one_mib_head_and_tail(self):
        m = stage1_min_image_bytes(34, 8); o = stage1_layout(m, 34, 8)
        self.assertEqual(o["parts"][0][0], 2048)                          # 1 MiB head
        self.assertEqual(o["n"] - 1 - o["parts"][-1][1], 2048)             # 1 MiB tail: p3 end to backup header LBA
    def test_stage1_types_and_order(self):
        o = stage1_layout(stage1_min_image_bytes(34, 8), 34, 8)
        self.assertEqual([str(t).upper() for t in o["types"]],
                         ["21686148-6449-6E6F-744E-656564454649", "C12A7328-F81F-11D2-BA4B-00A0C93EC93B", "7F25C547-6C7D-4307-8637-B347D81CE3BA"])

    # the checker must catch what it claims to catch (so tool tests cannot pass vacuously)
    def test_checker_accepts_oracle_image(self):
        parts = [4 * MIB, 8 * MIB]; p = self.img(oracle_min_disk_bytes(parts), parts)
        check_against_oracle(p, oracle_min_disk_bytes(parts), parts)
    def test_checker_detects_wrong_file_size(self):
        parts = [4 * MIB]; m = oracle_min_disk_bytes(parts); p = self.img(m + MIB, parts)
        with self.assertRaises(AssertionError): check_against_oracle(p, m, parts)
    def test_checker_detects_misaligned_start_and_overrun_and_crc(self):
        parts = [4 * MIB]; m = oracle_min_disk_bytes(parts) + 8 * MIB; p = self.img(m, parts)
        raw = bytearray(open(p, "rb").read())
        def corrupt(mut):
            r = bytearray(raw); mut(r); q = p + ".x"; open(q, "wb").write(r); return q
        n = m // SEC
        # misaligned start in both arrays (CRC not fixed): GPT parser must flag CRC, proving CRCs are checked
        q = corrupt(lambda r: struct.pack_into("<Q", r, 2 * SEC + 32, 2049))
        with self.assertRaises(GptError): parse_gpt(q)
        # backup header one sector off
        q = corrupt(lambda r: r.__setitem__(slice((n - 1) * SEC, n * SEC), b"\0" * SEC))
        with self.assertRaises(GptError): parse_gpt(q)
        # protective MBR missing
        q = corrupt(lambda r: r.__setitem__(slice(450, 451), b"\0"))
        with self.assertRaises(GptError): parse_gpt(q)
    def test_checker_detects_shifted_partition_with_valid_crcs(self):
        parts = [4 * MIB]; m = oracle_min_disk_bytes(parts) + 8 * MIB
        p = os.path.join(self.d, "shift.img"); build_with_oracle(p, m, parts)
        # rebuild with a start one sector late (valid CRCs) by patching the oracle's partition list
        orig = oracle_layout
        try:
            globals()["oracle_layout"] = lambda d, pb: dict(orig(d, pb), parts=[(2049, 2049 + 4 * MIB // SEC - 1)])
            build_with_oracle(p, m, parts)
        finally:
            globals()["oracle_layout"] = orig
        parse_gpt(p)                                      # structurally valid ...
        with self.assertRaises(AssertionError): check_against_oracle(p, m, parts)   # ... but wrong offsets: caught


# ---------------------------------------------------------------- measured FAT32 floor (real mtools + dosfstools, image FILES)
def _tool(name):
    return shutil.which(name)
need_fat = unittest.skipUnless(all(_tool(t) for t in ("mformat", "mcopy", "mmd", "fsck.fat")),
                               "mtools/dosfstools missing: FAT32 floor measurement NOT RUN")

class Fat32FloorTests(unittest.TestCase):
    def setUp(self):
        self.d = scratch_dir(); self.addCleanup(shutil.rmtree, self.d, True)
    def fsck_clean(self, mib):
        f = os.path.join(self.d, "e%d.img" % mib)
        with open(f, "wb") as fh: fh.truncate(mib * MIB)
        r = subprocess.run(["mformat", "-i", f, "-F", "-T", str(mib * MIB // SEC), "-v", "AXESP", "::"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        payload = os.path.join(self.d, "p"); open(payload, "wb").write(os.urandom(50000))
        for c in (["mmd", "-i", f, "::/EFI"], ["mcopy", "-i", f, payload, "::/EFI/B.EFI"]):
            self.assertEqual(subprocess.run(c, capture_output=True).returncode, 0)
        r = subprocess.run(["fsck.fat", "-n", f], capture_output=True, text=True)
        return r.returncode == 0 and "less than the required minimum" not in r.stdout + r.stderr
    @need_fat
    def test_fat32_floor_is_33_mib(self):
        self.assertFalse(self.fsck_clean(FAT32_HARD_FLOOR_MIB - 1), "32 MiB must NOT be a valid FAT32")
        for m in (FAT32_HARD_FLOOR_MIB, ESP_MIN_MIB, 35, 36):
            self.assertTrue(self.fsck_clean(m), "%d MiB should be a clean FAT32" % m)


# ---------------------------------------------------------------- tests of the real tool (skip loudly until wired)
need_tool = unittest.skipUnless(RealTool.available(), "mkimage or sgdisk not found (set MKIMAGE); real-tool layout tests NOT RUN")

class RealToolTests(unittest.TestCase):
    def setUp(self):
        self.d = scratch_dir(); self.addCleanup(shutil.rmtree, self.d, True)
    @need_tool
    def test_matrix_of_sizes_matches_oracle(self):
        for img, esp, root in [(stage1_min_image_bytes(34, 8), 34, 8), (stage1_min_image_bytes(34, 8) + MIB, 34, 8),
                               (stage1_min_image_bytes(40, 16) + 16 * MIB, 40, 16)]:
            p = os.path.join(self.d, "m.img")
            if os.path.exists(p): os.remove(p)
            RealTool.create(p, img, esp, root)
            check_against_oracle(p, img, None, exp=stage1_layout(img, esp, root))
    @need_tool
    def test_refused_sizes_never_create_the_file(self):
        m = stage1_min_image_bytes(34, 8)
        for img, esp, root in [(m - MIB, 34, 8), (m + SEC, 34, 8), (m - SEC, 34, 8), (0, 34, 8), (m, 33, 8), (m, 32, 8), (m, 34, 7),
                               (MAX_DISK, 34, 8), (1 << 64, 34, 8)]:
            p = os.path.join(self.d, "r.img")
            with self.assertRaises(Exception): RealTool.create(p, img, esp, root)
            self.assertFalse(os.path.exists(p), "file created for refused request %r" % ((img, esp, root),))
    @need_tool
    def test_huge_sizes_refused_before_any_allocation(self):
        for img in (1 << 62, 1 << 63, 1 << 64, 1 << 80, 10 ** 30):
            p = os.path.join(self.d, "h.img")
            with self.assertRaises(Exception): RealTool.create(p, img, 34, 8)
            self.assertFalse(os.path.exists(p))
    @need_tool
    def test_end_of_disk_backup_gpt_exact(self):
        img = stage1_min_image_bytes(34, 8) + MIB; p = os.path.join(self.d, "e.img")
        RealTool.create(p, img, 34, 8); g = parse_gpt(p)
        self.assertEqual((g["backup_array"], g["last_usable"]), (g["n"] - 33, g["n"] - 34))


if __name__ == "__main__":
    allow = "--allow-skip" in sys.argv
    if allow: sys.argv.remove("--allow-skip")
    res = unittest.main(exit=False, verbosity=1).result
    if res.skipped:
        print("\n*** SKIPPED %d REQUIRED TEST(S): %s" % (len(res.skipped), "; ".join(sorted({r for _, r in res.skipped}))), file=sys.stderr)
        if not allow:
            print("*** failing: skips are not passes (--allow-skip only for local exploration)", file=sys.stderr); sys.exit(1)
    sys.exit(0 if res.wasSuccessful() else 1)
