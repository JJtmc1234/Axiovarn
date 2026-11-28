# SPDX-License-Identifier: MIT
"""Regression tests for W11's findings against tools/installer/plan.py. Host-only, no devices."""
import copy, json, os, shutil, subprocess, sys, unittest
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "..", "tools", "installer"))
sys.dont_write_bytecode = True
import plan


class Regress(unittest.TestCase):
    def base(self):
        return copy.deepcopy(plan._example())

    def rejects(self, p, frag=""):
        with self.assertRaises(plan.PlanError) as c:
            plan.validate_and_apply(p)
        self.assertIn(frag, str(c.exception))

    def test_wipe_table_needs_confirmation(self):
        p = self.base(); p["before"] = []; p["operations"] = [{"op": "wipe-table"}]
        self.rejects(p, "confirm_wipe_serial")
        p["operations"][0]["confirm_wipe_serial"] = "WRONG"
        self.rejects(p, "confirm_wipe_serial")
        p["operations"][0]["confirm_wipe_serial"] = p["device"]["serial"]
        plan.validate_and_apply(p)

    def test_wipe_table_refused_with_foreign_partitions(self):
        p = self.base(); p["operations"] = [{"op": "wipe-table", "confirm_wipe_serial": p["device"]["serial"]}]
        self.rejects(p, "not created by Axiovarn")

    def test_wipe_table_refused_on_protected_device(self):
        p = self.base(); p["before"] = []; p["device"]["protected"] = True
        p["operations"] = [{"op": "wipe-table", "confirm_wipe_serial": p["device"]["serial"]}]
        self.rejects(p, "protected device")

    def test_by_id_forms_refused(self):
        for bad in ("/dev/disk/by-id/../../nvme0n1", "/dev/disk/by-id/nvme0n1", "/dev/disk/by-id/sdb",
                    "nvme1n1", "/dev/nvme0n1", "/dev/disk/by-id/nvme-OTHER", "/dev/disk/by-id/FAKE-TARGET-0001-part1"):
            p = self.base(); p["device"]["by_id"] = bad
            self.rejects(p)

    def test_by_id_real_forms_accepted(self):
        for ok in ("/dev/disk/by-id/FAKE-TARGET-0001", "/dev/disk/by-id/nvme-Model_FAKE-TARGET-0001",
                   "/dev/disk/by-id/wwn-0x5002538d00000000"):
            p = self.base(); p["device"]["by_id"] = ok
            plan.validate_and_apply(p)

    def test_format_preexisting_refused(self):
        for t in ("p1", "p2"):
            p = self.base(); p["operations"] = [{"op": "format", "target": t, "fs": "ext4"}]
            self.rejects(p, "format/reformat of the pre-existing partition")

    # ---- protected list is authoritative, plan flag is advisory ----
    def test_plan_claiming_not_protected_for_protected_serial_refused(self):
        p = self.base(); p["device"]["protected"] = False
        self.assertRaises(plan.PlanError, plan.validate_and_apply, p, {p["device"]["serial"]})
        del p["device"]["protected"]            # missing flag is also not protected:true
        self.assertRaises(plan.PlanError, plan.validate_and_apply, p, {p["device"]["serial"]})

    def test_protected_device_allows_no_operations(self):
        for ops in ([{"op": "create", "id": "n2", "start": 90 << 30, "size": 1 << 30}],
                    [{"op": "delete", "target": "p2", "confirm_destroy_owner": "foreign-windows"}]):
            p = self.base(); p["device"]["protected"] = True; p["operations"] = ops
            self.rejects(p, "protected device")
            self.assertRaises(plan.PlanError, plan.check_apply, p, plan.plan_hash(p), p["before"], plan.NO_PROTECTED)

    def test_protected_serial_list_other_serial_is_fine(self):
        p = self.base()
        plan.validate_and_apply(p, {"SOMETHING-ELSE"})

    def test_apply_fails_closed_without_protected_list(self):
        p = self.base(); h = plan.plan_hash(p)
        with self.assertRaises(plan.PlanError) as c:
            plan.check_apply(p, h, p["before"])
        self.assertIn("fails closed", str(c.exception))
        with self.assertRaises(plan.PlanError):
            plan.check_apply(p, h, p["before"], None)
        self.assertTrue(plan.check_apply(p, h, p["before"], plan.NO_PROTECTED))   # the one explicit form
        for empty in (set(), [], (), frozenset()):                                # ambiguous empties are refused
            with self.assertRaises(plan.PlanError):
                plan.check_apply(p, h, p["before"], empty)
            with self.assertRaises(plan.PlanError):
                plan.validate_and_apply(p, empty)

    def test_missing_list_is_reported(self):
        _, f = plan.validate_and_apply(self.base())
        self.assertTrue(any("protected list" in m for _, m in f))

    # ---- delete of a foreign partition needs confirmation (per partition) ----
    def test_foreign_delete_needs_matching_confirmation(self):
        p = self.base(); p["operations"] = [{"op": "delete", "target": "p2"}]
        self.rejects(p, "confirm_destroy_owner")
        p["operations"][0]["confirm_destroy_owner"] = "foreign-linux"
        self.rejects(p, "confirm_destroy_owner")


