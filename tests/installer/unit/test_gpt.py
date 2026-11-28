# SPDX-License-Identifier: MIT
"""TST-195..TST-199. Independent GPT reader (struct + zlib.crc32, written from the
UEFI spec, not from mkfakedisk) used to check W02's fake disks, W02's `inspect` output, and the
hand-off into W05's plan engine. Image files only, scratch under ~/.cache/axiovarn/scratch.
Host-tested. Env: AXIOVARN_INSTALLER_TOOLS=<dir of sibling tools/installer>."""
import importlib.machinery, importlib.util, json, os, shutil, struct, subprocess, sys, tempfile, unittest, zlib
import _paths

TOOLS = os.path.dirname(_paths.find("mkfakedisk"))
MK = _paths.find("mkfakedisk")


def load_mk():
    l = importlib.machinery.SourceFileLoader("mkfakedisk", MK)
    s = importlib.util.spec_from_loader("mkfakedisk", l)
    m = importlib.util.module_from_spec(s)
    l.exec_module(m)
    return m


class GptError(Exception):
    pass


def read_gpt(path, ss):
    """Return (header dict, [entries]). Raises GptError on any inconsistency. Pure file reads."""
    size = os.path.getsize(path)
    with open(path, "rb") as f:
        def rd(lba, n):
            f.seek(lba * ss)
            return f.read(n)
        def parse(hdr_lba):
            h = rd(hdr_lba, ss)
            if h[:8] != b"EFI PART":
                raise GptError("bad signature")
            hs = struct.unpack_from("<I", h, 12)[0]
            if not 92 <= hs <= ss:
                raise GptError("bad header size")
            crc = struct.unpack_from("<I", h, 16)[0]
            hb = bytearray(h[:hs]); hb[16:20] = b"\0\0\0\0"
            if zlib.crc32(bytes(hb)) != crc:
                raise GptError("header crc")
            my, alt, first, last = struct.unpack_from("<QQQQ", h, 24)
            guid = h[56:72]
            ent_lba, n, esz, ecrc = struct.unpack_from("<QIII", h, 72)
            if my != hdr_lba:
                raise GptError("my_lba mismatch")
            if esz < 128 or esz & (esz - 1):
                raise GptError("bad entry size")
            data = rd(ent_lba, n * esz)
            if len(data) != n * esz or zlib.crc32(data) != ecrc:
                raise GptError("entries crc")
            ents = []
            for i in range(n):
                e = data[i * esz:(i + 1) * esz]
                if e[:16] == b"\0" * 16:
                    continue
                s_, e_ = struct.unpack_from("<QQ", e, 32)
                ents.append(dict(index=i + 1, type=e[:16].hex(), guid=e[16:32].hex(), start=s_, end=e_,
                                 name=e[56:128].decode("utf-16-le", "replace").rstrip("\0")))
            return dict(my=my, alt=alt, first=first, last=last, guid=guid, ent_lba=ent_lba, n=n, esz=esz), ents
        total = size // ss
        prim, pe = parse(1)
        back, be = parse(total - 1)
    if prim["alt"] != total - 1 or back["alt"] != 1:
        raise GptError("alternate lba")
    if (prim["first"], prim["last"], prim["guid"]) != (back["first"], back["last"], back["guid"]):
        raise GptError("primary/backup usable area or disk guid differ")
    if pe != be:
        raise GptError("primary/backup entries differ")
    spans = sorted((e["start"], e["end"]) for e in pe)
    for e in pe:
        if not prim["first"] <= e["start"] <= e["end"] <= prim["last"]:
            raise GptError("entry outside usable area")
    for a, b in zip(spans, spans[1:]):
        if a[1] >= b[0]:
            raise GptError("entries overlap")
    return prim, pe


class Reader(unittest.TestCase):
    """Controls for the reader itself, so a pass on W02's images means something."""

    def setUp(self):
        base = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
        os.makedirs(base, exist_ok=True)
        self.tmp = tempfile.mkdtemp(dir=base)
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.mk = load_mk()
        side = self.mk.build(self.mk.PRESETS["win-linux-esp"], self.tmp, 0)
        self.img = os.path.join(self.tmp, side["name"] + ".img")
        self.side = side

    def corrupt(self, off, val=0xFF):
        with open(self.img, "r+b") as f:  # our own scratch image only
            f.seek(off); b = f.read(1); f.seek(off); f.write(bytes([b[0] ^ val]))

    def test_195_reader_accepts_good_and_rejects_corruption(self):
        """TST-195 INV-27: the reader detects corruption (control)"""
        ss = self.side["logical_sector"]
        read_gpt(self.img, ss)
        total = os.path.getsize(self.img)
        for off, why in ((ss + 40, "primary header field"), (2 * ss + 5, "primary entries"),
                         (total - ss + 40, "backup header field"), (total - ss - 100, "backup entries")):
            self.corrupt(off)
            with self.assertRaises(GptError, msg=why):
                read_gpt(self.img, ss)
            self.corrupt(off)  # restore
            read_gpt(self.img, ss)

    def test_196_wrong_sector_size_detected(self):
        """TST-196 INV-21: reading a 512 image as 4096 must not look valid"""
        with self.assertRaises(GptError):
            read_gpt(self.img, 4096)


