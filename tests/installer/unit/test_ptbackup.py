# SPDX-License-Identifier: MIT
"""Host-only tests for tools/installer/ptbackup.py: synthetic GPT images in a scratch dir.
Restore needs W08's wguard.c and W04's authparse.py: in-repo first (tools/installer), then
WGUARD_SRC / AUTHPARSE_SRC. If they are missing the tests are SKIPPED and the runner exits 1
unless --allow-skip is given (skips are not passes)."""
import importlib.util, json, hashlib, os, shutil, struct, subprocess, sys, tempfile, unittest, zlib
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import _paths  # FIRST: makes this process non-dumpable before libwguard.so is ever loaded (see _paths.nodump)
TOOLDIR = os.path.join(HERE, "..", "..", "..", "tools", "installer")
TOOL = os.path.join(TOOLDIR, "ptbackup.py")
SCRATCH = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
S = 512
BYID, SER, PH = "fake-disk-SER1", "SER1", "a" * 64

def _has(name, sub, env):
    return any(d and os.path.isfile(os.path.join(d, sub, name) if sub else os.path.join(d, name))
               for d in (os.path.join(TOOLDIR, ""), os.environ.get(env, "")) if False) or \
        os.path.isfile(os.path.join(TOOLDIR, sub, name)) or \
        os.path.isfile(os.path.join(os.environ.get(env, "/nonexistent"), name))
DEPS = _has("wguard.c", "wguard", "WGUARD_SRC") and _has("authparse.py", "", "AUTHPARSE_SRC")
needs = unittest.skipUnless(DEPS, "wguard.c/authparse.py not found (set WGUARD_SRC/AUTHPARSE_SRC)")

def load_tool():
    spec = importlib.util.spec_from_file_location("ptbackup", TOOL)
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m); return m

def make_img(path, sectors=2048):
    img = bytearray(sectors * S)
    img[510:512] = b"\x55\xaa"
    arr = bytearray(128 * 128); arr[0:16] = b"\x01" * 16; arr[32:40] = struct.pack("<Q", 34)
    def hdr(cur, bak, arr_lba):
        h = bytearray(92); h[0:8] = b"EFI PART"; h[8:12] = struct.pack("<I", 0x10000)
        h[12:16] = struct.pack("<I", 92); h[24:40] = struct.pack("<QQ", cur, bak)
        h[72:80] = struct.pack("<Q", arr_lba); h[80:88] = struct.pack("<II", 128, 128)
        h[88:92] = struct.pack("<I", zlib.crc32(arr))
        h[16:20] = struct.pack("<I", zlib.crc32(bytes(h)))
        return bytes(h)
    last = sectors - 1
    img[S:S + 92] = hdr(1, last, 2)
    img[2 * S:2 * S + len(arr)] = arr
    img[(last - 32) * S:(last - 32) * S + len(arr)] = arr
    img[last * S:last * S + 92] = hdr(last, 1, last - 32)
    img[100 * S:100 * S + 4] = b"FORN"
    with open(path, "wb") as f: f.write(img)

def rd(p):
    with open(p, "rb") as f: return f.read()

def cli(*a):
    return subprocess.run([sys.executable, "-I", TOOL, *a], capture_output=True, text=True)