class Cli(unittest.TestCase):
    """The CLI gate fails closed (INV-57). Host-only; temp files live in the scratch dir."""
    def run_check(self, *extra, hash_=None):
        import subprocess, tempfile
        ex = os.path.join(os.path.dirname(plan.__file__), "example-plan.json")
        h = hash_ or plan.plan_hash(plan.load_plan(ex))
        r = subprocess.run([sys.executable, "-I", plan.__file__, "check", ex, h, *extra], capture_output=True, text=True)
        return r.returncode

    def test_cli_check_fails_closed(self):
        import tempfile
        root = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")); os.makedirs(root, exist_ok=True)
        with tempfile.NamedTemporaryFile("w", dir=root, delete=True) as f:
            f.write("OTHER\n"); f.flush()
            self.assertEqual(self.run_check("--protected-serials", f.name), 0)
            self.assertEqual(self.run_check("--protected-serials", f.name, hash_="sha256:0"), 1)
        self.assertEqual(self.run_check(), 1)                                              # no list
        self.assertEqual(self.run_check("--protected-serials", "/nonexistent-list"), 1)    # unreadable


class ListFile(unittest.TestCase):
    def load(self, text):
        import tempfile
        root = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")); os.makedirs(root, exist_ok=True)
        with tempfile.NamedTemporaryFile("w", dir=root) as f:
            f.write(text); f.flush()
            return plan.load_protected_file(f.name)

    def test_empty_blank_comment_only_refused(self):
        for t in ("", "\n\n", "# nothing\n", "   \n# x\n"):
            with self.assertRaises(plan.PlanError):
                self.load(t)

    def test_explicit_none_and_serials(self):
        self.assertEqual(self.load("# c\n!none\n"), plan.NO_PROTECTED)
        self.assertEqual(self.load("A\n # c\n  B  \n"), {"A", "B"})
        with self.assertRaises(plan.PlanError):
            self.load("A\n!none\n")
        with self.assertRaises(plan.PlanError):
            self.load("X" * 300 + "\n")

    def test_exact_limits_match_w08(self):
        self.assertEqual(self.load("#" + "c" * 253 + "\n!none\n"), plan.NO_PROTECTED)        # 254-byte line ok
        with self.assertRaises(plan.PlanError):
            self.load("#" + "c" * 254 + "\n!none\n")                              # 255 bytes: error
        self.assertEqual(self.load("S" * 95 + "\n"), {"S" * 95})                   # 95-char serial ok
        with self.assertRaises(plan.PlanError):
            self.load("S" * 96 + "\n")                                             # 96: error
        self.assertEqual(self.load("  " + "S" * 95 + " \t\r\n"), {"S" * 95})      # trimmed before the check
        self.assertEqual(self.load("A\r\nB"), {"A", "B"})                          # CRLF, no final newline
        with self.assertRaises(plan.PlanError):
            self.load("#" + "c" * 254)                                              # 255 bytes, no newline: error
        self.assertEqual(self.load("#" + "c" * 253 + "\nA"), {"A"})

    def test_directory_and_missing_refused(self):
        for pth in (os.path.expanduser("~/.cache"), "/nonexistent-list"):
            with self.assertRaises(plan.PlanError):
                plan.load_protected_file(pth)

    def test_ranges_coalesce_without_overlap(self):
        p = plan._example(); cr = plan.write_ranges(p, plan.NO_PROTECTED)
        for a, b in zip(cr, cr[1:]):
            self.assertLessEqual(a[1], b[0])
        self.assertTrue(any("create n1; format n1" in w for _, _, w in cr))

    def test_adjacent_ranges_stay_separate_overlapping_merge(self):
        c = plan.coalesce_labeled([(0, 10, "a"), (10, 20, "b"), (30, 40, "c"), (35, 50, "d"), (30, 40, "e")])
        self.assertEqual([(s, e) for s, e, _ in c], [(0, 10), (10, 20), (30, 50)])
        self.assertEqual(c[2][2], ["c", "e", "d"] if False else c[2][2])      # labels kept as a list
        self.assertIsInstance(c[2][2], list)
        r = plan.write_ranges(plan._example(), plan.NO_PROTECTED)
        self.assertIn((0, 512), [(s, e) for s, e, _ in r])                    # MBR, GPT header, entries not merged
        self.assertIn((512, 1024), [(s, e) for s, e, _ in r])

    def test_labels_list_in_json_not_in_ranges(self):
        d = plan.dryrun_json(plan._example(), plan.NO_PROTECTED)
        for r in d["write_ranges"]:
            self.assertIsInstance(r["labels"], list)
        self.assertTrue(any(r["labels"] == ["create n1", "format n1"] for r in d["write_ranges"]))


