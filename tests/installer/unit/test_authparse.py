# SPDX-License-Identifier: MIT
import io, os, sys, unittest
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "..", "tools", "installer"))
import authparse as A

DEV = "nvme-FAKE_Disk_X-FAKESERIAL1"
SN = "FAKESERIAL1"
H = "a" * 64


def _defp(fn):
    def w(*a, **k):
        k.setdefault("protected_serials", RAW.NO_PROTECTED)
        return fn(*a, **k)
    return w


RAW = A


class _A:  # module facade: apply-side calls get an explicit empty protected list
    AuthError = A.AuthError
    expected_phrase = staticmethod(A.expected_phrase)
    read_confirmation = staticmethod(A.read_confirmation)
    check_typed = staticmethod(_defp(A.check_typed))
    parse_unattended = staticmethod(_defp(A.parse_unattended))

    class TokenRegistry(RAW.TokenRegistry):
        issue = lambda self, *a, **k: RAW.TokenRegistry.issue(self, *a, **{"protected_serials": RAW.NO_PROTECTED, **k})


A = _A


class T(unittest.TestCase):
    def test_typed_ok(self):
        self.assertTrue(A.check_typed(f"FORMAT {DEV} {SN}", "format", DEV, SN))

    def test_typed_refusals(self):
        for bad in ("", "y", "yes", None, f"format {DEV} {SN}", f"FORMAT {DEV} {SN} ",
                    f"FORMAT {DEV} WRONGSN", f"FORMAT {DEV}", f"WIPE-DEVICE {DEV} {SN}"):
            with self.assertRaises(A.AuthError, msg=repr(bad)):
                A.check_typed(bad, "format", DEV, SN)

    def test_kernel_names_rejected(self):
        for k in ("nvme0n1", "/dev/nvme1n1", "sda", "/dev/sdb2", "mmcblk0p1", "vda"):
            with self.assertRaises(A.AuthError):
                A.check_typed(f"FORMAT {k} {SN}", "format", k, SN)

    def test_protected_refused_unprotect_separate(self):
        P = (SN,)
        with self.assertRaises(A.AuthError):   # no override phrase exists
            A.check_typed(f"FORMAT {DEV} {SN}", "format", DEV, SN, protected_serials=P)
        with self.assertRaises(A.AuthError):
            A.TokenRegistry().issue("format", DEV, SN, H, protected_serials=P)
        # matching is by serial: a different by-id alias for the same serial is still protected
        with self.assertRaises(A.AuthError):
            A.check_typed(f"FORMAT nvme-Alias_Y-{SN} {SN}", "format", f"nvme-Alias_Y-{SN}", SN, protected_serials=P)
        self.assertTrue(A.check_typed(f"UNPROTECT {DEV} {SN}", "unprotect", DEV, SN, protected_serials=P))

    def test_interactive_only_ops(self):
        g = self.good() + ["--authorize-op=set-boot-order"]
        with self.assertRaises(A.AuthError):
            A.parse_unattended(g)
        with self.assertRaises(A.AuthError):
            A.parse_unattended(self.good() + ["--authorize-op=unprotect"])
        self.assertTrue(A.check_typed(f"SET-BOOT-ORDER {DEV} {SN}", "set-boot-order", DEV, SN))

    def good(self):
        return ["--unattended", f"--authorize-device={DEV}", f"--authorize-serial={SN}",
                f"--plan-hash={H}", "--authorize-op=format"]

    def test_unattended_ok(self):
        r = A.parse_unattended(self.good())
        self.assertEqual(r["device"], DEV)

    def test_unattended_missing_each(self):
        g = self.good()
        for i in range(len(g)):
            with self.assertRaises(A.AuthError, msg=g[i]):
                A.parse_unattended(g[:i] + g[i + 1:])

    def test_unattended_rejects(self):
        g = self.good()
        for extra in (["--authorize-op=all"], ["--authorize-op=*"], ["--yes"],
                      [f"--authorize-device={DEV}"], ["--authorize-op="]):
            with self.assertRaises(A.AuthError, msg=extra):
                A.parse_unattended(g + extra)
        with self.assertRaises(A.AuthError):
            A.parse_unattended(g, protected_serials=(SN,))
        with self.assertRaises(A.AuthError):
            A.parse_unattended([x.replace(H, "xyz") for x in g])

    def test_token_lifecycle(self):
        now = [1000.0]
        r = A.TokenRegistry(clock=lambda: now[0])
        t = r.issue("format", DEV, SN, H)
        self.assertTrue(r.consume(t, "format", DEV, SN, H))
        with self.assertRaises(A.AuthError):   # single use
            r.consume(t, "format", DEV, SN, H)
        t = r.issue("format", DEV, SN, H)
        with self.assertRaises(A.AuthError):   # wrong op, and now burned
            r.consume(t, "wipe-device", DEV, SN, H)
        with self.assertRaises(A.AuthError):
            r.consume(t, "format", DEV, SN, H)
        t = r.issue("format", DEV, SN, H, ttl=10)
        now[0] += 11
        with self.assertRaises(A.AuthError):   # expired
            r.consume(t, "format", DEV, SN, H)
        t = r.issue("format", DEV, SN, H)
        with self.assertRaises(A.AuthError):   # stale plan hash
            r.consume(t, "format", DEV, SN, "b" * 64)
        t = r.issue("format", DEV, SN, H)
        r.revoke_all()
        with self.assertRaises(A.AuthError):
            r.consume(t, "format", DEV, SN, H)
        with self.assertRaises(A.AuthError):
            r.issue("format", DEV, SN, H, ttl=601)

    def test_trailing_newline_and_types(self):
        for d, s in ((DEV + "\n", SN), (DEV, SN + "\n"), (1, SN), (DEV, b"SN1"), (None, SN)):
            with self.assertRaises(A.AuthError, msg=repr((d, s))):
                A.check_typed("FORMAT x y", "format", d, s)
        g = self.good()
        with self.assertRaises(A.AuthError):
            A.parse_unattended([x + "\n" if x.startswith("--authorize-device") else x for x in g])
        with self.assertRaises(A.AuthError):
            A.parse_unattended([x.replace(H, H + "\n") for x in g])
        with self.assertRaises(A.AuthError):
            A.parse_unattended(g + [b"--x"])
        r = A.TokenRegistry()
        with self.assertRaises(A.AuthError):
            r.issue("format", DEV, SN, H + "\n")
        with self.assertRaises(A.AuthError):
            r.issue("format", 5, SN, H)
        with self.assertRaises(A.AuthError):
            r.consume(["x"], "format", DEV, SN, H)

    def test_sha256_prefix(self):
        g = [x.replace(H, "sha256:" + H) for x in self.good()]
        self.assertEqual(A.parse_unattended(g)["plan_hash"], H)
        r = A.TokenRegistry()
        t = r.issue("format", DEV, SN, "sha256:" + H)
        self.assertTrue(r.consume(t, "format", DEV, SN, H))

    def test_eof_closed_stdin_is_no(self):
        closed = io.StringIO("x"); closed.close()
        for st in (io.StringIO(""), closed, io.StringIO("\n")):
            self.assertIn(A.read_confirmation(st), (None, ""))
            with self.assertRaises(A.AuthError):
                A.check_typed(A.read_confirmation(st), "format", DEV, SN)
        ok = A.read_confirmation(io.StringIO(f"FORMAT {DEV} {SN}\n"))
        self.assertTrue(A.check_typed(ok, "format", DEV, SN))
        crlf = A.read_confirmation(io.StringIO(f"FORMAT {DEV} {SN}\r\n"))
        with self.assertRaises(A.AuthError):
            A.check_typed(crlf, "format", DEV, SN)

    def test_fail_closed_without_protected_list(self):
        with self.assertRaises(RAW.AuthError):
            RAW.check_typed(f"FORMAT {DEV} {SN}", "format", DEV, SN)
        with self.assertRaises(RAW.AuthError):
            RAW.parse_unattended(self.good())
        with self.assertRaises(RAW.AuthError):
            RAW.TokenRegistry().issue("format", DEV, SN, H)
        self.assertTrue(RAW.dry_run_warnings(None))
        self.assertEqual(RAW.dry_run_warnings(RAW.NO_PROTECTED), [])

    def test_override_per_item(self):
        ph = RAW.override_phrase("bitlocker", DEV, SN, "part-3")
        self.assertTrue(RAW.check_override_typed(ph, "bitlocker", DEV, SN, "part-3", RAW.NO_PROTECTED))
        for line in (RAW.override_phrase("bitlocker", DEV, SN, "part-4"),   # other partition
                     RAW.override_phrase("luks", DEV, SN, "part-3"),        # other protection
                     f"OVERRIDE ALL {DEV} {SN}", "", None, "y"):
            with self.assertRaises(RAW.AuthError, msg=line):
                RAW.check_override_typed(line, "bitlocker", DEV, SN, "part-3", RAW.NO_PROTECTED)
        with self.assertRaises(RAW.AuthError):   # never covers a protected device
            RAW.check_override_typed(ph, "bitlocker", DEV, SN, "part-3", (SN,))
        with self.assertRaises(RAW.AuthError):   # fail closed
            RAW.check_override_typed(ph, "bitlocker", DEV, SN, "part-3")
        for bad in ("*", "all", "p 3", "p3\n", ""):
            with self.assertRaises(RAW.AuthError, msg=bad):
                RAW.check_override_typed(ph, "bitlocker", DEV, SN, bad, ())

    def test_override_token_scope(self):
        r = RAW.TokenRegistry()
        t = r.issue_override("bitlocker", DEV, SN, "part-3", H, protected_serials=RAW.NO_PROTECTED)
        with self.assertRaises(RAW.AuthError):   # other partition, and token is now burned
            r.consume_override(t, "bitlocker", DEV, SN, "part-4", H)
        t = r.issue_override("bitlocker", DEV, SN, "part-3", H, protected_serials=RAW.NO_PROTECTED)
        with self.assertRaises(RAW.AuthError):   # an override token is not an operation token
            r.consume(t, "format", DEV, SN, H)
        t = r.issue_override("bitlocker", DEV, SN, "part-3", H, protected_serials=RAW.NO_PROTECTED)
        self.assertTrue(r.consume_override(t, "bitlocker", DEV, SN, "part-3", H))
        with self.assertRaises(RAW.AuthError):   # single use
            r.consume_override(t, "bitlocker", DEV, SN, "part-3", H)
        with self.assertRaises(RAW.AuthError):
            r.issue_override("bitlocker", DEV, SN, "part-3", H, protected_serials=(SN,))

    def test_protected_list_type_rules(self):
        """INV-57 (W11 finding): str/empty/None/odd elements are refused, never "nothing protected"."""
        for bad in ("", "abc", SN, None, (), [], set(), frozenset(), b"x", (SN, ""), (SN, 5), ("  ",),
                    ("a\nb",), (SN + "\n",), ("#c",), tuple(f"S{i}" for i in range(65)), 7, {SN: 1}):
            with self.assertRaises(RAW.AuthError, msg=repr(bad)):
                RAW.check_typed(f"FORMAT {DEV} {SN}", "format", DEV, SN, bad)
            with self.assertRaises(RAW.AuthError, msg=repr(bad)):
                RAW.TokenRegistry().issue("format", DEV, SN, H, protected_serials=bad)
        # substring is not a match: "FAKESERIAL" in the list does not protect "FAKESERIAL1"
        self.assertTrue(RAW.check_typed(f"FORMAT {DEV} {SN}", "format", DEV, SN, ("FAKESERIAL",)))
        for ok in ((SN,), [SN], {SN}, frozenset([SN])):
            with self.assertRaises(RAW.AuthError):
                RAW.check_typed(f"FORMAT {DEV} {SN}", "format", DEV, SN, ok)
        self.assertTrue(RAW.check_typed(f"FORMAT {DEV} {SN}", "format", DEV, SN, RAW.NO_PROTECTED))

    def test_restore_table_bound_to_manifest(self):
        M, M2 = "c" * 64, "d" * 64
        ph = A.expected_phrase("restore-table", DEV, SN, M)
        self.assertEqual(ph, f"RESTORE-TABLE {DEV} {SN} {M}")
        self.assertTrue(A.check_typed(ph, "restore-table", DEV, SN, manifest_digest=M))
        for bad in (f"RESTORE-TABLE {DEV} {SN}", f"RESTORE-TABLE {DEV} {SN} {M2}", f"CREATE-TABLE {DEV} {SN}"):
            with self.assertRaises(A.AuthError, msg=bad):
                A.check_typed(bad, "restore-table", DEV, SN, manifest_digest=M)
        with self.assertRaises(A.AuthError):   # digest is mandatory for restore-table
            A.check_typed(ph, "restore-table", DEV, SN)
        with self.assertRaises(A.AuthError):   # and forbidden for other ops
            A.check_typed(f"CREATE-TABLE {DEV} {SN}", "create-table", DEV, SN, manifest_digest=M)
        r = A.TokenRegistry()
        t = r.issue("restore-table", DEV, SN, H, manifest_digest=M)
        self.assertTrue(r.consume(t, "restore-table", DEV, SN, H, manifest_digest="sha256:" + M))
        for op, md in (("restore-table", M2), ("restore-table", None), ("create-table", None), ("wipe-device", None)):
            t = r.issue("restore-table", DEV, SN, H, manifest_digest=M)
            with self.assertRaises(A.AuthError, msg=(op, md)):
                r.consume(t, op, DEV, SN, H, manifest_digest=md)
            with self.assertRaises(A.AuthError):   # burned by the failed attempt
                r.consume(t, "restore-table", DEV, SN, H, manifest_digest=M)
        for op in ("create-table", "wipe-device"):   # and the other way round
            t = r.issue(op, DEV, SN, H)
            with self.assertRaises(A.AuthError):
                r.consume(t, "restore-table", DEV, SN, H, manifest_digest=M)
        with self.assertRaises(A.AuthError):
            r.issue("restore-table", DEV, SN, H)
        with self.assertRaises(A.AuthError):
            r.issue("create-table", DEV, SN, H, manifest_digest=M)

    def test_restore_table_unattended(self):
        M = "c" * 64
        g = ["--unattended", f"--authorize-device={DEV}", f"--authorize-serial={SN}", f"--plan-hash={H}",
             "--authorize-op=restore-table"]
        self.assertEqual(A.parse_unattended(g + [f"--manifest-digest={M}"])["manifest_digest"], M)
        for bad in (g, g + [f"--manifest-digest={M}", f"--manifest-digest={M}"], g + ["--manifest-digest=zz"],
                    g + [f"--manifest-digest={M}\n"]):
            with self.assertRaises(A.AuthError, msg=bad):
                A.parse_unattended(bad)
        with self.assertRaises(A.AuthError):   # digest without restore-table
            A.parse_unattended(self.good() + [f"--manifest-digest={M}"])
        with self.assertRaises(A.AuthError):   # protected device
            A.parse_unattended(g + [f"--manifest-digest={M}"], protected_serials=(SN,))


if __name__ == "__main__":
    unittest.main()
