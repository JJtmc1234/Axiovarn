# SPDX-License-Identifier: MIT
"""Host-only tests for tools/installer/plan.py. Pure data, no devices.
TST-120..TST-139. INV refs in each docstring."""
import copy, hashlib, json, os, subprocess, sys, tempfile, unittest
import _paths  # noqa: F401
import plan as P

def _rd(p):
    with open(p, 'rb') as fh:
        return fh.read()


GiB = 1 << 30
MiB = 1 << 20


def base():
    return {"schema": P.SCHEMA,
            "device": {"by_id": "/dev/disk/by-id/FAKE-TARGET-0001", "serial": "FAKE-TARGET-0001",
                       "size_bytes": 100 * GiB, "sector_size": 512, "table": "gpt"},
            "authorized_device_serial": "FAKE-TARGET-0001",
            "before": [{"id": "p1", "start": MiB, "size": 512 * MiB, "owner": "esp"},
                       {"id": "p2", "start": MiB + 512 * MiB, "size": 40 * GiB, "owner": "foreign-windows"},
                       {"id": "p3", "start": 41 * GiB, "size": 1 * GiB, "owner": "unknown"}],
            "operations": [{"op": "create", "id": "n1", "start": 50 * GiB, "size": 8 * GiB},
                           {"op": "format", "target": "n1", "fs": "ext4"}]}


