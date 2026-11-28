# SPDX-License-Identifier: MIT
"""apply_driver restore-table end to end (W05 plan op, W12 ptbackup). HOST-TESTED, fake image files only.
Oracle: sha256 of the image and byte comparison against the backup regions."""
import hashlib, importlib.util, json, os, shutil, subprocess, sys, tempfile, unittest

sys.dont_write_bytecode = True
TOOLS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools", "installer")
DRV, MKF = os.path.join(TOOLS, "apply_driver.py"), os.path.join(TOOLS, "mkfakedisk")


def load(name):
    spec = importlib.util.spec_from_file_location(name, os.path.join(TOOLS, name + ".py"))
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m); return m


auth, plan_mod, pt = load("authparse"), load("plan"), load("ptbackup")


_CACHE = tempfile.mkdtemp(prefix="gc-", dir=(os.makedirs(os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")), exist_ok=True)
                                              or os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))))
os.environ["APPLY_DRIVER_GUARD_CACHE"] = _CACHE
import atexit; atexit.register(shutil.rmtree, _CACHE, True)


def jl(p):
    with open(p) as f: return json.load(f)


def rd(p):
    with open(p, "rb") as f: return f.read()


def sha(p):
    return hashlib.sha256(rd(p)).hexdigest()


class R(unittest.TestCase):
    def setUp(self):
        base = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")); os.makedirs(base, exist_ok=True)
        self.d = tempfile.mkdtemp(prefix="drvr-", dir=base); self.addCleanup(shutil.rmtree, self.d, True)
        self.byid = os.path.join(self.d, "by-id")
        subprocess.run([sys.executable, "-I", MKF, "create", "--preset", "win-linux-esp", "--out", self.d,
                        "--by-id-dir", self.byid], check=True, capture_output=True)
        self.img = os.path.join(self.d, "win-linux-esp.img")
        self.side = jl(os.path.join(self.d, "win-linux-esp.json"))
        self.serial, self.bid = self.side["serial"], self.side["by_id"]
        self.bk = os.path.join(self.d, "bk"); pt.backup(self.img, self.bk, self.serial)
        self.man = jl(os.path.join(self.bk, "manifest.json"))
        self.md = pt.manifest_digest(self.bk)
        self.audit = os.path.join(self.d, "audit.log")
        self.journal = os.path.join(self.d, "journal.jsonl")
        self.none = os.path.join(self.d, "none.txt")
        with open(self.none, "w") as f: f.write("!none\n")
        # damage the primary GPT header so there is something to restore
        with open(self.img, "r+b") as f:
            r = [x for x in self.man["regions"] if x["name"].startswith("primary")][0]
            f.seek(r["off"]); f.write(b"\xEE" * 64)
        self.damaged = sha(self.img)
        self.plan_p, self.plan = self.mkplan()

    def mkplan(self, md=None, name="rplan.json"):
        b = json.loads(subprocess.run([sys.executable, "-I", MKF, "inspect", self.img], capture_output=True,
                                      text=True).stdout)["before"]
        p = {"schema": plan_mod.SCHEMA,
             "device": {"by_id": "/dev/disk/by-id/" + self.bid, "serial": self.serial, "size_bytes": self.side["size_bytes"],
                        "logical_sector": self.side["logical_sector"], "table": "gpt"},
             "authorized_device_serial": self.serial, "before": b,
             "operations": [{"op": "restore-table",
                             "backup": {"manifest_digest": md or self.md, "disk_id": self.serial, "dir_label": "bk"},
                             "regions": [{k: r[k] for k in ("name", "off", "len", "sha256")} for r in self.man["regions"]]}]}
        path = os.path.join(self.d, name)
        with open(path, "w") as f: json.dump(p, f)
        return path, p

    def run_drv(self, cmd="apply", *extra, planp=None, p=None, confirm="ok", prot="default", journal="default", bk="default"):
        p = p or self.plan
        a = [sys.executable, "-I", DRV, cmd, "--by-id-dir", self.byid, "--plan", planp or self.plan_p,
             "--audit-log", self.audit, "--plan-hash", plan_mod.plan_hash(p)]
        prot = self.none if prot == "default" else prot
        if prot: a += ["--protected-serials", prot]
        if confirm == "ok":
            a += ["--confirm", auth.expected_phrase("restore-table", self.bid, self.serial, self.md)]
        elif confirm:
            a += ["--confirm", confirm]
        if journal: a += ["--journal", self.journal if journal == "default" else journal]
        if bk: a += ["--backup-dir", self.bk if bk == "default" else bk]
        r = subprocess.run(a + list(extra), capture_output=True, text=True)
        try: out = json.loads(r.stdout)
        except ValueError: out = {"raw": r.stdout, "err": r.stderr}
        return r.returncode, out

    def refused(self, rc, out, code=None):
        self.assertEqual(rc, 3, out)
        if code: self.assertEqual(out.get("refused"), code, out)
        self.assertEqual(sha(self.img), self.damaged, "a refusal changed the image")

    def test_restore_rewrites_only_manifest_regions(self):
        before = rd(self.img)
        rc, out = self.run_drv()
        self.assertEqual(rc, 0, out)
        after = rd(self.img)
        spans = [(r["off"], r["off"] + r["len"]) for r in self.man["regions"]]
        for i in range(len(before)):
            if before[i] != after[i]:
                self.assertTrue(any(s <= i < e for s, e in spans), f"byte {i} changed outside the manifest regions")
        for r in self.man["regions"]:
            self.assertEqual(after[r["off"]:r["off"] + r["len"]], rd(os.path.join(self.bk, r["name"] + ".bin")))
        self.assertNotEqual(sha(self.img), self.damaged)
        ev = [json.loads(l).get("event") for l in open(self.audit)] if os.path.exists(self.audit) else []
        self.assertIn("restored", ev)
        self.assertTrue(os.path.exists(self.journal))

    def test_dry_run_writes_nothing(self):
        rc, out = self.run_drv("apply", "--dry-run", confirm=None, journal=None, bk=None)
        self.assertEqual(rc, 0, out); self.assertEqual(out["writes"], 0); self.assertEqual(sha(self.img), self.damaged)

    def test_confirmation_must_name_the_manifest_digest(self):
        for line in (auth.expected_phrase("restore-table", self.bid, self.serial, "e" * 64),
                     f"RESTORE-TABLE {self.bid} {self.serial}", f"CREATE-TABLE {self.bid} {self.serial}",
                     "y", "", f"RESTORE-TABLE {self.bid} {self.serial} {self.md} "):
            self.refused(*self.run_drv(confirm=line), "AUTH")
        self.refused(*self.run_drv(confirm=None), "AUTH")

    def test_protected_list_rules_apply_to_restore(self):
        for name, content in (("none", None), ("empty", ""), ("comment", "# x\n"), ("mixed", "!none\nS1\n")):
            path = None if content is None else os.path.join(self.d, name + ".txt")
            if path:
                with open(path, "w") as f: f.write(content)
            self.refused(*self.run_drv(prot=path), "NO_PROTECTED_LIST" if path is None else "PROTECTED_LIST_INVALID")
        self.refused(*self.run_drv(prot=os.path.join(self.d, "missing.txt")), "PROTECTED_LIST_INVALID")
        lst = os.path.join(self.d, "prot.txt")
        with open(lst, "w") as f: f.write(self.serial + "\n")
        self.refused(*self.run_drv(prot=lst), "DEVICE_PROTECTED")

    def test_manifest_digest_mismatch_and_tampered_backup(self):
        p2, pl2 = self.mkplan(md="f" * 64, name="bad.json")      # plan names another manifest
        self.refused(*self.run_drv(planp=p2, p=pl2, confirm=auth.expected_phrase(
            "restore-table", self.bid, self.serial, "f" * 64)), "RESTORE")
        r0 = self.man["regions"][0]                               # tamper a backup region
        bp = os.path.join(self.bk, r0["name"] + ".bin")
        b = bytearray(rd(bp)); b[-1] ^= 0xFF                      # flip a real byte so the change is certain
        with open(bp, "wb") as f: f.write(bytes(b))
        self.refused(*self.run_drv(), "RESTORE")

    def test_journal_must_be_outside_the_image(self):
        self.refused(*self.run_drv(journal=self.img), "RESTORE")
        self.refused(*self.run_drv(journal=None), "RESTORE")
        self.refused(*self.run_drv(bk=None), "RESTORE")

    def test_unattended_restore_needs_exact_digest(self):
        ok = ["--unattended", "--authorize-device", self.bid, "--authorize-serial", self.serial,
              "--authorize-op", "restore-table"]
        for bad in (ok, ok + ["--manifest-digest", "e" * 64], ok + ["--manifest-digest", self.md, "--authorize-op", "wipe-device"]):
            self.refused(*self.run_drv("apply", *bad, confirm=None), "AUTH")
        rc, out = self.run_drv("apply", *ok, "--manifest-digest", self.md, confirm=None)
        self.assertEqual(rc, 0, out)

    def test_restore_token_cannot_authorize_other_ops(self):
        r = auth.TokenRegistry()
        t = r.issue("restore-table", self.bid, self.serial, plan_mod.plan_hash(self.plan), manifest_digest=self.md,
                    protected_serials=auth.NO_PROTECTED)
        for op in ("create-table", "wipe-device"):
            with self.assertRaises(auth.AuthError):
                r.consume(t, op, self.bid, self.serial, plan_mod.plan_hash(self.plan))
            t = r.issue("restore-table", self.bid, self.serial, plan_mod.plan_hash(self.plan), manifest_digest=self.md,
                        protected_serials=auth.NO_PROTECTED)


if __name__ == "__main__":
    unittest.main()
