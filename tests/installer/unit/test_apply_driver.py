# SPDX-License-Identifier: MIT
"""End-to-end INV-57 tests for tools/installer/apply_driver.py. HOST-TESTED, fake image files only.

Oracle: sha256 of the whole image, and byte comparison outside the plan's write ranges.
Scratch: ~/.cache/axiovarn/scratch/, removed after each test.
"""
import hashlib, importlib.util, json, os, shutil, subprocess, sys, tempfile, unittest

TOOLS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools", "installer")
DRV = os.path.join(TOOLS, "apply_driver.py")
MKF = os.path.join(TOOLS, "mkfakedisk")
MiB = 1 << 20


_CACHE = tempfile.mkdtemp(prefix="gc-", dir=(os.makedirs(os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")), exist_ok=True)
                                              or os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))))
os.environ["APPLY_DRIVER_GUARD_CACHE"] = _CACHE
import atexit; atexit.register(shutil.rmtree, _CACHE, True)


def jl(path):
    with open(path) as f:
        return json.load(f)


def jd(obj, path):
    with open(path, "w") as f:
        json.dump(obj, f)


def sha(p):
    with open(p, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def load(name):
    spec = importlib.util.spec_from_file_location(name, os.path.join(TOOLS, name + ".py"))
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m); return m


auth, plan_mod = load("authparse"), load("plan")