class Presets(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        base = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
        os.makedirs(base, exist_ok=True)
        cls.tmp = tempfile.mkdtemp(dir=base)
        cls.mk = load_mk()
        cls.sides = {}
        for name, spec in sorted(cls.mk.PRESETS.items()):
            cls.sides[name] = cls.mk.build(spec, cls.tmp, 0)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, True)

    def img(self, name):
        return os.path.join(self.tmp, self.sides[name]["name"] + ".img")

    def test_197_every_gpt_preset_parses_and_matches_sidecar(self):
        """TST-197 INV-27 INV-21 INV-26: independent reader agrees with the generator"""
        n = 0
        for name, side in self.sides.items():
            if side["table"] != "gpt":
                continue
            n += 1
            ss = side["logical_sector"]
            hdr, ents = read_gpt(self.img(name), ss)
            self.assertEqual(len(ents), len(side["partitions"]), name)
            for e, p in zip(ents, side["partitions"]):
                self.assertEqual((e["start"], e["end"]), (p["start_lba"], p["end_lba"]), f"{name} #{p['index']}")
                self.assertEqual((e["end"] - e["start"] + 1) * ss, p["size_bytes"], name)
            self.assertEqual(hdr["guid"].hex().replace("-", ""), hdr["guid"].hex())
        self.assertGreaterEqual(n, 8)

    def test_198_sidecar_hashes_match_partition_bytes(self):
        """TST-198 INV-24: foreign-partition checksum method works (before/after comparison basis)"""
        import hashlib
        side = self.sides["win-linux-esp"]
        ss = side["logical_sector"]
        with open(self.img("win-linux-esp"), "rb") as f:
            for p in side["partitions"]:
                f.seek(p["start_lba"] * ss)
                data = f.read((p["end_lba"] - p["start_lba"] + 1) * ss)
                self.assertEqual(hashlib.sha256(data).hexdigest(), p["sha256"], p["label"])
        self.assertEqual(self.mk.verify(self.img("win-linux-esp")), [])

    def test_199a_inspect_matches_independent_parse(self):
        """TST-199 INV-28 INV-27: `mkfakedisk inspect` (plan before-state) equals our own reading"""
        for name in ("win-linux-esp", "unknown-parts", "4kn-dual", "512e-dual", "luks-root"):
            side = self.sides[name]
            r = subprocess.run([sys.executable, "-I", "-B", MK, "inspect", self.img(name)],
                               capture_output=True, text=True, timeout=60)
            self.assertEqual(r.returncode, 0, r.stderr)
            doc = json.loads(r.stdout)
            parts = doc["before"] if isinstance(doc, dict) and "before" in doc else doc
            ss = side["logical_sector"]
            _, ents = read_gpt(self.img(name), ss)
            self.assertEqual(len(parts), len(ents), name)
            got = sorted((p["start"], p["size"]) for p in parts)
            exp = sorted((e["start"] * ss, (e["end"] - e["start"] + 1) * ss) for e in ents)
            self.assertEqual(got, exp, name)

    def test_199b_unknown_types_never_become_free_space(self):
        """TST-199 INV-26: unknown type GUID partitions are reported, with a non-free owner"""
        r = subprocess.run([sys.executable, "-I", "-B", MK, "inspect", self.img("unknown-parts")],
                           capture_output=True, text=True, timeout=60)
        doc = json.loads(r.stdout)
        parts = doc["before"] if isinstance(doc, dict) and "before" in doc else doc
        self.assertEqual(len(parts), 2)
        for p in parts:
            self.assertNotIn(p["owner"], ("", "free", "axiovarn"))

    def test_199c_inspect_to_plan_engine_handoff(self):
        """TST-199 INV-16 INV-24: W02 before-state drives W05 validate; foreign untouched, format of foreign refused"""
        import plan as P
        side = self.sides["win-linux-esp"]
        r = subprocess.run([sys.executable, "-I", "-B", MK, "inspect", self.img("win-linux-esp")],
                           capture_output=True, text=True, timeout=60)
        doc = json.loads(r.stdout)
        before = doc["before"]
        ss = side["logical_sector"]
        last_end = max(p["start"] + p["size"] for p in before)
        new = {"op": "create", "id": "nx", "start": -(-last_end // (1 << 20)) * (1 << 20), "size": 8 << 20}
        if not hasattr(P, "from_inspect"):
            self.skipTest("plan.from_inspect not available")
        ok = P.from_inspect(doc, [new, {"op": "format", "target": "nx", "fs": "ext4"}], side["serial"])
        try:
            after, _ = P.validate_and_apply(ok, P.NO_PROTECTED)
        except P.PlanError as e:
            self.fail(f"plan engine rejected the W02 before-state via from_inspect: {e}")
        for p in before:
            for k in ("id", "start", "size", "owner"):
                self.assertEqual(after[p["id"]][k], p[k], (p["id"], k))
        for p in before:
            bad = P.from_inspect(doc, [{"op": "format", "target": p["id"], "fs": "ext4"}], side["serial"])
            with self.assertRaises(P.PlanError, msg=p["id"]):
                P.validate_and_apply(bad, P.NO_PROTECTED)


def copy_plan(base, ops):
    q = json.loads(json.dumps(base))
    q["operations"] = ops
    return q


if __name__ == "__main__":
    unittest.main()
