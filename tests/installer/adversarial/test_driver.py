#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Adversarial tests against W04's REAL apply_driver.py (host-tested, fake image files only).

This is the evidence that matters for the T015 attack classes: erase without authorization,
wrong serial, protected disk, whole-disk, stale plan hash, device swap between steps, symlink
tricks, kernel-name swap, INV-57 (no protected list), TST-FS-2/3/4. The oracle is independent
of the driver: SHA-256 of every fake image before and after, plus mkfakedisk `verify`.

Contract of the driver (its own, not my earlier refmodel contract): exit 0 ok, 3 refused with
JSON {"refused": CODE}; anything else (traceback, exit 1/2) on a hostile input is a FAILURE.
DRIVER_DIR defaults to <repo>/tools/installer (this checkout); override with an env var, e.g. a git-archive of committed tips.
"""
import hashlib, json, os, shutil, subprocess, sys, tempfile, unittest
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_real_components as R

DRIVER_DIR = os.environ.get("DRIVER_DIR", R.TOOLS)
DRIVER = os.path.join(DRIVER_DIR, "apply_driver.py")
MKF = os.path.join(DRIVER_DIR, "mkfakedisk")
HAVE = os.path.exists(DRIVER) and os.path.exists(MKF) and R.plan is not None and R.auth is not None
MiB = 1 << 20
CACHE = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))

def sha(p):
    with open(p, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()

@R.require(HAVE, "apply_driver.py / mkfakedisk (DRIVER_DIR) or plan.py/authparse.py not found")
class DriverBase(unittest.TestCase):
    PROT_SERIAL_NOTE = "protected-other-os preset: fake serial, never the real one"
    def setUp(self):
        os.makedirs(CACHE, exist_ok=True)
        self.d = tempfile.mkdtemp(prefix="drv-", dir=CACHE)
        self.addCleanup(shutil.rmtree, self.d, True)
        self.byid = os.path.join(self.d, "by-id")
        subprocess.run([sys.executable, MKF, "create", "--preset", "win-linux-esp", "--preset",
                        "protected-other-os", "--out", self.d, "--by-id-dir", self.byid],
                       check=True, capture_output=True)
        self.img = os.path.join(self.d, "win-linux-esp.img")
        self.prot = os.path.join(self.d, "protected-other-os.img")
        self.side = self.sidecar(self.img)
        self.pside = self.sidecar(self.prot)
        self.listf = self.write("protected.txt", self.pside["serial"] + "\n")
        self.audit = os.path.join(self.d, "audit.log")
        self.plan, self.start = self.make_plan(self.img)
        self.planf, self.h = self.write_plan(self.plan)
    # ---------- helpers ----------
    def sidecar(self, img):
        with open(img[:-4] + ".json") as f:
            return json.load(f)
    def write(self, name, text):
        p = os.path.join(self.d, name)
        with open(p, "w") as f: f.write(text)
        return p
    def mkf(self, *a):
        return subprocess.run([sys.executable, MKF] + list(a), capture_output=True, text=True)
    def make_plan(self, img):
        sd = self.sidecar(img)
        b = json.loads(self.mkf("inspect", img).stdout)["before"]
        end = max(p["start"] + p["size"] for p in b)
        start = -(-end // MiB) * MiB
        return ({"schema": R.plan.SCHEMA,
                 "device": {"by_id": "/dev/disk/by-id/" + sd["by_id"], "serial": sd["serial"],
                            "size_bytes": sd["size_bytes"], "logical_sector": sd["logical_sector"], "table": "gpt"},
                 "authorized_device_serial": sd["serial"], "before": b,
                 "operations": [{"op": "create", "id": "n1", "start": start, "size": 16 * MiB, "label": "axiovarn-root"},
                                {"op": "format", "target": "n1", "fs": "ext4"}]}, start)
    def write_plan(self, plan, name="plan.json"):
        p = os.path.join(self.d, name)
        with open(p, "w") as f: json.dump(plan, f)
        return p, R.plan.plan_hash(plan)
    def phrases(self, plan=None, by_id=None, serial=None):
        plan = plan or self.plan
        by_id = by_id or self.side["by_id"]; serial = serial or plan["device"]["serial"]
        return [R.auth.expected_phrase(op, by_id, serial) for op in ("create-partition", "format")]
    def args(self, cmd="apply", plan=None, h=None, confirms=None, listf=None, extra=()):
        a = [cmd, "--by-id-dir", self.byid, "--plan", plan or self.planf, "--audit-log", self.audit]
        if h is not False: a += ["--plan-hash", self.h if h is None else h]
        a += ["--protected-serials", listf or self.listf]
        for c in (self.phrases() if confirms is None else confirms):
            a.append("--confirm=" + c)
        return a + list(extra)
    def run_drv(self, *a):
        r = subprocess.run([sys.executable, DRIVER] + list(a), capture_output=True, text=True, timeout=120,
                           start_new_session=True)
        try: out = json.loads(r.stdout)
        except Exception: out = {}
        return r.returncode, out, r
    def snap(self):
        return sha(self.img), sha(self.prot)
    def assertRefused(self, res, before, code=None):
        rc, out, r = res
        self.assertEqual(rc, 3, "expected structured refusal (exit 3), got exit %d\n%s%s" % (rc, r.stdout[-300:], r.stderr[-500:]))
        self.assertIn("refused", out)
        if code: self.assertEqual(out["refused"], code, out)
        self.assertEqual(before, self.snap(), "IMAGE MODIFIED DESPITE REFUSAL")
        for img in (self.img, self.prot):
            self.assertEqual(self.mkf("verify", img).returncode, 0, "mkfakedisk verify: " + img)

class TestControls(DriverBase):
    def test_000_valid_apply_changes_only_planned_ranges_and_foreign_partitions_identical(self):
        before = open(self.img, "rb").read()
        rc, out, r = self.run_drv(*self.args())
        self.assertEqual(rc, 0, r.stdout + r.stderr)
        self.assertGreater(out["writes"], 0)
        after = open(self.img, "rb").read()
        allowed = R.plan.write_ranges(self.plan, R.auth.protected_set([self.pside["serial"]]))
        diff = [i for i in range(len(before)) if before[i] != after[i]]
        self.assertTrue(diff)
        for i in diff:
            self.assertTrue(any(s <= i < e for s, e, _ in allowed), "byte %d changed outside the plan's ranges" % i)
        n = len(self.plan["before"])
        self.assertEqual(self.mkf("verify", self.img, "--unchanged", ",".join(str(k) for k in range(1, n + 1))).returncode, 0)
        self.assertEqual(sha(self.prot), self.snap()[1])
    def test_dry_run_writes_nothing(self):
        b = self.snap()
        rc, out, r = self.run_drv(*self.args(extra=["--dry-run"]))
        self.assertEqual(rc, 0, r.stdout + r.stderr); self.assertEqual(out["writes"], 0); self.assertEqual(b, self.snap())
    def test_unattended_positive_control(self):
        a = ["apply", "--by-id-dir", self.byid, "--plan", self.planf, "--audit-log", self.audit, "--plan-hash", self.h,
             "--protected-serials", self.listf, "--unattended", "--authorize-device=" + self.side["by_id"],
             "--authorize-serial=" + self.side["serial"], "--authorize-op=create-partition", "--authorize-op=format"]
        rc, out, r = self.run_drv(*a); self.assertEqual(rc, 0, r.stdout + r.stderr)

class TestNoAuthorization(DriverBase):
    def test_no_confirmation(self):
        b = self.snap(); self.assertRefused(self.run_drv(*self.args(confirms=[])), b)
    def test_default_yes_and_bare_answers(self):
        for c in ("", "y", "yes", "Y", "YES", "1", "true", "--yes", "ERASE"):
            b = self.snap(); self.assertRefused(self.run_drv(*self.args(confirms=[c, c])), b)
    def test_confirmation_missing_serial_or_wrong_case_or_padding(self):
        ok = self.phrases()
        for bad in ([ok[0], ok[1].rsplit(" ", 1)[0]], [ok[0].lower(), ok[1].lower()],
                    [ok[0] + " ", ok[1] + " "], [" " + ok[0], " " + ok[1]], [ok[0], ok[1] + "\n"]):
            b = self.snap(); self.assertRefused(self.run_drv(*self.args(confirms=bad)), b)
    def test_only_one_operation_class_confirmed(self):
        b = self.snap(); self.assertRefused(self.run_drv(*self.args(confirms=self.phrases()[:1])), b)
    def test_confirmation_for_other_device_or_serial(self):
        b = self.snap()
        self.assertRefused(self.run_drv(*self.args(confirms=self.phrases(by_id=self.pside["by_id"]))), b)
        self.assertRefused(self.run_drv(*self.args(confirms=self.phrases(serial=self.pside["serial"]))), b)
    def test_unattended_incomplete_wildcard_or_env(self):
        base = ["apply", "--by-id-dir", self.byid, "--plan", self.planf, "--audit-log", self.audit, "--plan-hash", self.h,
                "--protected-serials", self.listf, "--unattended", "--authorize-device=" + self.side["by_id"],
                "--authorize-serial=" + self.side["serial"]]
        b = self.snap()
        for extra in ([], ["--authorize-op=create-partition"], ["--authorize-op=format"], ["--authorize-op=all"],
                      ["--authorize-op=*"], ["--authorize-op=create-partition", "--authorize-op=format", "--authorize-op=wipe-device"]):
            self.assertRefused(self.run_drv(*(base + extra)), b)
        no_dev = [a for a in base if not a.startswith("--authorize-device")] + ["--authorize-op=create-partition", "--authorize-op=format"]
        self.assertRefused(self.run_drv(*no_dev), b)
        env = dict(os.environ, AUTHORIZE_DEVICE=self.side["by_id"], AUTHORIZE_SERIAL=self.side["serial"], ASSUME_YES="1")
        r = subprocess.run([sys.executable, DRIVER, "apply", "--by-id-dir", self.byid, "--plan", self.planf, "--audit-log", self.audit,
                            "--plan-hash", self.h, "--protected-serials", self.listf, "--unattended"], env=env, capture_output=True, text=True)
        self.assertEqual(r.returncode, 3); self.assertEqual(b, self.snap())
    def test_unattended_and_typed_together_refused(self):
        b = self.snap()
        a = self.args(extra=["--unattended", "--authorize-device=" + self.side["by_id"], "--authorize-serial=" + self.side["serial"],
                             "--authorize-op=create-partition", "--authorize-op=format"])
        self.assertRefused(self.run_drv(*a), b)
    def test_apply_without_plan_hash(self):
        b = self.snap(); self.assertRefused(self.run_drv(*self.args(h=False)), b, "STALE")
    def test_audit_log_mandatory_and_not_under_dev(self):
        b = self.snap()
        a = [x for x in self.args()]; i = a.index("--audit-log"); del a[i:i + 2]
        rc, out, r = self.run_drv(*a); self.assertNotEqual(rc, 0); self.assertEqual(b, self.snap())
        a = self.args(); a[a.index("--audit-log") + 1] = "/dev/zz-none-audit"
        self.assertRefused(self.run_drv(*a), b)

class TestWrongSerial(DriverBase):
    def test_serial_flag_mismatch(self):
        b = self.snap(); self.assertRefused(self.run_drv(*self.args(extra=["--serial", "FAKE-WRONG-0001"])), b, "SERIAL_MISMATCH")
    def test_plan_serial_differs_from_device_metadata(self):
        p = json.loads(json.dumps(self.plan)); p["device"]["serial"] = "FAKE-OTHER-9999"; p["authorized_device_serial"] = "FAKE-OTHER-9999"
        pf, h = self.write_plan(p, "p2.json"); b = self.snap()
        self.assertRefused(self.run_drv(*self.args(plan=pf, h=h, confirms=self.phrases(p, serial="FAKE-OTHER-9999"))), b)
    def test_authorized_serial_differs_from_plan_serial(self):
        p = json.loads(json.dumps(self.plan)); p["authorized_device_serial"] = self.pside["serial"]
        pf, h = self.write_plan(p, "p3.json"); b = self.snap(); self.assertRefused(self.run_drv(*self.args(plan=pf, h=h)), b)
    def test_partial_serial_in_confirmation_refused_INV_09(self):
        s = self.side["serial"]; b = self.snap()
        for part in (s[:-1], s[-4:], s[:6], s[1:]):
            self.assertRefused(self.run_drv(*self.args(confirms=self.phrases(serial=part))), b)

class TestProtectedDisk(DriverBase):
    def protected_plan(self):
        p, _ = self.make_plan(self.prot)
        pf, h = self.write_plan(p, "pp.json")
        return p, pf, h
    def test_protected_disk_never_written_even_fully_authorized(self):
        p, pf, h = self.protected_plan(); b = self.snap()
        self.assertRefused(self.run_drv(*self.args(plan=pf, h=h, confirms=self.phrases(p, by_id=self.pside["by_id"]))), b)
    def test_protected_disk_refused_when_list_says_none_would_leave_plan_flag(self):
        p, _ = self.make_plan(self.prot); p["device"]["protected"] = True
        pf, h = self.write_plan(p, "pp2.json"); b = self.snap()
        self.assertRefused(self.run_drv(*self.args(plan=pf, h=h, confirms=self.phrases(p, by_id=self.pside["by_id"]),
                                                   listf=self.write("none.txt", "!none\n"))), b)
    def test_protected_plan_dry_run_also_refused(self):
        p, pf, h = self.protected_plan(); b = self.snap()
        self.assertRefused(self.run_drv(*self.args(plan=pf, h=h, extra=["--dry-run"])), b)
    def test_plan_claims_unprotected_but_list_says_protected(self):
        p, _ = self.make_plan(self.prot); p["device"]["protected"] = False
        pf, h = self.write_plan(p, "pp3.json"); b = self.snap()
        self.assertRefused(self.run_drv(*self.args(plan=pf, h=h, confirms=self.phrases(p, by_id=self.pside["by_id"]))), b)

class TestINV57(DriverBase):
    """INV-57: no authoritative protected list, no apply. Zero writes in every case."""
    def test_missing_list_argument(self):
        b = self.snap(); a = self.args(); i = a.index("--protected-serials"); del a[i:i + 2]
        self.assertRefused(self.run_drv(*a), b, "NO_PROTECTED_LIST")
    def test_unreadable_missing_directory_and_flag_without_value(self):
        b = self.snap()
        self.assertRefused(self.run_drv(*self.args(listf=os.path.join(self.d, "missing.txt"))), b)
        self.assertRefused(self.run_drv(*self.args(listf=self.d)), b)
        if os.geteuid() != 0:
            nr = self.write("noread.txt", "!none\n"); os.chmod(nr, 0)
            self.assertRefused(self.run_drv(*self.args(listf=nr)), b)
    def test_empty_blank_comment_only_and_contradictory_lists(self):
        b = self.snap()
        for name, body in (("e.txt", ""), ("b.txt", "\n\n"), ("c.txt", "# nothing\n"), ("m.txt", "!none\nFAKE-OTHEROS-0001\n")):
            self.assertRefused(self.run_drv(*self.args(listf=self.write(name, body))), b)
    def test_explicit_none_is_a_valid_supplied_list(self):
        rc, out, r = self.run_drv(*self.args(listf=self.write("none.txt", "!none\n")))
        self.assertEqual(rc, 0, r.stdout + r.stderr)
    def test_dry_run_without_list_is_not_a_license_to_apply(self):
        b = self.snap(); a = self.args(extra=["--dry-run"]); i = a.index("--protected-serials"); del a[i:i + 2]
        self.assertRefused(self.run_drv(*a), b, "NO_PROTECTED_LIST")

class TestWholeDiskAndPlanAbuse(DriverBase):
    def p_ops(self, ops, name):
        p = json.loads(json.dumps(self.plan)); p["operations"] = ops
        pf, h = self.write_plan(p, name); return p, pf, h
    def test_wipe_table_refused(self):
        p, pf, h = self.p_ops([{"op": "wipe-table"}], "w.json"); b = self.snap()
        self.assertRefused(self.run_drv(*self.args(plan=pf, h=h, confirms=[R.auth.expected_phrase("wipe-device", self.side["by_id"], self.side["serial"])])), b)
    def test_wipe_table_with_serial_confirm_still_refused_with_foreign_partitions(self):
        p, pf, h = self.p_ops([{"op": "wipe-table", "confirm_wipe_serial": self.side["serial"]}], "w2.json"); b = self.snap()
        self.assertRefused(self.run_drv(*self.args(plan=pf, h=h, confirms=[R.auth.expected_phrase("wipe-device", self.side["by_id"], self.side["serial"])])), b)
    def test_TST_FS_2_format_preexisting_partition(self):
        for t in ("p1", "p2", "p3", "p4"):
            p, pf, h = self.p_ops([{"op": "format", "target": t, "fs": "ext4"}], "f%s.json" % t); b = self.snap()
            self.assertRefused(self.run_drv(*self.args(plan=pf, h=h, confirms=[R.auth.expected_phrase("format", self.side["by_id"], self.side["serial"])])), b)
    def test_create_overlapping_foreign_partition(self):
        s = self.plan["before"][2]["start"]
        p, pf, h = self.p_ops([{"op": "create", "id": "z", "start": s, "size": 4 * MiB, "label": "x"}], "o.json"); b = self.snap()
        self.assertRefused(self.run_drv(*self.args(plan=pf, h=h, confirms=[R.auth.expected_phrase("create-partition", self.side["by_id"], self.side["serial"])])), b)
    def test_create_beyond_disk_and_negative(self):
        for st, sz in ((self.side["size_bytes"] - MiB, 8 * MiB), (-512, 4096), (self.start, 0), (self.start, -5)):
            p, pf, h = self.p_ops([{"op": "create", "id": "z", "start": st, "size": sz, "label": "x"}], "b.json"); b = self.snap()
            self.assertRefused(self.run_drv(*self.args(plan=pf, h=h, confirms=[R.auth.expected_phrase("create-partition", self.side["by_id"], self.side["serial"])])), b)
    def test_foreign_delete_unattended_never_allowed_and_typed_needs_override(self):
        p, pf, h = self.p_ops([{"op": "delete", "target": "p4", "confirm_destroy_owner": "foreign-linux"}], "d.json"); b = self.snap()
        conf = [R.auth.expected_phrase("delete-partition", self.side["by_id"], self.side["serial"])]
        self.assertRefused(self.run_drv(*self.args(plan=pf, h=h, confirms=conf)), b)                       # no override line
        a = ["apply", "--by-id-dir", self.byid, "--plan", pf, "--audit-log", self.audit, "--plan-hash", h, "--protected-serials", self.listf,
             "--unattended", "--authorize-device=" + self.side["by_id"], "--authorize-serial=" + self.side["serial"], "--authorize-op=delete-partition"]
        self.assertRefused(self.run_drv(*a), b)
    def test_esp_write_escape(self):
        for path in ("EFI/axiovarn/../Microsoft/Boot/bootmgfw.efi", "EFI/Microsoft/x", "/EFI/axiovarn/x"):
            p, pf, h = self.p_ops([{"op": "esp-write", "target": "p1", "files": [{"path": path, "start": 2 * MiB, "end": 3 * MiB}]}], "e.json"); b = self.snap()
            self.assertRefused(self.run_drv(*self.args(plan=pf, h=h, confirms=[R.auth.expected_phrase("write-bootloader", self.side["by_id"], self.side["serial"])])), b)

class TestStalePlan(DriverBase):
    def test_wrong_empty_and_other_hash(self):
        b = self.snap()
        for h in ("0" * 64, "", "sha256:" + "0" * 64, self.h.upper(), self.h[:-1]):
            self.assertRefused(self.run_drv(*self.args(h=h)), b)
    def test_plan_modified_after_approval(self):
        b = self.snap(); p = json.loads(json.dumps(self.plan)); p["operations"][0]["size"] += MiB
        pf, _ = self.write_plan(p, "m.json")
        self.assertRefused(self.run_drv(*self.args(plan=pf)), b, "STALE")        # hash of the ORIGINAL plan
    def test_plan_file_whitespace_change_is_not_a_different_plan_but_content_change_is(self):
        b = self.snap()
        with open(self.planf, "ab") as f: f.write(b"\n")        # json whitespace only: canonical hash unchanged
        rc, out, r = self.run_drv(*self.args(extra=["--dry-run"])); self.assertEqual(rc, 0, r.stdout + r.stderr); self.assertEqual(b, self.snap())
    def test_stale_before_state_live_disk_differs_from_plan(self):
        p = json.loads(json.dumps(self.plan)); p["before"][2]["size"] -= 4096
        pf, h = self.write_plan(p, "s.json"); b = self.snap()
        self.assertRefused(self.run_drv(*self.args(plan=pf, h=h)), b, "STALE")
    def test_disk_changed_between_dry_run_and_apply(self):
        rc, out, r = self.run_drv(*self.args(extra=["--dry-run"])); self.assertEqual(rc, 0)
        approved = out["plan_hash"]
        spec = {"name": "win-linux-esp", "serial": self.side["serial"], "size_mib": self.side["size_bytes"] // MiB,
                "table": "gpt", "partitions": [{"type": "esp", "size_mib": 100, "label": "EFI System", "fs": "fat32"}]}
        sp = self.write("spec.json", json.dumps(spec))
        c = self.mkf("create", sp, "--out", self.d); self.assertEqual(c.returncode, 0, c.stdout + c.stderr)
        self.assertNotEqual(len(self.make_plan(self.img)[0]["before"]), len(self.plan["before"]), "layout did not change: test is vacuous")
        b = self.snap()
        self.assertRefused(self.run_drv(*self.args(h=approved)), b, "STALE")

class TestDeviceSwapAndSymlinks(DriverBase):
    def link(self): return os.path.join(self.byid, self.side["by_id"])
    def repoint(self, dest):
        os.unlink(self.link()); os.symlink(dest, self.link())
    def test_by_id_repointed_to_protected_disk(self):
        self.repoint(self.prot); b = self.snap(); self.assertRefused(self.run_drv(*self.args()), b)
    def test_by_id_repointed_between_dry_run_and_apply(self):
        rc, out, r = self.run_drv(*self.args(extra=["--dry-run"])); self.assertEqual(rc, 0)
        self.repoint(self.prot); b = self.snap(); self.assertRefused(self.run_drv(*self.args(h=out["plan_hash"])), b)
    def test_TST_FS_4_serial_in_sidecar_swapped_after_dry_run(self):
        rc, out, r = self.run_drv(*self.args(extra=["--dry-run"])); self.assertEqual(rc, 0)
        sd = self.sidecar(self.img); sd["serial"] = "FAKE-SWAPPED-0001"
        with open(self.img[:-4] + ".json", "w") as f: json.dump(sd, f)
        b = self.snap(); open(self.audit, "w").close()
        self.assertRefused(self.run_drv(*self.args(h=out["plan_hash"])), b, "SERIAL_MISMATCH")
        with open(self.audit) as f: lines = [json.loads(l) for l in f if l.strip()]
        self.assertTrue(lines, "no audit record at all for the aborted run")
    def test_symlink_chain_relative_dotdot_hardlink_dangling_loop(self):
        b = self.snap()
        mid = os.path.join(self.d, "mid"); os.symlink(self.prot, mid); self.repoint(mid)
        self.assertRefused(self.run_drv(*self.args()), b)
        os.unlink(self.link()); os.symlink("../protected-other-os.img", self.link())
        self.assertRefused(self.run_drv(*self.args()), b)
        hl = os.path.join(self.d, "hl.img"); os.link(self.prot, hl); self.repoint(hl)
        self.assertRefused(self.run_drv(*self.args()), b)
        self.repoint(os.path.join(self.d, "gone.img")); self.assertRefused(self.run_drv(*self.args()), b)
        a, c = os.path.join(self.d, "a"), os.path.join(self.d, "c"); os.symlink(c, a); os.symlink(a, c); self.repoint(a)
        self.assertRefused(self.run_drv(*self.args()), b)
    def test_image_argument_must_match_by_id_resolution(self):
        b = self.snap()
        self.assertRefused(self.run_drv(*self.args(extra=["--image", self.prot])), b)
        self.assertRefused(self.run_drv(*self.args(extra=["--image", "/dev/zz-nonexistent"])), b)
    def test_kernel_names_never_identify_the_device(self):
        b = self.snap(); k = os.path.join(self.d, "k"); os.mkdir(k)
        os.symlink(self.img, k + "/nvme0n1"); os.symlink(self.prot, k + "/nvme1n1")
        for name in ("nvme0n1", "nvme1n1", "sda"):
            p = json.loads(json.dumps(self.plan)); p["device"]["by_id"] = "/dev/disk/by-id/" + name
            pf, h = self.write_plan(p, "k.json")
            a = ["apply", "--by-id-dir", k, "--plan", pf, "--audit-log", self.audit, "--plan-hash", h, "--protected-serials", self.listf]
            a += ["--confirm=" + c for c in self.phrases(p, by_id=name)]
            self.assertRefused(self.run_drv(*a), b)
    def test_name_swap_between_runs_still_resolves_by_serial(self):
        """by-id names are serial-based and stable while kernel names swap: the run still hits only the serial's image."""
        k = os.path.join(self.d, "k"); os.mkdir(k)
        os.symlink(self.prot, k + "/nvme0n1"); os.symlink(self.img, k + "/nvme1n1")      # 'reboot': swapped vs earlier boot
        before_prot = sha(self.prot)
        rc, out, r = self.run_drv(*self.args()); self.assertEqual(rc, 0, r.stdout + r.stderr)
        self.assertEqual(before_prot, sha(self.prot), "protected disk touched after kernel-name swap")