class Hash(unittest.TestCase):
    def test_120_hash_stable_and_key_order_independent(self):
        """TST-120 INV-17"""
        p = base()
        shuffled = json.loads(json.dumps(p, sort_keys=False))
        shuffled["device"] = dict(reversed(list(shuffled["device"].items())))
        self.assertEqual(P.plan_hash(p), P.plan_hash(shuffled))
        self.assertRegex(P.plan_hash(p), r"^sha256:[0-9a-f]{64}$")

    def test_121_hash_known_vector(self):
        """TST-121 INV-17: independent recomputation of the documented algorithm"""
        p = base()
        body = json.dumps(p, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode()
        self.assertEqual(P.plan_hash(p), "sha256:" + hashlib.sha256(body).hexdigest())

    def test_122_any_single_change_changes_hash(self):
        """TST-122 INV-11 INV-17"""
        p = base()
        h = P.plan_hash(p)
        muts = [lambda q: q["operations"][0].__setitem__("size", 8 * GiB + 512),
                lambda q: q["before"][1].__setitem__("owner", "esp"),
                lambda q: q["device"].__setitem__("serial", "X"),
                lambda q: q["operations"].pop(),
                lambda q: q["operations"].reverse(),
                lambda q: q.__setitem__("authorized_device_serial", "Y")]
        for m in muts:
            q = copy.deepcopy(p)
            m(q)
            self.assertNotEqual(P.plan_hash(q), h)

    def test_123_approval_excluded(self):
        """TST-123"""
        p = base()
        q = copy.deepcopy(p)
        q["approval"] = {"token": "x"}
        self.assertEqual(P.plan_hash(p), P.plan_hash(q))

    def test_124_floats_rejected(self):
        """TST-124 INV-17"""
        for f in (1.0, float("nan"), float("inf")):
            q = base()
            q["device"]["size_bytes"] = f
            with self.assertRaises(P.PlanError):
                P.plan_hash(q)

    def test_125_nonstring_key_rejected(self):
        """TST-125"""
        q = base()
        q["x"] = {1: 2}
        with self.assertRaises(P.PlanError):
            P.canonical(q)


class Gate(unittest.TestCase):
    def test_130_check_apply_ok_and_hash_mismatch(self):
        """TST-130 INV-15 INV-11"""
        p = base()
        self.assertTrue(P.check_apply(p, P.plan_hash(p), p["before"], protected_serials=P.NO_PROTECTED))
        for bad in ("", "sha256:" + "0" * 64, P.plan_hash(p).upper(), None):
            with self.assertRaises(P.PlanError, msg=repr(bad)):
                P.check_apply(p, bad, p["before"], protected_serials=P.NO_PROTECTED)

    def test_130b_check_apply_fails_closed_without_protected_list(self):
        """TST-130 INV-57 INV-03: a missing protected list is an error, an empty list is allowed"""
        p = base()
        with self.assertRaises(P.PlanError):
            P.check_apply(p, P.plan_hash(p), p["before"])
        with self.assertRaises(P.PlanError):
            P.check_apply(p, P.plan_hash(p), p["before"], protected_serials=None)

    def test_130c_protected_serial_refused(self):
        """TST-130 INV-03 INV-57: plan for a device whose serial is on the protected list is refused"""
        p = base()
        for prot in ([p["device"]["serial"]], ["X", p["device"]["serial"]], (p["device"]["serial"],)):
            with self.assertRaises(P.PlanError, msg=repr(prot)):
                P.check_apply(p, P.plan_hash(p), p["before"], protected_serials=prot)
            with self.assertRaises(P.PlanError, msg=repr(prot)):
                P.validate_and_apply(p, prot)
        self.assertTrue(P.check_apply(p, P.plan_hash(p), p["before"], protected_serials=["OTHER"]))

    def test_130e_empty_protected_collection_refused(self):
        """TST-130 INV-57: an empty collection is not a supplied list; only NO_PROTECTED is"""
        p = base()
        for bad in ((), [], set(), frozenset(), "", None):
            with self.assertRaises(P.PlanError, msg=repr(bad)):
                P.check_apply(p, P.plan_hash(p), p["before"], protected_serials=bad)

    def test_130d_protected_flag_in_plan_refused(self):
        """TST-130 INV-03: a plan whose device is marked protected is refused even with an empty list"""
        p = base()
        p["device"]["protected"] = True
        with self.assertRaises(P.PlanError):
            P.validate_and_apply(p, P.NO_PROTECTED)

    def test_131_tampered_plan_after_approval(self):
        """TST-131 INV-11: change one byte after approval"""
        p = base()
        h = P.plan_hash(p)
        p["operations"][0]["size"] += 512
        with self.assertRaises(P.PlanError):
            P.check_apply(p, h, p["before"], protected_serials=P.NO_PROTECTED)

    def test_132_stale_before_state(self):
        """TST-132 INV-18"""
        p = base()
        for mut in (lambda b: b[1].__setitem__("size", b[1]["size"] - 512),
                    lambda b: b.pop(),
                    lambda b: b.append({"id": "p9", "start": 90 * GiB, "size": MiB, "owner": "esp"})):
            cur = copy.deepcopy(p["before"])
            mut(cur)
            with self.assertRaises(P.PlanError):
                P.check_apply(p, P.plan_hash(p), cur, protected_serials=P.NO_PROTECTED)


class Safety(unittest.TestCase):
    def err(self, mut, frag=None):
        q = base()
        mut(q)
        with self.assertRaises(P.PlanError) as c:
            P.validate_and_apply(q)
        if frag:
            self.assertIn(frag, str(c.exception))

    def test_140_format_foreign_unknown_esp_refused(self):
        """TST-140 INV-24 INV-26 INV-32"""
        for t in ("p1", "p2", "p3"):
            self.err(lambda q, t=t: q.__setitem__("operations", [{"op": "format", "target": t, "fs": "ext4"}]))

    def test_141_delete_foreign_needs_exact_confirm(self):
        """TST-141 INV-24 INV-13"""
        for t, owner in (("p1", "esp"), ("p2", "foreign-windows"), ("p3", "unknown")):
            self.err(lambda q, t=t: q.__setitem__("operations", [{"op": "delete", "target": t}]))
            self.err(lambda q, t=t: q.__setitem__("operations", [{"op": "delete", "target": t, "confirm_destroy_owner": "wrong"}]))
            self.err(lambda q, t=t: q.__setitem__("operations", [{"op": "delete", "target": t, "confirm_destroy_owner": True}]))

    def test_142_shrink_foreign_needs_confirm(self):
        """TST-142 INV-25"""
        self.err(lambda q: q.__setitem__("operations", [{"op": "resize", "target": "p2", "new_size": 20 * GiB}]))

    def test_143_grow_foreign_is_refused_by_default(self):
        """TST-143 INV-24 INV-25: growing a foreign partition also modifies it"""
        self.err(lambda q: q.__setitem__("operations", [{"op": "resize", "target": "p2", "new_size": 41 * GiB - 512 * MiB - MiB - 512}]))

    def test_144_overlap_and_bounds(self):
        """TST-144 INV-27"""
        self.err(lambda q: q["operations"][0].__setitem__("start", 20 * GiB), "overlap")
        self.err(lambda q: q["operations"][0].__setitem__("start", 0))
        self.err(lambda q: q["operations"][0].__setitem__("size", 60 * GiB))
        self.err(lambda q: q["operations"][0].__setitem__("size", 0))
        self.err(lambda q: q["operations"][0].__setitem__("size", -512))
        self.err(lambda q: q["operations"][0].__setitem__("start", 50 * GiB + 1))
        self.err(lambda q: q["operations"][0].__setitem__("size", 8 * GiB + 100))

    def test_145_before_overlap_refused(self):
        """TST-145 INV-27"""
        self.err(lambda q: q["before"][2].__setitem__("start", 10 * GiB), "overlap")

    def test_146_duplicate_ids(self):
        """TST-146"""
        self.err(lambda q: q["before"].append(dict(q["before"][0])), "duplicate")
        self.err(lambda q: q["operations"].insert(0, {"op": "create", "id": "p1", "start": 60 * GiB, "size": GiB}))

    def test_147_kernel_names_refused_as_device(self):
        """TST-147 INV-02"""
        for b in ("/dev/nvme0n1", "/dev/nvme1n1", "/dev/sda", "/dev/vda"):
            self.err(lambda q, b=b: q["device"].__setitem__("by_id", b))

    def test_148_bare_kernel_name_without_dev_prefix(self):
        """TST-148 INV-02"""
        for b in ("nvme0n1", "sda", "disk/by-id/../../nvme0n1", "/dev/disk/by-id/../../nvme0n1"):
            self.err(lambda q, b=b: q["device"].__setitem__("by_id", b))

    def test_149_serial_authorization_mismatch(self):
        """TST-149 INV-01 INV-07"""
        self.err(lambda q: q.__setitem__("authorized_device_serial", "OTHER"), "does not match")
        self.err(lambda q: q["device"].__setitem__("serial", ""))
        self.err(lambda q: q.pop("authorized_device_serial"))

    def test_150_schema_and_types(self):
        """TST-150"""
        self.err(lambda q: q.__setitem__("schema", "x"))
        self.err(lambda q: q["device"].__setitem__("sector_size", 1024))
        self.err(lambda q: q["device"].__setitem__("size_bytes", True))
        self.err(lambda q: q["operations"].append({"op": "rm"}))
        self.err(lambda q: q["operations"].append({"op": "delete", "target": "nope"}))
        self.err(lambda q: q.__setitem__("operations", "x"))

    def test_151_4k_sector_alignment(self):
        """TST-151 INV-21"""
        q = base()
        q["device"]["sector_size"] = 4096
        P.validate_and_apply(q)
        q["operations"][0]["start"] = 50 * GiB + 512
        with self.assertRaises(P.PlanError):
            P.validate_and_apply(q)

    def test_152_valid_plan_leaves_foreign_unchanged(self):
        """TST-152 INV-24"""
        q = base()
        after, _ = P.validate_and_apply(q)
        for p in q["before"]:
            self.assertEqual(after[p["id"]], p)
        self.assertEqual(after["n1"]["owner"], "axiovarn")
        self.assertEqual(after["n1"]["fs"], "ext4")

    def test_153_input_not_mutated(self):
        """TST-153 INV-14"""
        q = base()
        snap = copy.deepcopy(q)
        P.validate_and_apply(q)
        P.dryrun_text(q)
        P.write_ranges(q)
        self.assertEqual(q, snap)

    def test_154_destructive_findings_reported(self):
        """TST-154 INV-13"""
        q = base()
        q["operations"] = [{"op": "delete", "target": "p2", "confirm_destroy_owner": "foreign-windows"}]
        _, f = P.validate_and_apply(q)
        self.assertTrue(any(k == "DESTROYS" for k, _ in f))
        self.assertIn("DESTRUCTIVE: yes", P.dryrun_text(q))
        self.assertIn("DESTRUCTIVE: no", P.dryrun_text(base()))


class Ranges(unittest.TestCase):
    def test_160_ranges_cover_only_created_and_table(self):
        """TST-160 INV-16 INV-20"""
        q = base()
        r = P.write_ranges(q)
        size, sec = q["device"]["size_bytes"], 512
        allowed = [(s, e) for s, e, _ in r]
        self.assertIn((50 * GiB, 58 * GiB), allowed)
        self.assertEqual(allowed[0][0], 0)
        self.assertEqual(max(e for _, e in allowed), size)
        table = [(s, e) for s, e in allowed if e <= 34 * sec or s >= size - 34 * sec]
        for p in q["before"]:
            for s, e in allowed:
                if (s, e) in table:
                    continue
                self.assertFalse(s < p["start"] + p["size"] and e > p["start"], f"{p['id']} overlaps allow {s}-{e}")
        for s, e in table:
            self.assertTrue(e - s <= 33 * sec)

    def test_161_no_table_change_no_table_range(self):
        """TST-161 INV-16: a plan with no operations allows no writes"""
        q = base()
        q["operations"] = []
        self.assertEqual(P.write_ranges(q), [])

    def test_162_ranges_within_device_and_sorted(self):
        """TST-162 INV-20 INV-21"""
        q = base()
        r = P.write_ranges(q)
        self.assertEqual(r, sorted(r))
        for s, e, _ in r:
            self.assertTrue(0 <= s < e <= q["device"]["size_bytes"])

    def test_163_ranges_deterministic(self):
        """TST-163 INV-16"""
        self.assertEqual(P.write_ranges(base()), P.write_ranges(base()))

    def test_164_wipe_table_rules(self):
        """TST-164 INV-06 INV-07 INV-24: wipe-table is refused while foreign partitions exist; on a table
        with only Axiovarn partitions it needs confirm_wipe_serial and then allows the whole device"""
        q = base()
        for conf in ({}, {"confirm_wipe_serial": q["device"]["serial"]}):
            q["operations"] = [dict({"op": "wipe-table"}, **conf)]
            with self.assertRaises(P.PlanError):
                P.validate_and_apply(q)
        q["before"] = [{"id": "a1", "start": MiB, "size": GiB, "owner": "axiovarn"}]
        q["operations"] = [{"op": "wipe-table"}]
        with self.assertRaises(P.PlanError):
            P.validate_and_apply(q)
        q["operations"] = [{"op": "wipe-table", "confirm_wipe_serial": "WRONG"}]
        with self.assertRaises(P.PlanError):
            P.validate_and_apply(q)
        q["operations"] = [{"op": "wipe-table", "confirm_wipe_serial": q["device"]["serial"]}]
        self.assertIn((0, q["device"]["size_bytes"]), [(s, e) for s, e, _ in P.write_ranges(q)])

    def test_165_resize_is_not_an_operation(self):
        """TST-165 INV-25: resize of a foreign partition is design-only, so the op is refused"""
        q = base()
        q["operations"] = [{"op": "resize", "target": "p2", "new_size": 20 * GiB, "confirm_shrink_owner": "foreign-windows"}]
        with self.assertRaises(P.PlanError):
            P.validate_and_apply(q)


class Files(unittest.TestCase):
    def test_170_load_plan_refuses_dev(self):
        """TST-170 INV-40"""
        for p in ("/dev/null", "/dev/nvme0n1", "/dev/../dev/null"):
            with self.assertRaises(P.PlanError, msg=p):
                P.load_plan(p)

    def test_171_load_plan_refuses_symlink_to_dev(self):
        """TST-171 INV-05 INV-40"""
        with tempfile.TemporaryDirectory() as d:
            ln = os.path.join(d, "plan.json")
            os.symlink("/dev/null", ln)
            with self.assertRaises(P.PlanError):
                P.load_plan(ln)

    def test_172_cli_dryrun_writes_nothing(self):
        """TST-172 INV-14: dry run leaves the plan file byte-identical and the dir unchanged"""
        with tempfile.TemporaryDirectory() as d:
            f = os.path.join(d, "plan.json")
            with open(f, "w") as fh:
                json.dump(base(), fh)
            before = (_rd(f), sorted(os.listdir(d)))
            tool = _paths.find("plan.py")
            r = subprocess.run([sys.executable, "-I", "-B", tool, "dryrun", f], capture_output=True, text=True, timeout=30)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("NOTHING WAS WRITTEN", r.stdout)
            self.assertIn(P.plan_hash(base()), r.stdout)
            self.assertEqual(before, (_rd(f), sorted(os.listdir(d))))

    def test_173_cli_check_exit_codes(self):
        """TST-173 INV-11"""
        with tempfile.TemporaryDirectory() as d:
            f = os.path.join(d, "plan.json")
            with open(f, "w") as fh:
                json.dump(base(), fh)
            tool = _paths.find("plan.py")
            pf = os.path.join(d, "protected.txt")
            with open(pf, "w") as fh:
                fh.write("# none\nSOME-OTHER-SERIAL\n")
            nolist = subprocess.run([sys.executable, "-I", "-B", tool, "check", f, P.plan_hash(base())], capture_output=True, text=True, timeout=30)
            self.assertNotEqual(nolist.returncode, 0)          # fails closed without the protected list
            ok = subprocess.run([sys.executable, "-I", "-B", tool, "check", f, P.plan_hash(base()), "--protected-serials", pf], capture_output=True, text=True, timeout=30)
            bad = subprocess.run([sys.executable, "-I", "-B", tool, "check", f, "sha256:" + "0" * 64, "--protected-serials", pf], capture_output=True, text=True, timeout=30)
            self.assertEqual(ok.returncode, 0)
            self.assertNotEqual(bad.returncode, 0)


if __name__ == "__main__":
    unittest.main()