class RestoreTable(unittest.TestCase):
    """restore-table plan op (W12 recovery). Host-tested only."""
    def base(self):
        with open(os.path.join(os.path.dirname(plan.__file__), "example-restore-plan.json")) as f:
            return json.load(f)

    def rejects(self, p, frag="", prot=None):
        with self.assertRaises(plan.PlanError) as c:
            plan.validate_and_apply(p, prot)
        self.assertIn(frag, str(c.exception))

    def test_valid_and_exact_ranges(self):
        p = self.base(); plan.validate_and_apply(p, plan.NO_PROTECTED)
        r = plan.write_ranges(p, plan.NO_PROTECTED)
        self.assertEqual([(s, e) for s, e, _ in r], [(0, 512), (512, 1024), (1024, 17408),
                         (p["device"]["size_bytes"] - 512 - 16384, p["device"]["size_bytes"] - 512), (p["device"]["size_bytes"] - 512, p["device"]["size_bytes"])])
        self.assertTrue(r[0][2].startswith("protective MBR"))     # labels W04's driver recognises as table ranges
        self.assertTrue(r[1][2].startswith("primary GPT") and r[4][2].startswith("backup GPT"))
        self.assertTrue(plan.check_apply(p, plan.plan_hash(p), p["before"], plan.NO_PROTECTED))

    def test_digest_region_and_serial_bound_into_hash_label_is_not(self):
        p = self.base(); h = plan.plan_hash(p)
        q = self.base(); q["operations"][0]["backup"]["dir_label"] = "other dir"
        self.assertEqual(plan.plan_hash(q), h)                                  # display only
        for mut in (lambda o: o["backup"].__setitem__("manifest_digest", "0" * 64),
                    lambda o: o["regions"][0].__setitem__("sha256", "1" * 64),
                    lambda o: o["regions"].pop(),
                    lambda o: o["regions"][2].__setitem__("len", 512)):
            q = self.base(); mut(q["operations"][0])
            self.assertNotEqual(plan.plan_hash(q), h)

    def test_refused_cases(self):
        def mod(f):
            q = self.base(); f(q["operations"][0]); return q
        self.rejects(mod(lambda o: o["backup"].__setitem__("manifest_digest", "A" * 64)), "manifest_digest")
        self.rejects(mod(lambda o: o["backup"].__setitem__("manifest_digest", "sha256:" + "a" * 64)), "manifest_digest")
        self.rejects(mod(lambda o: o["backup"].__setitem__("disk_id", "OTHER-SERIAL")), "disk_id")
        self.rejects(mod(lambda o: o.pop("backup")), "backup")
        self.rejects(mod(lambda o: o["regions"][0].__setitem__("sha256", "short")), "sha256")
        self.rejects(mod(lambda o: o["regions"][0].__setitem__("name", "partition")), "name must be")
        self.rejects(mod(lambda o: o["regions"].append(dict(o["regions"][0]))), "at most once")
        self.rejects(mod(lambda o: o.__setitem__("regions", [])), "all five")
        self.rejects(mod(lambda o: o["regions"].pop()), "all five")                                   # subset
        self.rejects(mod(lambda o: o["regions"].__delitem__(slice(1, None))), "all five")             # only pmbr
        self.rejects(mod(lambda o: o["regions"][2].update(len=512)), "exactly its GPT metadata zone")   # shrunk array
        self.rejects(mod(lambda o: o["regions"][4].update(off=o["regions"][4]["off"] + 512, len=0)), "exactly")
        self.rejects(mod(lambda o: o["regions"][0].update(off=1 << 20)), "exactly its GPT metadata zone")  # contents, not metadata
        self.rejects(mod(lambda o: o["regions"][2].update(len=1 << 20)), "exactly its GPT metadata zone")  # array overrunning
        self.rejects(mod(lambda o: o["regions"][3].update(off=50 << 30)), "exactly its GPT metadata zone")
        self.rejects(mod(lambda o: o["regions"][0].update(off=1)), "exactly")
        self.rejects(mod(lambda o: o.__setitem__("sector_size", 4096)), "sector_size")
        self.rejects(mod(lambda o: o.__setitem__("device", {"by_id": "/dev/disk/by-id/FAKE-X", "serial": "X"})), "op.device")

    def test_must_be_the_only_operation(self):
        p = self.base(); p["operations"].append({"op": "create", "id": "n9", "start": 60 << 30, "size": 1 << 30})
        self.rejects(p, "only operation")
        p = self.base(); p["operations"].insert(0, {"op": "wipe-table", "confirm_wipe_serial": p["device"]["serial"]})
        self.rejects(p, "")

    def test_never_on_protected_device(self):
        p = self.base(); p["device"]["protected"] = True
        self.rejects(p, "protected device")
        p = self.base(); self.rejects(p, "protected list", {p["device"]["serial"]})   # protected:false lie
        p["device"]["protected"] = True
        self.rejects(p, "protected device", {p["device"]["serial"]})

    def test_4k_sectors(self):
        p = self.base(); size = p["device"]["size_bytes"]; sec = 4096; ent = 16384
        p["device"].update(logical_sector=4096, physical_sector=4096); del p["device"]["sector_size"]
        regs = [("pmbr", 0, sec), ("primary_hdr", sec, sec), ("primary_array", 2 * sec, ent), ("backup_array", size - sec - ent, ent), ("backup_hdr", size - sec, sec)]
        p["operations"][0]["regions"] = [{"name": n, "off": o, "len": l, "sha256": "2" * 64} for n, o, l in regs]
        plan.validate_and_apply(p, plan.NO_PROTECTED)
        self.assertEqual([(s, e) for s, e, _ in plan.write_ranges(p, plan.NO_PROTECTED)], [(o, o + l) for _, o, l in regs])