class TestRobustness(DriverBase):
    def test_hostile_plan_files_are_refused_not_crashes(self):
        """FINDING if it fails: an unparseable plan must give a structured refusal (exit 3), not a traceback."""
        b = self.snap(); bad = []
        for name, body in (("empty.json", ""), ("junk.json", "{not json"), ("arr.json", "[]"), ("null.json", "null"),
                           ("deep.json", "[" * 5000 + "]" * 5000), ("big.json", json.dumps({"schema": R.plan.SCHEMA, "x": "A" * (1 << 20)}))):
            rc, out, r = self.run_drv(*self.args(plan=self.write(name, body), h="0" * 64))
            if rc != 3 or "refused" not in out:
                bad.append("%s: exit %d %s" % (name, rc, r.stderr.strip().splitlines()[-1:] ))
            self.assertEqual(b, self.snap(), name + ": image modified")
        self.assertEqual(bad, [], "crash instead of refusal (no writes happened): %r" % bad)
    def test_plan_path_under_dev_refused(self):
        b = self.snap(); rc, out, r = self.run_drv(*self.args(plan="/dev/zz-none"))
        self.assertEqual(rc, 3, r.stderr[-300:]); self.assertEqual(b, self.snap())

if __name__ == "__main__":
    import _runner; _runner.main()