class T(unittest.TestCase):
    def setUp(self):
        base = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")); os.makedirs(base, exist_ok=True)
        self.d = tempfile.mkdtemp(prefix="drvt-", dir=base)
        self.addCleanup(shutil.rmtree, self.d, True)
        self.byid = os.path.join(self.d, "by-id")
        subprocess.run([sys.executable, "-I", MKF, "create", "--preset", "win-linux-esp",
                        "--preset", "protected-other-os", "--out", self.d, "--by-id-dir", self.byid],
                       check=True, capture_output=True)
        self.img = os.path.join(self.d, "win-linux-esp.img")
        self.pimg = os.path.join(self.d, "protected-other-os.img")
        self.side = jl(os.path.join(self.d, "win-linux-esp.json"))
        self.serial, self.bid = self.side["serial"], self.side["by_id"]
        self.audit = os.path.join(self.d, "audit.log")
        self.none = self.listfile("!none\n")

    def listfile(self, text, name=None):
        p = os.path.join(self.d, name or f"list{len(os.listdir(self.d))}.txt")
        with open(p, "w") as f: f.write(text)
        return p

    def before(self, img):
        r = subprocess.run([sys.executable, "-I", MKF, "inspect", img], capture_output=True, text=True)
        return json.loads(r.stdout)["before"]

    def mkplan(self, img=None, side=None, extra_ops=(), name="plan.json"):
        img = img or self.img; side = side or self.side
        b = self.before(img)
        end = max(p["start"] + p["size"] for p in b)
        start = -(-end // MiB) * MiB
        p = {"schema": plan_mod.SCHEMA,
             "device": {"by_id": "/dev/disk/by-id/" + side["by_id"], "serial": side["serial"],
                        "size_bytes": side["size_bytes"], "logical_sector": side["logical_sector"], "table": "gpt"},
             "authorized_device_serial": side["serial"], "before": b,
             "operations": [{"op": "create", "id": "n1", "start": start, "size": 16 * MiB, "label": "axiovarn-root"},
                            {"op": "format", "target": "n1", "fs": "ext4"}] + list(extra_ops)}
        path = os.path.join(self.d, name)
        with open(path, "w") as f: json.dump(p, f)
        return path, p

    def drv(self, cmd, planp, *extra, plan_hash=True, prot="default", confirm=True, plan=None):
        p = plan if plan is not None else jl(planp)
        a = [sys.executable, "-I", DRV, cmd, "--by-id-dir", self.byid, "--plan", planp, "--audit-log", self.audit]
        if plan_hash: a += ["--plan-hash", plan_mod.plan_hash(p)]
        prot = self.none if prot == "default" else prot
        if prot: a += ["--protected-serials", prot]
        if confirm and cmd != "x":
            for op in sorted({"create": "create-partition", "format": "format"}[o["op"]] for o in p["operations"]):
                a += ["--confirm", auth.expected_phrase(op, self.bid, self.serial)]
        r = subprocess.run(a + list(extra), capture_output=True, text=True)
        try: out = json.loads(r.stdout)
        except ValueError: out = {"raw": r.stdout, "err": r.stderr}
        return r.returncode, out

    def alllines(self):
        try:
            with open(self.audit) as f:
                return [json.loads(l) for l in f]
        except OSError:
            return []

    # ---- positive control: the refusals below only mean something if this passes
    def test_apply_writes_only_planned_ranges(self):
        planp, p = self.mkplan()
        with open(self.img, "rb") as f: b0 = f.read()
        rc, out = self.drv("apply", planp)
        self.assertEqual(rc, 0, out)
        self.assertGreater(out["writes"], 0)
        with open(self.img, "rb") as f: b1 = f.read()
        allowed = [(s, e) for s, e, _ in plan_mod.write_ranges(p, plan_mod.NO_PROTECTED)]
        for off in range(0, len(b0), 512):
            if b0[off:off + 512] != b1[off:off + 512]:
                self.assertTrue(any(s <= off < e for s, e in allowed), f"write outside plan at {off}")
        for q in self.before(self.img):                         # foreign partitions byte identical
            self.assertEqual(b0[q["start"]:q["start"] + q["size"]], b1[q["start"]:q["start"] + q["size"]])
        ev = [l.get("event") or l.get("op") for l in self.alllines()]
        self.assertIn("applied", ev)
        self.assertTrue(any(l.get("op") == "seal" and l.get("result") == "allow" for l in self.alllines()
                            if "result" in l) or any("seal" in json.dumps(l) for l in self.alllines()))

    def test_dry_run_writes_nothing(self):
        planp, p = self.mkplan()
        h0 = sha(self.img)
        rc, out = self.drv("apply", planp, "--dry-run", confirm=False)
        self.assertEqual(rc, 0, out)
        self.assertEqual(out["writes"], 0)
        self.assertEqual(out["image_sha256_before"], out["image_sha256_after"])
        self.assertEqual(sha(self.img), h0)

    def refused(self, rc, out, code):
        self.assertEqual(rc, 3, out)
        self.assertEqual(out.get("refused"), code, out)

    # ---- INV-57 end to end
    def test_no_list_refuses_and_writes_nothing(self):
        planp, _ = self.mkplan(); h0 = sha(self.img)
        for cmd in ("apply", "authorize"):
            self.refused(*self.drv(cmd, planp, prot=None), "NO_PROTECTED_LIST")
        self.assertEqual(sha(self.img), h0)

    def test_unreadable_or_invalid_list_never_becomes_empty(self):
        planp, _ = self.mkplan(); h0 = sha(self.img)
        bad = {"missing": os.path.join(self.d, "nope.txt"), "zero-byte": self.listfile(""),
               "comment-only": self.listfile("# nothing\n\n"), "contradictory": self.listfile("!none\nSERIAL1\n"),
               "binary": self.listfile("\n")}
        with open(bad["binary"], "wb") as f: f.write(b"\xff\xfe\x00")
        bad["directory"] = self.d
        for name, path in bad.items():
            for cmd in ("apply", "authorize"):
                rc, out = self.drv(cmd, planp, prot=path)
                self.refused(rc, out, "PROTECTED_LIST_INVALID")
            self.assertEqual(sha(self.img), h0, name)
        # no seal/applied event ever reached the audit log
        self.assertFalse([l for l in self.alllines() if l.get("event") == "applied" or l.get("op") == "seal"])

    def test_protected_device_on_list_is_refused(self):
        h = sha(self.pimg)
        side = jl(os.path.join(self.d, "protected-other-os.json"))
        planp, p = self.mkplan(img=self.pimg, side=side, name="pplan.json")
        lst = self.listfile(side["serial"] + "\n")
        a = [sys.executable, "-I", DRV, "apply", "--by-id-dir", self.byid, "--plan", planp, "--audit-log", self.audit,
             "--plan-hash", plan_mod.plan_hash(p), "--protected-serials", lst]
        for op in ("create-partition", "format"):
            a += ["--confirm", auth.expected_phrase(op, side["by_id"], side["serial"])]
        r = subprocess.run(a, capture_output=True, text=True)
        self.assertEqual(r.returncode, 3, r.stdout)
        self.assertEqual(json.loads(r.stdout)["refused"], "DEVICE_PROTECTED")
        self.assertEqual(sha(self.pimg), h)

    def test_list_with_substring_does_not_protect(self):
        planp, _ = self.mkplan()
        rc, out = self.drv("apply", planp, prot=self.listfile(self.serial[:-3] + "\n"))
        self.assertEqual(rc, 0, out)   # exact equality only

    # ---- authorization
    def test_no_default_yes_and_wrong_confirmations(self):
        planp, p = self.mkplan(); h0 = sha(self.img)
        for conf in ([], ["y", "y"], ["", ""], [auth.expected_phrase("format", self.bid, "WRONG")] * 2,
                     [auth.expected_phrase("format", self.bid, self.serial)] * 2,
                     [auth.expected_phrase("create-partition", self.bid, self.serial)]):
            a = [sys.executable, "-I", DRV, "apply", "--by-id-dir", self.byid, "--plan", planp, "--audit-log", self.audit,
                 "--plan-hash", plan_mod.plan_hash(p), "--protected-serials", self.none]
            for c in conf: a += ["--confirm", c]
            r = subprocess.run(a, capture_output=True, text=True)
            self.assertEqual(r.returncode, 3, (conf, r.stdout))
            self.assertEqual(json.loads(r.stdout)["refused"], "AUTH")
        self.assertEqual(sha(self.img), h0)

    def test_stale_or_missing_plan_hash(self):
        planp, p = self.mkplan(); h0 = sha(self.img)
        rc, out = self.drv("apply", planp, plan_hash=False); self.refused(rc, out, "STALE")
        rc, out = self.drv("apply", planp, "--plan-hash", "sha256:" + "0" * 64, plan_hash=False)
        self.refused(rc, out, "STALE")
        p["operations"][0]["size"] = 32 * MiB                       # plan edited after approval
        q = os.path.join(self.d, "edited.json"); jd(p, q)
        a = [sys.executable, "-I", DRV, "apply", "--by-id-dir", self.byid, "--plan", q, "--audit-log", self.audit,
             "--plan-hash", plan_mod.plan_hash(jl(planp)), "--protected-serials", self.none]
        r = subprocess.run(a, capture_output=True, text=True)
        self.assertEqual(r.returncode, 3); self.assertEqual(sha(self.img), h0)

    def test_stale_disk_state(self):
        planp, p = self.mkplan(); h0 = sha(self.img)
        # change the live disk state under the plan: the sidecar partition layout is what inspect reads
        sc = os.path.join(self.d, "win-linux-esp.json")
        d = jl(sc); d["partitions"][0]["label"] = "CHANGED"; jd(d, sc)
        rc, out = self.drv("apply", planp)
        self.refused(rc, out, "STALE"); self.assertEqual(sha(self.img), h0)

    def test_unattended_exact_flags_ok_and_incomplete_refused(self):
        planp, p = self.mkplan(); h = plan_mod.plan_hash(p)
        ok = ["--unattended", "--authorize-device", self.bid, "--authorize-serial", self.serial,
              "--authorize-op", "create-partition", "--authorize-op", "format"]
        rc, out = self.drv("apply", planp, *ok, confirm=False)
        self.assertEqual(rc, 0, out)
        # the image is already applied; refusal cases must leave it exactly as it is now
        h0 = sha(self.img)
        for bad in (ok[:1] + ok[3:], ok[:3] + ok[5:], ok[:5] + ok[7:], ok[:5], ok + ["--authorize-op", "wipe-device"]):
            rc, out = self.drv("apply", planp, *bad, confirm=False, plan_hash=False)
            self.assertEqual(rc, 3, (bad, out))
        self.assertEqual(sha(self.img), h0)

    def test_unattended_cannot_override_foreign_partition(self):
        planp, p = self.mkplan(extra_ops=[{"op": "delete", "target": "p3", "confirm_destroy_owner": "foreign-windows"}])
        h0 = sha(self.img)
        ok = ["--unattended", "--authorize-device", self.bid, "--authorize-serial", self.serial,
              "--authorize-op", "create-partition", "--authorize-op", "format", "--authorize-op", "delete-partition"]
        rc, out = self.drv("apply", planp, *ok, confirm=False)
        self.refused(rc, out, "AUTH"); self.assertEqual(sha(self.img), h0)
        self.assertIn("foreign", out["detail"])

    def test_authorize_writes_nothing(self):
        planp, _ = self.mkplan(); h0 = sha(self.img)
        rc, out = self.drv("authorize", planp)
        self.assertEqual(rc, 0, out); self.assertNotIn("token", out)
        self.assertEqual(sha(self.img), h0)

    # ---- identity
    def test_kernel_name_and_wrong_image(self):
        planp, p = self.mkplan(); h0 = sha(self.img)
        rc, out = self.drv("apply", planp, "--image", self.pimg)
        self.refused(rc, out, "IDENTITY")
        p["device"]["by_id"] = "/dev/nvme0n1"
        q = os.path.join(self.d, "k.json"); jd(p, q)
        rc, out = self.drv("apply", q, plan=p)
        self.assertEqual(rc, 3); self.assertEqual(sha(self.img), h0)

    def test_sidecar_serial_mismatch(self):
        planp, p = self.mkplan(); h0 = sha(self.img)
        sc = os.path.join(self.d, "win-linux-esp.json")
        d = jl(sc); d["serial"] = "OTHER-DISK-9999"; jd(d, sc)
        rc, out = self.drv("apply", planp)
        self.refused(rc, out, "SERIAL_MISMATCH"); self.assertEqual(sha(self.img), h0)

    def test_hostile_plan_files_are_refused_not_tracebacks(self):
        h0 = sha(self.img)
        cases = {"empty": b"", "junk": b"{not json", "list": b"[]", "null": b"null", "number": b"5",
                 "deep": b"[" * 5000, "huge": b"A" * (1 << 20), "no-device": b"{}", "bad-utf8": b"\xff\xfe",
                 "wrong-types": b'{"device":5,"operations":3,"before":"x"}',
                 "device-list": b'{"device":[],"operations":[],"before":[]}'}
        for name, data in cases.items():
            q = os.path.join(self.d, f"h-{name}.json")
            with open(q, "wb") as f: f.write(data)
            a = [sys.executable, "-I", DRV, "apply", "--by-id-dir", self.byid, "--plan", q, "--audit-log", self.audit,
                 "--plan-hash", "sha256:" + "0" * 64, "--protected-serials", self.none]
            r = subprocess.run(a, capture_output=True, text=True)
            self.assertEqual(r.returncode, 3, (name, r.stdout, r.stderr))
            self.assertEqual(r.stderr, "", name)              # no traceback
            self.assertEqual(json.loads(r.stdout)["refused"], "PLAN", name)   # INTERNAL would mean an uncaught error
        self.assertEqual(sha(self.img), h0)
        # a plan path that does not exist is a refusal too
        a = [sys.executable, "-I", DRV, "apply", "--by-id-dir", self.byid, "--plan", os.path.join(self.d, "nope.json"),
             "--audit-log", self.audit, "--plan-hash", "sha256:" + "0" * 64, "--protected-serials", self.none]
        self.assertEqual(subprocess.run(a, capture_output=True, text=True).returncode, 3)

    def test_audit_log_mandatory(self):
        planp, p = self.mkplan(); h0 = sha(self.img)
        a = [sys.executable, "-I", DRV, "apply", "--by-id-dir", self.byid, "--plan", planp,
             "--plan-hash", plan_mod.plan_hash(p), "--protected-serials", self.none]
        self.assertEqual(subprocess.run(a, capture_output=True).returncode, 2)   # argparse: required
        self.assertEqual(sha(self.img), h0)


if __name__ == "__main__":
    unittest.main()