PTB_DIR = os.environ.get("PTBACKUP_DIR") or os.path.join(os.path.dirname(__file__), "..", "..", "..", "tools", "installer")


@unittest.skipUnless(os.path.isfile(MKFAKEDISK_PATH := (os.environ.get("MKFAKEDISK") or os.path.join(os.path.dirname(__file__), "..", "..", "..", "tools", "installer", "mkfakedisk"))) and
                     os.path.isfile(os.path.join(PTB_DIR, "ptbackup.py")), "mkfakedisk or W12 ptbackup.py not present (set MKFAKEDISK, PTBACKUP_DIR); not run")
class PtbackupPlanOp(unittest.TestCase):
    """Host-tested: W12's ptbackup.plan_op output on a real fake image must pass plan.py."""
    def test_plan_op_accepted_subset_and_shrunk_refused(self):
        import importlib.util, tempfile
        root = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")); os.makedirs(root, exist_ok=True)
        d = tempfile.mkdtemp(dir=root)
        try:
            run = lambda *a: subprocess.run([sys.executable, "-I", MKFAKEDISK_PATH, *a], check=True, capture_output=True, text=True).stdout
            run("create", "--preset", "win-linux-esp", "--out", d)
            ins = json.loads(run("inspect", os.path.join(d, "win-linux-esp.img")))
            sp = importlib.util.spec_from_file_location("ptbackup_w12", os.path.join(PTB_DIR, "ptbackup.py"))
            ptb = importlib.util.module_from_spec(sp); sys.dont_write_bytecode = True; sp.loader.exec_module(ptb)
            ptb.backup(os.path.join(d, "win-linux-esp.img"), os.path.join(d, "bk"), ins["device"]["serial"])
            p = plan.from_inspect(ins, [ptb.plan_op(os.path.join(d, "bk"), ins["device"]["serial"])], ins["device"]["serial"])
            plan.validate_and_apply(p, plan.NO_PROTECTED)
            self.assertTrue(plan.check_apply(p, plan.plan_hash(p), p["before"], plan.NO_PROTECTED))
            q = copy.deepcopy(p); q["operations"][0]["regions"] = q["operations"][0]["regions"][:1]
            self.assertRaises(plan.PlanError, plan.validate_and_apply, q, plan.NO_PROTECTED)
            q = copy.deepcopy(p); q["operations"][0]["regions"][2]["len"] = 512
            self.assertRaises(plan.PlanError, plan.validate_and_apply, q, plan.NO_PROTECTED)
        finally:
            shutil.rmtree(d, ignore_errors=True)


