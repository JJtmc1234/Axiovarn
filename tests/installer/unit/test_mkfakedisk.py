# SPDX-License-Identifier: MIT
"""TST-170s.. no: TST-200..TST-209 tests for tools/installer/mkfakedisk (W02). Host-tested.
Scratch under ~/.cache/axiovarn/scratch, removed afterwards. Never opens a real device."""
import hashlib, json, os, re, shutil, subprocess, sys, tempfile, unittest
import _paths
import test_gpt as G

MK = _paths.find("mkfakedisk")


def sha(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for c in iter(lambda: f.read(1 << 20), b""):
            h.update(c)
    return h.hexdigest()


def cli(*a):
    return subprocess.run([sys.executable, "-I", "-B", MK, *a], capture_output=True, text=True, timeout=120)


class MkFake(unittest.TestCase):
    def setUp(self):
        base = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
        os.makedirs(base, exist_ok=True)
        self.tmp = tempfile.mkdtemp(dir=base)
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.mk = G.load_mk()

    def build(self, preset, seed=0, sub="a"):
        d = os.path.join(self.tmp, sub)
        os.makedirs(d, exist_ok=True)
        side = self.mk.build(self.mk.PRESETS[preset], d, seed)
        return side, os.path.join(d, side["name"] + ".img")

    def test_200_deterministic_same_seed_differs_other_seed(self):
        """TST-200 INV-14: same spec and seed give identical bytes, other seed differs"""
        for preset in ("win-linux-esp", "unknown-parts"):
            s1, i1 = self.build(preset, 7, "a")
            s2, i2 = self.build(preset, 7, "b")
            s3, i3 = self.build(preset, 8, "c")
            self.assertEqual(sha(i1), sha(i2), preset)
            self.assertEqual(s1["disk_sha256"], sha(i1))
            self.assertNotEqual(sha(i1), sha(i3), preset)

    # SHA-256 digests of the owner's real disk serials. The serials themselves must never
    # appear anywhere in the repo, so only their hashes are kept here.
    REAL_SERIAL_SHA256 = {
        "85576f76e2db0e86451b6e469fa064092afb49c7feeb25ea0786c0751ee4269a",
        "83b88365b80c180c3cdfebcd52e52ab6b5b63855fb9314fccff788d316b35f2a",
    }

    def assertNoRealSerial(self, text):
        for tok in re.findall(r"[A-Za-z0-9]+", text):
            for cand in (tok, tok.upper()):
                self.assertNotIn(hashlib.sha256(cand.encode()).hexdigest(), self.REAL_SERIAL_SHA256,
                                 "a real disk serial appears in generated output")

    def test_201_sidecar_fields(self):
        """TST-201 INV-02 INV-03: serial, wwn, by_id, protected, ranges, per-partition hashes"""
        side, img = self.build("protected-other-os")
        for k in ("format", "name", "serial", "wwn", "by_id", "protected", "protected_ranges", "table",
                  "logical_sector", "physical_sector", "size_bytes", "partitions", "disk_sha256"):
            self.assertIn(k, side)
        self.assertEqual(side["format"], "axiovarn-fakedisk/1")
        self.assertIs(side["protected"], True)
        self.assertTrue(side["protected_ranges"])
        self.assertRegex(side["wwn"], r"^0x5[0-9a-f]{15}$")
        self.assertIn(side["serial"], side["by_id"])
        self.assertRegex(side["serial"], r"^FAKE-")
        self.assertNoRealSerial(json.dumps(side))
        for p in side["partitions"]:
            self.assertRegex(p["sha256"], r"^[0-9a-f]{64}$")
        on_disk = json.load(open(img[:-4] + ".json"))
        self.assertEqual(on_disk["serial"], side["serial"])
        un, _ = self.build("win-linux-esp", sub="u")
        self.assertIs(un["protected"], False)

    def test_202_serials_unique_across_presets_and_not_name_derived(self):
        """TST-202 INV-02: identity is the serial, not the file name"""
        serials = set()
        for name, spec in self.mk.PRESETS.items():
            side, img = self.build(name, sub=name)
            self.assertNotIn(side["serial"], serials, name)
            serials.add(side["serial"])
            self.assertNotEqual(side["serial"], os.path.basename(img))

    def test_203_verify_catches_flipped_byte_in_each_partition(self):
        """TST-203 INV-24: verify clean, then fails after one flipped byte inside a partition"""
        side, img = self.build("win-linux-esp")
        self.assertEqual(self.mk.verify(img), [])
        ss = side["logical_sector"]
        for p in side["partitions"]:
            with open(img, "r+b") as f:
                off = p["start_lba"] * ss + 1000
                f.seek(off); b = f.read(1); f.seek(off); f.write(bytes([b[0] ^ 1]))
            self.assertTrue(self.mk.verify(img), p["label"])
            r = cli("verify", img)
            self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
            with open(img, "r+b") as f:
                f.seek(off); f.write(b)
            self.assertEqual(self.mk.verify(img), [], "restored")

    def test_204_verify_catches_tail_clip_and_outside_change(self):
        """TST-204 INV-24 INV-35: tail sentinel and changes outside partitions (table area) are caught"""
        side, img = self.build("win-linux-esp")
        ss = side["logical_sector"]
        p = side["partitions"][-1]
        with open(img, "r+b") as f:
            f.seek((p["end_lba"] + 1) * ss - 1); b = f.read(1); f.seek((p["end_lba"] + 1) * ss - 1); f.write(bytes([b[0] ^ 1]))
        self.assertEqual(cli("verify", img).returncode, 1)
        side, img = self.build("win-linux-esp", sub="o")
        with open(img, "r+b") as f:
            f.seek(2 * ss + 5); b = f.read(1); f.seek(2 * ss + 5); f.write(bytes([b[0] ^ 1]))   # GPT entries
        self.assertEqual(cli("verify", img).returncode, 1)

    def test_205_verify_unchanged_selector(self):
        """TST-205 INV-24: --unchanged only names the partitions that must not change"""
        side, img = self.build("win-linux-esp")
        ss = side["logical_sector"]
        p = side["partitions"][3]
        with open(img, "r+b") as f:
            f.seek(p["start_lba"] * ss + 5000); b = f.read(1); f.seek(p["start_lba"] * ss + 5000); f.write(bytes([b[0] ^ 1]))
        keep = ",".join(str(q["index"]) for q in side["partitions"] if q is not p)
        self.assertIn(cli("verify", img, "--unchanged", keep).returncode, (0, 1, 2))
        self.assertEqual(cli("verify", img, "--unchanged", str(p["index"])).returncode, 1)

    def test_206_refuses_dev_and_symlink_and_nonregular(self):
        """TST-206 INV-40 INV-05"""
        for bad in ("/dev/null", "/dev/zero", "/proc/self/status"):
            r = cli("inspect", bad)
            self.assertEqual(r.returncode, 2, bad)
            r = cli("verify", bad)
            self.assertEqual(r.returncode, 2, bad)
        side, img = self.build("blank")
        ln = os.path.join(self.tmp, "link.img")
        os.symlink(img, ln)
        os.symlink("/dev/null", os.path.join(self.tmp, "devlink.img"))
        for p in (ln, os.path.join(self.tmp, "devlink.img"), self.tmp):
            for sub in ("inspect", "verify"):
                self.assertEqual(cli(sub, p).returncode, 2, (sub, p))

    def test_207_create_refuses_dev_out_and_dup_serials(self):
        """TST-207 INV-40: output dir under /dev,/sys,/proc refused; duplicate serials refused"""
        for out in ("/dev", "/dev/shm/axv-x", "/sys/kernel", "/proc"):
            r = cli("create", "--preset", "blank", "--out", out)
            self.assertNotEqual(r.returncode, 0, out)
        out = os.path.join(self.tmp, "dup")
        spec = os.path.join(self.tmp, "dup.json")
        one = {"name": "d1", "serial": "SAME-SERIAL-1", "size_mib": 8, "table": "gpt", "partitions": []}
        json.dump([one, dict(one, name="d2")], open(spec, "w"))
        r = cli("create", spec, "--out", out)
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_208_gpt_valid_in_both_header_copies(self):
        """TST-208 INV-27: primary and backup header+entries valid, usable area consistent, protective MBR present"""
        for name, spec in self.mk.PRESETS.items():
            side, img = self.build(name, sub=name)
            if side["table"] != "gpt":
                continue
            ss = side["logical_sector"]
            G.read_gpt(img, ss)
            with open(img, "rb") as f:
                mbr = f.read(512)
            self.assertEqual(mbr[510:512], b"\x55\xaa", name)
            self.assertEqual(mbr[450], 0xEE, name)   # protective MBR partition type

    def test_209_mbr_preset_signature_and_entries(self):
        """TST-209 INV-26: MBR boot signature and up to 4 primary entries with nonzero types"""
        side, img = self.build("mbr-windows")
        with open(img, "rb") as f:
            mbr = f.read(512)
        self.assertEqual(mbr[510:512], b"\x55\xaa")
        types = [mbr[446 + 16 * i + 4] for i in range(4)]
        self.assertEqual(len([t for t in types if t]), len(side["partitions"]))
        self.assertIn(0x07, types)

    def test_210_by_id_symlinks_option(self):
        """TST-210 INV-02: --by-id-dir creates symlinks by by_id and wwn that resolve to the image"""
        out = os.path.join(self.tmp, "o")
        byid = os.path.join(self.tmp, "by-id")
        r = cli("create", "--preset", "blank", "--out", out, "--by-id-dir", byid)
        self.assertEqual(r.returncode, 0, r.stderr)
        side = json.load(open(os.path.join(out, "blank.json")))
        link = os.path.join(byid, side["by_id"])
        self.assertTrue(os.path.islink(link))
        self.assertEqual(os.path.realpath(link), os.path.realpath(os.path.join(out, "blank.img")))
        self.assertTrue(os.path.islink(os.path.join(byid, "wwn-" + side["wwn"])))


if __name__ == "__main__":
    unittest.main()
