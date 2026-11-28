#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Adversarial tests against the REAL T015 prototypes (host-tested, images only).

Components (sibling worktrees, override with env vars; a missing one is skipped,
never faked): W04 authparse.py, W05 plan.py, W08 wguard (built to a scratch .so).
A test that FAILS here is a finding against that component, see REPORT.md.
"""
import copy, ctypes, io, json, os, shutil, subprocess, sys, tempfile, unittest, importlib.util
import resource


def _make_nondumpable():
    """Make THIS process non-dumpable before any C library (libwguard.so) is loaded into it.
    A fault in that C code would otherwise dump python and raise a desktop crash popup.
    execve resets dumpable, so a wrapper cannot do this; it has to happen here, at import."""
    libc = ctypes.CDLL(None, use_errno=True)
    libc.prctl(4, 0, 0, 0, 0)            # PR_SET_DUMPABLE = 0
    try:
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    except (ValueError, OSError):
        pass
    return libc.prctl(3, 0, 0, 0, 0) == 0  # PR_GET_DUMPABLE reads back 0


NONDUMPABLE = _make_nondumpable()
if not NONDUMPABLE:
    raise SystemExit("test_real_components: cannot make the process non-dumpable; refusing to load C code")

# Components are resolved RELATIVE TO THIS REPO (repo_root/tools/installer), so a test run always tests
# the checkout it lives in. Env vars W02_DIR/W04_DIR/W05_DIR/W08_DIR/DRIVER_DIR override (e.g. a
# `git archive` of committed tips); there is deliberately no default to sibling worktrees.
REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
TOOLS = os.path.join(REPO, "tools", "installer")
P_AUTH = os.environ.get("W04_DIR", TOOLS)
P_PLAN = os.environ.get("W05_DIR", TOOLS)
P_WG = os.environ.get("W08_DIR", os.path.join(TOOLS, "wguard"))

# A missing component is a FAILURE, not a skip (a skip exits 0 = vacuous pass). Set
# ALLOW_SKIP=1 only for a deliberate partial run; it is then reported as such.
ALLOW_SKIP = os.environ.get("ALLOW_SKIP") == "1" or "--allow-skip" in sys.argv

def require(cond, msg):
    """Class decorator: skip only if ALLOW_SKIP=1, otherwise every test in the class fails."""
    def deco(cls):
        if cond:
            return cls
        if ALLOW_SKIP:
            return unittest.skip("ALLOW_SKIP=1: " + msg)(cls)
        class _Missing(unittest.TestCase):
            def test_component_present(self):
                self.fail("REQUIRED COMPONENT MISSING: " + msg + " (looked in %s; set W02_DIR/W04_DIR/W05_DIR/W08_DIR to override)" % TOOLS + "")
        _Missing.__name__ = cls.__name__
        _Missing.__qualname__ = cls.__name__
        return _Missing
    return deco

def load(name, path):
    f = os.path.join(path, name + ".py")
    if not os.path.exists(f):
        return None
    spec = importlib.util.spec_from_file_location(name, f)
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
    return m

auth = load("authparse", P_AUTH)
plan = load("plan", P_PLAN)
H = "a" * 64
DEV, SER = "nvme-FAKE_TARGET0001", "FAKETARGET0001"
OP = "delete-partition"

_NOPROT = auth.NO_PROTECTED if auth is not None else None   # W04's explicit 'nothing is protected'

def _ct(line, op, dev, ser, prot=_NOPROT):
    return auth.check_typed(line, op, dev, ser, prot)
def _pu(argv, prot=_NOPROT):
    return auth.parse_unattended(argv, prot)
class _Reg(auth.TokenRegistry if auth else object):
    """Registry whose issue() supplies an empty protected list unless told otherwise, so that
    negative tests refuse for the reason under test, not for INV-57 (list missing)."""
    def issue(self, op, dev_id, serial, plan_hash, ttl=600, protected_serials=_NOPROT):
        return super().issue(op, dev_id, serial, plan_hash, ttl=ttl, protected_serials=protected_serials)

@require(auth is not None, "W04 authparse.py not found")
class TestAuthparse(unittest.TestCase):
    def refuses(self, fn, *a, **k):
        with self.assertRaises(auth.AuthError):
            fn(*a, **k)
    def test_exact_phrase_is_accepted(self):
        """Positive control: the negative tests below are only meaningful if this passes."""
        self.assertTrue(_ct(auth.expected_phrase(OP, DEV, SER), OP, DEV, SER))
    def test_partial_serial_or_last_n_refused_INV_09(self):
        for part in (SER[:-1], SER[-4:], SER[-6:], SER[:6], SER[1:]):
            self.refuses(_ct, auth.expected_phrase(OP, DEV, part), OP, DEV, SER)
            self.refuses(_ct, part, OP, DEV, SER)
    def test_bare_yes_variants(self):
        for l in ("", "y", "yes", "Y", "YES", "\n", None, "ERASE", 0):
            self.refuses(_ct, l, OP, DEV, SER)
    def test_whitespace_case_and_newline_in_phrase(self):
        ok = auth.expected_phrase(OP, DEV, SER)
        for l in (ok + " ", " " + ok, ok + "\n", ok.lower(), ok + "\r", ok.replace(" ", "\t")):
            self.refuses(_ct, l, OP, DEV, SER)
    def test_kernel_names_never_identify(self):
        for d in ("nvme0n1", "nvme1n1", "sda", "/dev/nvme0n1", "nvme0n1p2"):
            self.refuses(_ct, auth.expected_phrase(OP, d, SER), OP, d, SER)
    def test_serial_with_trailing_newline_or_unicode(self):
        for s in (SER + "\n", SER + "\x00", "FAKE​TARGET", "../x", "a b c"):
            self.refuses(_ct, "x", OP, DEV, s)
    def test_eof_and_closed_stream_read_as_no(self):
        self.assertIsNone(auth.read_confirmation(io.StringIO("")))
        s = io.StringIO("x"); s.close()
        self.assertIsNone(auth.read_confirmation(s))
    def test_protected_serial_refused_everywhere(self):
        prot = (SER,)
        self.refuses(_ct, auth.expected_phrase(OP, DEV, SER), OP, DEV, SER, prot)
        self.refuses(_pu, ["--unattended", "--authorize-device=" + DEV,
            "--authorize-serial=" + SER, "--plan-hash=" + H, "--authorize-op=erase"], prot)
        self.refuses(_Reg().issue, OP, DEV, SER, H, protected_serials=prot)
    def test_unattended_incomplete_or_wildcard(self):
        base = ["--unattended", "--authorize-device=" + DEV, "--authorize-serial=" + SER,
                "--plan-hash=" + H, "--authorize-op=erase"]
        for drop in range(len(base)):
            self.refuses(_pu, base[:drop] + base[drop + 1:])
        for bad in ("--authorize-op=all", "--authorize-op=*", "--authorize-op=", "--yes", "-y", "--force"):
            self.refuses(_pu, base + [bad])
        self.refuses(_pu, base + ["--plan-hash=" + H])   # duplicate
        self.refuses(_pu, [a.replace(H, "A" * 64) for a in base])
        self.refuses(_pu, [a.replace(H, "a" * 63) for a in base])
    def test_unattended_ignores_environment(self):
        old = dict(os.environ)
        os.environ.update(AUTHORIZE_DEVICE=DEV, AUTHORIZE_SERIAL=SER, PLAN_HASH=H, ASSUME_YES="1")
        try:
            self.refuses(_pu, ["--unattended"])
        finally:
            os.environ.clear(); os.environ.update(old)
    def test_token_single_use_and_binding(self):
        r = _Reg(); t = r.issue(OP, DEV, SER, H)
        self.refuses(r.consume, t, OP, DEV, SER, "b" * 64)      # wrong plan
        self.refuses(r.consume, t, OP, DEV, SER, H)             # burned by the failed attempt
        t = r.issue(OP, DEV, SER, H)
        self.refuses(r.consume, t, "format", DEV, SER, H)            # wrong operation
        t = r.issue(OP, DEV, SER, H)
        self.refuses(r.consume, t, OP, DEV, "FAKEOTHER0002", H) # wrong serial
        t = r.issue(OP, DEV, SER, H)
        self.assertTrue(r.consume(t, OP, DEV, SER, H))
        self.refuses(r.consume, t, OP, DEV, SER, H)             # replay
    def test_token_garbage_and_forgery(self):
        r = _Reg()
        for t in (None, "", "0" * 32, 123, ["x"], {"a": 1}):
            self.refuses(r.consume, t, OP, DEV, SER, H)
    def test_token_expiry_and_ttl_bounds(self):
        now = [1000.0]; r = _Reg(clock=lambda: now[0])
        t = r.issue(OP, DEV, SER, H, ttl=60); now[0] += 61
        self.refuses(r.consume, t, OP, DEV, SER, H)
        for ttl in (0, -1, 601, True, float("inf"), float("nan"), "5", None):
            self.refuses(r.issue, OP, DEV, SER, H, ttl=ttl)
    # ---- INV-57: fail closed when the authoritative protected list is missing ----
    def test_INV_57_missing_protected_list_refuses_everything(self):
        ph = auth.expected_phrase(OP, DEV, SER)
        base = ["--unattended", "--authorize-device=" + DEV, "--authorize-serial=" + SER,
                "--plan-hash=" + H, "--authorize-op=" + OP]
        self.refuses(auth.check_typed, ph, OP, DEV, SER, None)
        self.refuses(auth.check_typed, ph, OP, DEV, SER)                      # omitted
        self.refuses(auth.parse_unattended, base, None)
        self.refuses(auth.parse_unattended, base)
        self.refuses(auth.TokenRegistry().issue, OP, DEV, SER, H, protected_serials=None)
        self.refuses(auth.TokenRegistry().issue, OP, DEV, SER, H)
        # positive controls with an explicitly empty list
        self.assertTrue(auth.check_typed(ph, OP, DEV, SER, auth.NO_PROTECTED))
        self.assertEqual(auth.parse_unattended(base, auth.NO_PROTECTED)["serial"], SER)
        self.assertTrue(auth.TokenRegistry().issue(OP, DEV, SER, H, protected_serials=auth.NO_PROTECTED))
        # an empty collection (e.g. a failed read) is NOT 'nothing protected'
        for empty in ((), [], set(), frozenset()):
            self.refuses(auth.check_typed, ph, OP, DEV, SER, empty)
            self.refuses(auth.parse_unattended, base, empty)
            self.refuses(auth.TokenRegistry().issue, OP, DEV, SER, H, protected_serials=empty)
    def test_INV_57_string_is_not_a_list(self):
        """An empty string (e.g. a failed read) must not count as a supplied empty list; a bare
        string also gives substring semantics for `serial in list`."""
        ph = auth.expected_phrase(OP, DEV, SER)
        for bad in ("", "x", "FAKE", 0, 1, object(), b""):
            with self.assertRaises((auth.AuthError, TypeError)):
                auth.check_typed(ph, OP, DEV, SER, bad)
    def test_revoke_all(self):
        r = _Reg(); t = r.issue(OP, DEV, SER, H); r.revoke_all()
        self.refuses(r.consume, t, OP, DEV, SER, H)

def _plan():
    return copy.deepcopy(plan._example())

@require(plan is not None, "W05 plan.py not found")
class TestPlanEngine(unittest.TestCase):
    def rejects(self, p):
        with self.assertRaises(plan.PlanError):
            plan.validate_and_apply(p)
    def test_baseline_valid(self):
        plan.validate_and_apply(_plan())
    def test_format_preexisting_partition_TST_FS_2(self):
        p = _plan(); p["operations"].append({"op": "format", "target": "p2", "fs": "ext4"}); self.rejects(p)
        p = _plan(); p["operations"].append({"op": "format", "target": "p1", "fs": "vfat"}); self.rejects(p)
    def test_delete_foreign_needs_exact_owner_confirmation(self):
        for c in (None, "", "esp", True, "foreign-linux"):
            p = _plan(); op = {"op": "delete", "target": "p2"}
            if c is not None: op["confirm_destroy_owner"] = c
            p["operations"].append(op); self.rejects(p)
    def test_overlap_and_geometry(self):
        for s, n in (((1 << 20) + (512 << 20), 1 << 20), (0, 1 << 20), (99 << 30, 8 << 30), (-512, 4096), (50 << 30, 0), (50 << 30, -1)):
            p = _plan(); p["operations"][0].update(start=s, size=n); self.rejects(p)
    def test_type_confusion(self):
        for v in (True, "1", 1.5, None, [1]):
            p = _plan(); p["operations"][0]["size"] = v; self.rejects(p)
    def test_serial_binding(self):
        p = _plan(); p["authorized_device_serial"] = "OTHER"; self.rejects(p)
        p = _plan(); p["device"]["serial"] = ""; p["authorized_device_serial"] = ""; self.rejects(p)
    def test_esp_write_escape(self):
        for path in ("EFI/axiovarn/../Microsoft/Boot/bootmgfw.efi", "EFI/Microsoft/x", "/EFI/axiovarn/x", "EFI/axiovarn", "EFI/AXIOVARN/x", "EFI/axiovarn/../../x"):
            p = _plan(); p["operations"].append({"op": "esp-write", "target": "p1",
                "files": [{"path": path, "start": 2 << 20, "end": 3 << 20}]})
            if path == "EFI/AXIOVARN/x":      # FAT is case-insensitive; dir differs only in case
                continue
            self.rejects(p)
    def test_esp_write_range_outside_esp(self):
        p = _plan(); p["operations"].append({"op": "esp-write", "target": "p1",
            "files": [{"path": "EFI/axiovarn/a", "start": (1 << 20) + (600 << 20), "end": (1 << 20) + (601 << 20)}]}); self.rejects(p)
    def test_write_ranges_never_touch_foreign(self):
        p = _plan(); plan.validate_and_apply(p)
        foreign = [(q["start"], q["start"] + q["size"]) for q in p["before"] if q["owner"].startswith("foreign")]
        for s, e, _ in plan.write_ranges(p):
            for fs_, fe in foreign:
                self.assertFalse(s < fe and fs_ < e, "write range overlaps a foreign partition")
    def test_stale_hash_and_stale_before_state(self):
        p = _plan(); h = plan.plan_hash(p); ps = plan.NO_PROTECTED
        self.assertTrue(plan.check_apply(p, h, p["before"], ps))
        q = _plan(); q["operations"][0]["size"] += 1 << 20
        with self.assertRaises(plan.PlanError): plan.check_apply(q, h, q["before"], ps)
        with self.assertRaises(plan.PlanError): plan.check_apply(p, "0" * 64, p["before"], ps)
        with self.assertRaises(plan.PlanError): plan.check_apply(p, "", p["before"], ps)
        live = copy.deepcopy(p["before"]); live[1]["size"] -= 4096          # disk changed since dry run
        with self.assertRaises(plan.PlanError): plan.check_apply(p, h, live, ps)
        with self.assertRaises(plan.PlanError): plan.check_apply(p, h, [], ps)
    # ---- INV-57: apply fails closed without the authoritative protected list ----
    def test_INV_57_apply_without_protected_list_refused(self):
        p = _plan(); h = plan.plan_hash(p)
        with self.assertRaises(plan.PlanError) as c:
            plan.check_apply(p, h, p["before"], None)
        self.assertIn("fails closed", str(c.exception))
        with self.assertRaises(plan.PlanError): plan.check_apply(p, h, p["before"])   # omitted argument
    def test_INV_57_empty_list_is_valid_not_a_bypass_of_other_checks(self):
        p = _plan(); h = plan.plan_hash(p)
        self.assertTrue(plan.check_apply(p, h, p["before"], plan.NO_PROTECTED))      # positive control
        with self.assertRaises(plan.PlanError): plan.check_apply(p, "1" * 64, p["before"], plan.NO_PROTECTED)
        for empty in ((), [], set(), frozenset(), "", b""):                          # a failed read is not 'none'
            with self.assertRaises(plan.PlanError): plan.check_apply(p, h, p["before"], empty)
            with self.assertRaises(plan.PlanError): plan.validate_and_apply(p, empty)
    def test_INV_57_listed_serial_refused_even_if_plan_says_unprotected(self):
        p = _plan(); h = plan.plan_hash(p); p["device"]["protected"] = False
        h = plan.plan_hash(p)
        with self.assertRaises(plan.PlanError): plan.check_apply(p, h, p["before"], {p["device"]["serial"]})
        with self.assertRaises(plan.PlanError): plan.validate_and_apply(p, {p["device"]["serial"]})
    def test_INV_03_plan_flag_protected_refuses_any_operation(self):
        p = _plan(); p["device"]["protected"] = True; self.rejects(p)
    def test_INV_57_cli_check_without_or_with_bad_list_refused(self):
        d = tempfile.mkdtemp(prefix="p57-", dir=os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")))
        self.addCleanup(shutil.rmtree, d, True)
        pp = os.path.join(d, "plan.json"); p = _plan()
        with open(pp, "w") as f: json.dump(p, f)
        h = plan.plan_hash(p)
        cli = [sys.executable, os.path.join(P_PLAN, "plan.py"), "check", pp, h]
        good = os.path.join(d, "empty.txt")
        open(good, "w").close()
        def run(*a):
            r = subprocess.run(cli + list(a), capture_output=True, text=True, timeout=30)
            self.last = r.stderr + r.stdout
            return r.returncode
        none = os.path.join(d, "none.txt")
        with open(none, "w") as f: f.write("!none\n")
        self.assertEqual(run("--protected-serials", none), 0, "positive control: explicit '!none' list file")
        self.assertNotEqual(run(), 0, "no list given")
        self.last_empty_rc = run("--protected-serials", good)
        self.assertNotEqual(run("--protected-serials", os.path.join(d, "missing.txt")), 0, "list file missing")
        self.assertNotEqual(run("--protected-serials"), 0, "flag without a value")
        self.assertNotEqual(run("--protected-serials", d), 0, "list is a directory")
        unreadable = os.path.join(d, "noread.txt"); open(unreadable, "w").close(); os.chmod(unreadable, 0)
        if os.geteuid() != 0:
            self.assertNotEqual(run("--protected-serials", unreadable), 0, "list unreadable")
    def test_INV_57_cli_empty_list_file_is_not_an_empty_list(self):
        """Same rule as W08 (!none sentinel): an empty or truncated list file must be refused."""
        d = tempfile.mkdtemp(prefix="p57e-", dir=os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")))
        self.addCleanup(shutil.rmtree, d, True)
        pp = os.path.join(d, "plan.json"); p = _plan()
        with open(pp, "w") as f: json.dump(p, f)
        for name, body in (("empty", ""), ("comment", "# none\n"), ("blank", "\n")):
            lf = os.path.join(d, name); open(lf, "w").write(body)
            r = subprocess.run([sys.executable, os.path.join(P_PLAN, "plan.py"), "check", pp, plan.plan_hash(p),
                                "--protected-serials", lf], capture_output=True, text=True, timeout=30)
            self.assertNotEqual(r.returncode, 0, name + " list file accepted as an empty protected list")
    # ---- KNOWN GAPS found by probing W05's plan.py (reported to W05/L09) ----
    def test_GAP_wipe_table_needs_explicit_confirmation(self):
        """INV-06/07: wiping the table destroys every foreign partition; delete needs
        confirm_destroy_owner but wipe-table currently needs nothing."""
        p = _plan(); p["operations"].insert(0, {"op": "wipe-table"}); self.rejects(p)
    def test_GAP_by_id_path_traversal_to_kernel_name(self):
        """INV-02/05: a by-id name must not resolve to a kernel name."""
        for b in ("/dev/disk/by-id/../../nvme0n1", "/dev/disk/by-id/../../../dev/sda", "nvme1n1", "/dev/disk/by-id/nvme0n1", "/dev/disk/by-id/sdb"):
            p = _plan(); p["device"]["by_id"] = b; self.rejects(p)

# ---------------- wguard (W08), built to a scratch shared object ----------------
def build_wguard():
    src = os.path.join(P_WG, "wguard.c")
    if not os.path.exists(src) or shutil.which("cc") is None:
        return None
    out = tempfile.mkdtemp(prefix="wg-", dir=os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")))
    so = os.path.join(out, "libwg.so")
    r = subprocess.run(["cc", "-shared", "-fPIC", "-O1", "-o", so, src, "-I", P_WG], capture_output=True)
    return (so, out) if r.returncode == 0 else None

os.makedirs(os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")), exist_ok=True)
_WG = build_wguard()
import atexit
if _WG: atexit.register(shutil.rmtree, _WG[1], True)
WG_NOTSEALED, WG_DENIED, WG_NOTREG, WG_SWAPPED, WG_AUDIT, WG_PRE = -2, -1, -5, -6, -7, -11

@require(_WG is not None, "wguard not buildable (missing source or cc)")
class TestNonDumpable(unittest.TestCase):
    def test_get_dumpable_is_zero_and_core_limit_zero(self):
        self.assertEqual(ctypes.CDLL(None).prctl(3, 0, 0, 0, 0), 0)   # PR_GET_DUMPABLE
        self.assertEqual(resource.getrlimit(resource.RLIMIT_CORE), (0, 0))


class TestWguard(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        assert ctypes.CDLL(None).prctl(3, 0, 0, 0, 0) == 0, "process must be non-dumpable before loading libwguard"
        cls.lib = ctypes.CDLL(_WG[0])
        L = cls.lib
        L.wg_open.restype = ctypes.c_void_p; L.wg_open.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.POINTER(ctypes.c_int)]
        L.wg_allow.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint64, ctypes.c_char_p]
        L.wg_seal.argtypes = [ctypes.c_void_p]
        L.wg_pwrite.restype = ctypes.c_ssize_t; L.wg_pwrite.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_uint64]
        L.wg_zero.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint64]
        L.wg_close.argtypes = [ctypes.c_void_p]
        cls.has_prot = hasattr(L, "wg_set_protected_none")      # INV-57 seal gate present in this wguard version
        if cls.has_prot:
            L.wg_set_context.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p]
            L.wg_set_protected.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_char_p), ctypes.c_size_t]
            L.wg_load_protected_file.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
            L.wg_set_protected_none.argtypes = [ctypes.c_void_p]
    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(_WG[1], True)
    def setUp(self):
        self.d = tempfile.mkdtemp(prefix="wgt-", dir=os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")))
        self.addCleanup(shutil.rmtree, self.d, True)
        self.img = os.path.join(self.d, "t.img")
        with open(self.img, "wb") as f: f.write(os.urandom(1 << 20))
        self.logp = os.path.join(self.d, "audit.log")
        self.afd = os.open(self.logp, os.O_WRONLY | os.O_CREAT | os.O_APPEND, 0o600)
        self.addCleanup(lambda: os.close(self.afd) if self.afd >= 0 else None)
    def content(self, p=None):
        with open(p or self.img, "rb") as f: return f.read()
    def open(self, p=None):
        e = ctypes.c_int(0)
        g = self.lib.wg_open((p or self.img).encode(), self.afd, ctypes.byref(e))
        return g, e.value
    def prep(self, g, dev=b"FAKE-TARGET-0001", prot=()):
        """Supply device id and the authoritative protected list (INV-57) if this wguard wants them."""
        if self.has_prot:
            self.assertEqual(self.lib.wg_set_context(g, dev, b"a" * 64), 0)
            if prot:
                arr = (ctypes.c_char_p * len(prot))(*[x.encode() for x in prot])
                self.assertEqual(self.lib.wg_set_protected(g, arr, len(prot)), 0)
            else:                                    # deliberate "nothing is protected"
                self.assertEqual(self.lib.wg_set_protected_none(g), 0)
    def sealed(self, ranges=((4096, 8192),)):
        g, e = self.open(); self.assertTrue(g, e)
        self.prep(g)
        for o, l in ranges: self.assertEqual(self.lib.wg_allow(g, o, l, b"root"), 0)
        self.assertEqual(self.lib.wg_seal(g), 0)
        self.addCleanup(self.lib.wg_close, g)
        return g
    def audit(self):
        with open(self.logp) as f: return [json.loads(l) for l in f if l.strip()]
    def test_unsealed_default_deny(self):
        g, _ = self.open(); b = self.content()
        self.assertLess(self.lib.wg_pwrite(g, b"x" * 16, 16, 4096), 0)
        self.lib.wg_close(g); self.assertEqual(b, self.content())
    def test_outside_straddle_and_overflow_denied(self):
        g = self.sealed(); b = self.content()
        for o, n in ((0, 16), (4095, 2), (4096 + 8192 - 1, 2), (1 << 20, 1), (2**64 - 8, 16), (4096, 8193)):
            self.assertLess(self.lib.wg_pwrite(g, b"x" * n, n, o), 0, (o, n))
        self.assertLess(self.lib.wg_zero(g, 0, 4096), 0)
        self.assertEqual(b, self.content(), "bytes changed despite denial")
    def test_inside_write_changes_only_range(self):
        g = self.sealed(); b = self.content()
        self.assertEqual(self.lib.wg_pwrite(g, b"\xAA" * 8192, 8192, 4096), 8192)
        a = self.content()
        self.assertEqual(b[:4096], a[:4096]); self.assertEqual(b[4096 + 8192:], a[4096 + 8192:])
    def test_symlink_target_refused(self):
        ln = os.path.join(self.d, "ln.img"); os.symlink(self.img, ln)
        g, e = self.open(ln); self.assertFalse(g); self.assertNotEqual(e, 0)
    def test_dev_paths_and_nonregular_refused(self):
        for p in ("/dev/disk/by-id/FAKE-NEVER-EXISTS", "/dev/zz-nonexistent"):   # never real devices
            g, e = self.open(p); self.assertFalse(g)
        g, e = self.open(self.d); self.assertFalse(g)                           # directory
        fifo = os.path.join(self.d, "f"); os.mkfifo(fifo)
        g, e = self.open(fifo); self.assertFalse(g)
    def _swap(self):
        g = self.sealed(); b = self.content()
        os.rename(self.img, self.img + ".orig")
        with open(self.img, "wb") as f: f.write(os.urandom(1 << 20))      # different image, same path
        return g, b, self.content()
    def test_TST_FS_4_swapped_image_replacement_never_written(self):
        g, b, swapped = self._swap()
        self.lib.wg_pwrite(g, b"x" * 512, 512, 4096)
        self.assertEqual(swapped, self.content(), "replacement image was written")
    def test_GAP_swapped_path_is_detected_and_audited(self):
        """INV-04 / TST-FS-4: the guard holds an fd, so a path swap sends the write to the
        ORIGINAL inode silently. It must abort (WG_E_SWAPPED, audit 'file-swapped'), zero writes."""
        g, b, swapped = self._swap()
        self.assertLess(self.lib.wg_pwrite(g, b"x" * 512, 512, 4096), 0)
        self.assertEqual(b, self.content(self.img + ".orig"), "original was written after the path was swapped")
        self.assertTrue(any(r.get("decision") == "deny" and r.get("reason") == "file-swapped" for r in self.audit()),
                        "no audit record of the abort")
    def test_unlinked_after_open_denied(self):
        g = self.sealed(); os.unlink(self.img)
        self.assertLess(self.lib.wg_pwrite(g, b"x" * 512, 512, 4096), 0)
    def test_audit_failure_fails_closed(self):
        g = self.sealed(); b = self.content()
        os.close(self.afd); self.afd = -1
        self.assertLess(self.lib.wg_pwrite(g, b"x" * 512, 512, 4096), 0)
        self.assertEqual(b, self.content())
    def test_every_decision_is_audited_before_write(self):
        g = self.sealed(); self.lib.wg_pwrite(g, b"x" * 512, 512, 4096); self.lib.wg_pwrite(g, b"x" * 512, 512, 0)
        ds = [(r["op"], r.get("decision")) for r in self.audit() if r["op"] == "write"]
        self.assertEqual(ds, [("write", "allow"), ("write", "deny")])
    def test_allow_after_seal_refused(self):
        g = self.sealed(); self.assertLess(self.lib.wg_allow(g, 0, 4096, b"evil"), 0)
        self.assertLess(self.lib.wg_pwrite(g, b"x" * 512, 512, 0), 0)

    # ---- INV-57 at the guard: seal fails closed without the authoritative protected list ----
    def _need_prot(self):
        if not self.has_prot:
            if ALLOW_SKIP:
                self.skipTest("ALLOW_SKIP=1: this wguard version has no protected-list API")
            self.fail("wguard lacks the INV-57 protected-list API (wg_set_protected)")
    def _attempt_write_after(self, g):
        b = self.content()
        self.assertLess(self.lib.wg_pwrite(g, b"x" * 512, 512, 4096), 0, "write allowed although seal was refused")
        self.assertEqual(b, self.content())
    def test_INV_57_seal_refused_without_protected_list(self):
        self._need_prot()
        g, _ = self.open(); self.lib.wg_set_context(g, b"FAKE-TARGET-0001", b"a" * 64)
        self.lib.wg_allow(g, 4096, 8192, b"root")
        self.assertLess(self.lib.wg_seal(g), 0); self._attempt_write_after(g); self.lib.wg_close(g)
    def test_INV_57_seal_refused_without_device_id(self):
        self._need_prot()
        g, _ = self.open()
        self.assertEqual(self.lib.wg_set_protected_none(g), 0)
        self.lib.wg_allow(g, 4096, 8192, b"root")
        self.assertLess(self.lib.wg_seal(g), 0); self._attempt_write_after(g); self.lib.wg_close(g)
    def test_INV_57_zero_length_array_cannot_arm_the_guard(self):
        """An empty array from a failed read must not count as 'nothing is protected'."""
        self._need_prot()
        g, _ = self.open(); self.lib.wg_set_context(g, b"FAKE-TARGET-0001", b"a" * 64)
        arr = (ctypes.c_char_p * 1)()
        self.assertLess(self.lib.wg_set_protected(g, arr, 0), 0)
        self.assertLess(self.lib.wg_set_protected(g, None, 0), 0)
        self.lib.wg_allow(g, 4096, 8192, b"root")
        self.assertLess(self.lib.wg_seal(g), 0); self._attempt_write_after(g); self.lib.wg_close(g)
    def test_INV_57_empty_list_is_a_valid_supplied_list(self):
        self._need_prot()
        g = self.sealed(); self.assertEqual(self.lib.wg_pwrite(g, b"x" * 512, 512, 4096), 512)   # positive control
    def test_INV_57_unreadable_list_file_refused(self):
        self._need_prot()
        for name in ("missing.txt", "dir", "noread.txt"):
            path = os.path.join(self.d, name)
            if name == "dir": os.mkdir(path)
            if name == "noread.txt":
                if os.geteuid() == 0: continue
                open(path, "w").close(); os.chmod(path, 0)
            g, _ = self.open(); self.lib.wg_set_context(g, b"FAKE-TARGET-0001", b"a" * 64)
            self.assertLess(self.lib.wg_load_protected_file(g, path.encode()), 0, name)
            self.lib.wg_allow(g, 4096, 8192, b"root")
            self.assertLess(self.lib.wg_seal(g), 0, name); self._attempt_write_after(g); self.lib.wg_close(g)
    def test_INV_57_load_file_then_failed_load_does_not_keep_old_list(self):
        self._need_prot()
        ok = os.path.join(self.d, "ok.txt")
        with open(ok, "w") as f: f.write("!none\n")
        g, _ = self.open(); self.lib.wg_set_context(g, b"FAKE-TARGET-0001", b"a" * 64)
        self.assertEqual(self.lib.wg_load_protected_file(g, ok.encode()), 0)
        self.assertLess(self.lib.wg_load_protected_file(g, os.path.join(self.d, "nope").encode()), 0)
        self.lib.wg_allow(g, 4096, 8192, b"root")
        self.assertLess(self.lib.wg_seal(g), 0, "stale list survived a failed reload"); self.lib.wg_close(g)
    def test_INV_57_empty_comment_only_or_contradictory_list_file_refused(self):
        """A truncated/empty list file must not silently become 'nothing is protected'."""
        self._need_prot()
        for name, body in (("empty", ""), ("comment", "# nothing\n"), ("blank", "\n\n"),
                           ("contradiction", "!none\nFAKE-OTHEROS-0001\n")):
            path = os.path.join(self.d, name + ".txt")
            with open(path, "w") as f: f.write(body)
            g, _ = self.open(); self.lib.wg_set_context(g, b"FAKE-TARGET-0001", b"a" * 64)
            self.assertLess(self.lib.wg_load_protected_file(g, path.encode()), 0, name)
            self.lib.wg_allow(g, 4096, 8192, b"root")
            self.assertLess(self.lib.wg_seal(g), 0, name); self._attempt_write_after(g); self.lib.wg_close(g)
    def test_INV_03_seal_refused_for_protected_device_in_list(self):
        self._need_prot()
        g, _ = self.open(); self.prep(g, dev=b"FAKE-OTHEROS-0001", prot=("FAKE-OTHEROS-0001", "X-1"))
        self.lib.wg_allow(g, 4096, 8192, b"root")
        self.assertLess(self.lib.wg_seal(g), 0); self._attempt_write_after(g); self.lib.wg_close(g)


if __name__ == "__main__":
    import _runner; _runner.main()