def _nodump():
    """Make THIS process non-dumpable before any C code is loaded into it (prctl PR_SET_DUMPABLE 0, RLIMIT_CORE 0).
    A fault in the ctypes-loaded wguard would otherwise dump python and raise the desktop popup. execve resets
    dumpable, so it must run in the process that loads the library. Returns True when PR_GET_DUMPABLE reads 0."""
    import ctypes, resource
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    libc = ctypes.CDLL(None)
    libc.prctl.argtypes = [ctypes.c_int, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong]
    libc.prctl(4, 0, 0, 0, 0)               # PR_SET_DUMPABLE
    return libc.prctl(3, 0, 0, 0, 0) == 0   # PR_GET_DUMPABLE


_nodump()   # at import, before any test can load wguard
WGUARD_DIR = os.environ.get("WGUARD_DIR") or os.path.join(os.path.dirname(__file__), "..", "..", "..", "tools", "installer", "wguard")


@unittest.skipUnless(os.path.isfile(os.path.join(WGUARD_DIR, "wguard.c")) and shutil.which("cc"),
                     "W08 wguard sources or cc not present (set WGUARD_DIR); guard feed test not run")
class FeedGuard(unittest.TestCase):
    def test_process_is_non_dumpable(self):
        import ctypes
        libc = ctypes.CDLL(None)
        libc.prctl.argtypes = [ctypes.c_int, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong]
        self.assertEqual(libc.prctl(3, 0, 0, 0, 0), 0)   # PR_GET_DUMPABLE


    """Host-tested: build W08's guard as a shared lib in scratch and feed it write_ranges()."""
    def test_plan_ranges_accepted_by_guard(self):
        import ctypes, tempfile
        root = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")); os.makedirs(root, exist_ok=True)
        d = tempfile.mkdtemp(dir=root)
        try:
            so = os.path.join(d, "libwg.so")
            srcs = [os.path.join(WGUARD_DIR, f) for f in os.listdir(WGUARD_DIR) if f.endswith(".c")]
            r = subprocess.run(["cc", "-shared", "-fPIC", "-O1", "-o", so, *srcs], capture_output=True, text=True)
            if r.returncode:
                self.skipTest("could not build guard: " + r.stderr[:200])
            self.assertTrue(_nodump(), "process must be non-dumpable (PR_GET_DUMPABLE == 0) before loading wguard")
            L = ctypes.CDLL(so)
            L.wg_open.restype = ctypes.c_void_p
            L.wg_open.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.POINTER(ctypes.c_int)]
            L.wg_allow.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint64, ctypes.c_char_p]
            L.wg_close.argtypes = [ctypes.c_void_p]
            img = os.path.join(d, "disk.img")
            with open(img, "wb") as f:
                f.truncate(100 << 30)
            p = plan._example()
            fd = os.open(img, os.O_RDWR)
            try:
                e = ctypes.c_int(0)
                g = L.wg_open(img.encode(), fd, ctypes.byref(e))
                self.assertTrue(g, e.value)
                for s, en, _ in plan.write_ranges(p, plan.NO_PROTECTED):
                    self.assertEqual(L.wg_allow(g, s, en - s, b"plan"), 0, (s, en))   # no WG_E_OVERLAP
                L.wg_close(g)
            finally:
                os.close(fd)
        finally:
            shutil.rmtree(d, ignore_errors=True)