class T(unittest.TestCase):
    def setUp(self):
        os.makedirs(SCRATCH, exist_ok=True)
        self.d = tempfile.mkdtemp(dir=SCRATCH); self.addCleanup(shutil.rmtree, self.d, True)
        self.img = os.path.join(self.d, "d.img"); make_img(self.img); self.orig = rd(self.img)
        self.b = os.path.join(self.d, "bk")
        self.pf = os.path.join(self.d, "prot.txt")
        with open(self.pf, "w") as f: f.write("SERX\n")
        self.audit = os.path.join(self.d, "audit.jsonl")
        self.pt = load_tool()
        if DEPS:
            self.ap = self.pt.load_authparse()
            self.now = [1000.0]
            self.reg = self.ap.TokenRegistry(clock=lambda: self.now[0])
    def backup(self): self.assertEqual(cli("backup", self.img, self.b, SER).returncode, 0)
    def damage(self):
        d = bytearray(rd(self.img)); d[S:S + 92] = b"\0" * 92; d[2 * S:2 * S + 64] = b"\xff" * 64
        d[100 * S:100 * S + 4] = b"NEW!"
        with open(self.img, "wb") as f: f.write(d)
        return bytes(d)
    def damage_all(self):
        d = bytearray(rd(self.img)); man = json.load(open(os.path.join(self.b, "manifest.json")))
        for r in man["regions"]: d[r["off"]:r["off"] + r["len"]] = b"\xdd" * r["len"]
        d[100 * S:100 * S + 4] = b"NEW!"
        with open(self.img, "wb") as f: f.write(d)
        return bytes(d)
    def tok(self, **kw):
        a = dict(op="restore-table", dev_id=BYID, serial=SER, plan_hash=PH, md=self.pt.manifest_digest(self.b)); a.update(kw)
        return self.reg.issue(a["op"], a["dev_id"], a["serial"], a["plan_hash"], protected_serials=("SERX",),
                              manifest_digest=a["md"] if a["op"] == "restore-table" else None)
    def rs(self, token=None, serial=SER, plan=PH, serial_fn=None, token_given=True, journal=None):
        return self.pt.restore(self.img, self.b, BYID, serial, self.pf, self.audit, self.d,
                               self.reg, token if token_given else "", plan, serial_fn or (lambda: SER),
                               journal_path=journal or os.path.join(self.d, "journal.jsonl"))
    def refused(self, before, **kw):
        with self.assertRaises(SystemExit): self.rs(**kw)
        self.assertEqual(rd(self.img), before)

    @needs
    def test_roundtrip_restores_table_only(self):
        self.backup(); self.damage(); self.rs(self.tok())
        out = rd(self.img)
        self.assertEqual(out[:100 * S], self.orig[:100 * S])
        self.assertEqual(out[100 * S:100 * S + 4], b"NEW!")  # no foreign range written
        self.assertIn('"allow"', open(self.audit).read())
    @needs
    def test_wrong_serial_refused(self):
        self.backup(); before = self.damage(); self.refused(before, token=self.tok(), serial="OTHER")
    @needs
    def test_corrupt_backup_refused(self):
        self.backup(); p = os.path.join(self.b, "primary_array.bin")
        d = bytearray(rd(p)); d[0] ^= 1
        with open(p, "wb") as f: f.write(d)
        before = self.damage(); self.refused(before, token=self.tok())
    @needs
    def test_manifest_naming_foreign_range_refused(self):
        self.backup(); mp = os.path.join(self.b, "manifest.json"); m = json.load(open(mp))
        m["regions"][0]["off"] = 100 * S
        json.dump(m, open(mp, "w")); before = self.damage()
        with self.assertRaises(SystemExit) as c: self.rs(self.tok())
        self.assertIn("outside GPT", str(c.exception)); self.assertEqual(rd(self.img), before)
    @needs
    def test_protected_device_refused(self):
        self.backup(); before = self.damage()
        with open(self.pf, "w") as f: f.write(SER + "\n")
        self.refused(before, token=self.tok())
    @needs
    def test_empty_protected_list_refused(self):
        self.backup(); before = self.damage()
        with open(self.pf, "w") as f: f.write("")
        self.refused(before, token=self.tok())
    @needs
    def test_no_token_or_bad_token_refused(self):
        self.backup(); before = self.damage()
        self.refused(before, token_given=False)
        self.refused(before, token="0" * 32)
    @needs
    def test_token_wrong_plan_hash_or_op_refused(self):
        self.backup(); before = self.damage()
        self.refused(before, token=self.tok(plan_hash="b" * 64))
        self.refused(before, token=self.tok(op="format"))
        self.refused(before, token=self.tok(op="create-table"))   # a fresh-table token cannot restore
        self.refused(before, token=self.tok(md="d" * 64))          # token for another backup manifest
    @needs
    def test_expired_token_refused(self):
        self.backup(); before = self.damage(); t = self.tok(); self.now[0] += 601
        self.refused(before, token=t)
    @needs
    def test_token_single_use(self):
        self.backup(); self.damage(); t = self.tok(); self.rs(t)
        before = self.damage(); self.refused(before, token=t)
    @needs
    def test_serial_changed_at_write_time_denies_write(self):
        self.backup(); before = self.damage(); calls = []
        def sfn():
            calls.append(1); return SER if len(calls) < 1 else "SWAPPED"  # changed before first write
        self.refused(before, token=self.tok(), serial_fn=sfn)
        self.assertGreaterEqual(len(calls), 1)
    @needs
    def test_file_swapped_at_write_time_denies_write(self):
        self.backup(); before = self.damage(); swapped = []
        def sfn():  # runs inside the pre-write hook: replace the path by another file first time
            if not swapped:
                swapped.append(1); alt = os.path.join(self.d, "alt.img"); shutil.copy(self.img, alt)
                os.rename(alt, self.img)
            return SER
        with self.assertRaises(SystemExit): self.rs(self.tok(), serial_fn=sfn)
        self.assertEqual(rd(self.img), before)  # replacement untouched too
    # ---- journal / torn restore (host-tested: crash at a write boundary and a torn region) ----
    def crash_after(self, k):
        """serial_fn raising on the (k+1)-th pre-write check = power cut between region writes."""
        n = [0]
        def fn():
            n[0] += 1
            if n[0] > k: raise RuntimeError("simulated power cut")
            return SER
        return fn
    def regions_ok(self):
        out = rd(self.img); man = json.load(open(os.path.join(self.b, "manifest.json")))
        return [out[r["off"]:r["off"] + r["len"]] == self.orig[r["off"]:r["off"] + r["len"]] for r in man["regions"]]
    @needs
    def test_crash_between_regions_then_resume_completes(self):
        self.backup(); self.damage_all()
        for k in (0, 1, 2, 3, 4):  # every write boundary
            self.damage_all()
            j = os.path.join(self.d, "j%d.jsonl" % k)
            with self.assertRaises(SystemExit): self.rs(self.tok(), serial_fn=self.crash_after(k), journal=j)
            mid = rd(self.img)
            self.assertEqual(sum(self.regions_ok()), k)                # crash really left exactly k regions restored
            self.assertEqual(mid[100 * S:100 * S + 4], b"NEW!")        # foreign bytes intact at every crash point
            self.rs(self.tok(), journal=j)                           # resume with fresh token, same plan
            self.assertTrue(all(self.regions_ok()), k)
            recs = [json.loads(l)["step"] for l in open(j)]
            self.assertEqual(recs[0], "START"); self.assertEqual(recs[-1], "COMMIT"); self.assertIn("RESUME", recs)
    @needs
    def test_torn_region_detected_and_rewritten_on_resume(self):
        self.backup(); self.damage_all(); j = os.path.join(self.d, "jt.jsonl")
        with self.assertRaises(SystemExit): self.rs(self.tok(), serial_fn=self.crash_after(2), journal=j)
        # tear the third region: only the first half of its bytes reached the disk
        man = json.load(open(os.path.join(self.b, "manifest.json"))); r = man["regions"][2]
        d = bytearray(rd(self.img)); d[r["off"] + 100:r["off"] + r["len"]] = b"\xee" * (r["len"] - 100)
        with open(self.img, "wb") as f: f.write(d)
        self.rs(self.tok(), journal=j)
        self.assertTrue(all(self.regions_ok()))  # resume verified by READ-BACK, not by trusting the journal
    @needs
    def test_resume_refused_for_other_plan_or_serial_or_backup(self):
        self.backup(); self.damage_all(); j = os.path.join(self.d, "jr.jsonl")
        with self.assertRaises(SystemExit): self.rs(self.tok(), serial_fn=self.crash_after(1), journal=j)
        before = rd(self.img)
        self.refused(before, token=self.tok(plan_hash="c" * 64), plan="c" * 64, journal=j)
        # tampered backup manifest changes its hash: journal no longer matches
        mp = os.path.join(self.b, "manifest.json"); m = json.load(open(mp)); m["x"] = 1; json.dump(m, open(mp, "w"))
        self.refused(before, token=self.tok(), journal=j)
    @needs
    def test_journal_tamper_refused_torn_last_line_ignored(self):
        self.backup(); self.damage_all(); j = os.path.join(self.d, "jj.jsonl")
        with self.assertRaises(SystemExit): self.rs(self.tok(), serial_fn=self.crash_after(2), journal=j)
        good = open(j).read()
        with open(j, "a") as f: f.write('{"step":"DONE","reg')  # torn final line
        self.rs(self.tok(), journal=j)                           # ignored, resume completes
        self.assertTrue(all(self.regions_ok()))
        for ln in open(j): json.loads(ln)                        # file is clean again (torn tail dropped)
        # tamper a middle record
        with open(j, "w") as f: f.write(good.replace("INTENT", "DONE", 1))
        before = self.damage_all(); self.refused(before, token=self.tok(), journal=j)
    @needs
    def test_journal_inside_image_path_refused(self):
        self.backup(); before = self.damage_all()
        with self.assertRaises(SystemExit): self.rs(self.tok(), journal=self.img)
        self.assertEqual(rd(self.img), before)
    def test_plan_op_shape_and_exact_zones(self):
        self.backup(); op = self.pt.plan_op(self.b, SER)
        self.assertEqual(op["op"], "restore-table"); self.assertEqual(op["backup"]["disk_id"], SER)
        self.assertEqual(op["backup"]["manifest_digest"], self.pt.manifest_digest(self.b))
        self.assertEqual([r["name"] for r in op["regions"]], ["pmbr", "primary_hdr", "primary_array", "backup_array", "backup_hdr"])
        size = os.path.getsize(self.img)
        for r in op["regions"]:
            self.assertTrue(self.pt._expected_layout_ok(r, size), r)
            self.assertEqual(set(r), {"name", "off", "len", "sha256"})
        self.assertFalse(self.pt._expected_layout_ok(dict(op["regions"][2], len=512), size))  # shrunk region refused
    def test_process_is_not_dumpable_before_guard_is_loaded(self):
        self.assertTrue(_paths.dumpable_is_zero())   # PR_GET_DUMPABLE == 0 in the process that ctypes-loads libwguard.so
    def test_missing_deps_refuse(self):
        # the tool run from a copy outside the repo, with no *_SRC env, must refuse to restore
        d2 = os.path.join(self.d, "iso"); os.makedirs(d2); t2 = os.path.join(d2, "ptbackup.py"); shutil.copy(TOOL, t2)
        spec = importlib.util.spec_from_file_location("pt2", t2); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
        old = {k: os.environ.pop(k, None) for k in ("WGUARD_SRC", "AUTHPARSE_SRC")}
        try:
            with self.assertRaises(SystemExit): m.load_authparse()
            with self.assertRaises(SystemExit): m.load_guard_lib(self.d)
        finally:
            for k, v in old.items():
                if v is not None: os.environ[k] = v
    def test_backup_refuses_non_regular(self):
        link = os.path.join(self.d, "ln"); os.symlink(self.img, link)
        self.assertNotEqual(cli("backup", link, self.b, SER).returncode, 0)
        self.assertNotEqual(cli("backup", "/dev/null", self.b, SER).returncode, 0)

if __name__ == "__main__":
    allow = "--allow-skip" in sys.argv
    if allow: sys.argv.remove("--allow-skip")
    res = unittest.main(exit=False, verbosity=1).result
    if res.skipped:
        print("\n*** SKIPPED %d REQUIRED TEST(S): %s" % (len(res.skipped), "; ".join(sorted({r for _, r in res.skipped}))), file=sys.stderr)
        if not allow:
            print("*** failing: skips are not passes (--allow-skip only for local exploration)", file=sys.stderr); sys.exit(1)
    sys.exit(0 if res.wasSuccessful() else 1)