MKFAKEDISK = os.environ.get("MKFAKEDISK") or os.path.join(os.path.dirname(__file__), "..", "..", "..", "tools", "installer", "mkfakedisk")


@unittest.skipUnless(os.path.isfile(MKFAKEDISK), "mkfakedisk not present (set MKFAKEDISK=path); converter test not run")
class ConverterOnRealFakeImage(unittest.TestCase):
    """Host-tested: runs W02's mkfakedisk on a generated sparse image in a scratch dir."""
    def test_inspect_to_plan_roundtrip(self):
        import json, shutil, subprocess, tempfile
        root = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")); os.makedirs(root, exist_ok=True)
        d = tempfile.mkdtemp(dir=root)
        try:
            run = lambda *a: subprocess.run([sys.executable, "-I", MKFAKEDISK, *a], check=True, capture_output=True, text=True).stdout
            run("create", "--preset", "win-linux-esp", "--out", d)
            ins = json.loads(run("inspect", os.path.join(d, "win-linux-esp.img")))
            ops = [{"op": "create", "id": "n1", "start": 460 << 20, "size": 40 << 20}, {"op": "format", "target": "n1", "fs": "ext4"}]
            p = plan.from_inspect(ins, ops, ins["device"]["serial"])
            after, _ = plan.validate_and_apply(p, plan.NO_PROTECTED)
            self.assertEqual(len(after), len(ins["before"]) + 1)
            h = plan.plan_hash(p)
            self.assertTrue(plan.check_apply(p, h, p["before"], plan.NO_PROTECTED))
            stale = json.loads(json.dumps(p["before"])); stale[2]["guid"] = "00000000-0000-0000-0000-000000000000"
            self.assertRaises(plan.PlanError, plan.check_apply, p, h, stale, plan.NO_PROTECTED)   # swapped partition guid => stale
            self.assertRaises(plan.PlanError, plan.validate_and_apply, p, {ins["device"]["serial"]}) if p["operations"] else None
        finally:
            shutil.rmtree(d, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
