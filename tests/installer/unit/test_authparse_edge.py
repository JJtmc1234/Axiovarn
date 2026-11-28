# SPDX-License-Identifier: MIT
"""Edge and adversarial cases for authparse beyond W04's own tests. Host-tested only."""
import unittest
import _paths  # noqa: F401
import authparse as A

def ct(*a, **k):
    k.setdefault("protected_serials", A.NO_PROTECTED)
    return A.check_typed(*a, **k)


def pu(*a, **k):
    k.setdefault("protected_serials", A.NO_PROTECTED)
    return A.parse_unattended(*a, **k)


class R(A.TokenRegistry):
    def issue(self, *a, **k):
        k.setdefault("protected_serials", A.NO_PROTECTED)
        return super().issue(*a, **k)


DEV = "nvme-FAKE_Disk_X-FAKESERIAL1"
SN = "FAKESERIAL1"
H = "a" * 64


class Edge(unittest.TestCase):
    def good(self):
        return ["--unattended", f"--authorize-device={DEV}", f"--authorize-serial={SN}",
                f"--plan-hash={H}", "--authorize-op=format"]

    def test_trailing_newline_in_ids_refused(self):
        # Python's $ matches before a trailing newline, so a sloppy regex lets these through.
        for dev, sn in ((DEV + "\n", SN), (DEV, SN + "\n")):
            with self.assertRaises(A.AuthError, msg=repr((dev, sn))):
                ct(f"FORMAT {dev} {sn}", "format", dev, sn)

    def test_trailing_newline_in_hash_refused(self):
        with self.assertRaises(A.AuthError):
            pu([x.replace(H, H + "\n") for x in self.good()])
        with self.assertRaises(A.AuthError):
            R().issue("format", DEV, SN, H + "\n")

    def test_trailing_newline_in_unattended_values_refused(self):
        for i in (1, 2, 4):
            g = self.good()
            g[i] += "\n"
            with self.assertRaises(A.AuthError, msg=repr(g[i])):
                pu(g)

    def test_trailing_newline_kernel_name_refused(self):
        with self.assertRaises(A.AuthError):
            ct("x", "format", "nvme0n1\n", SN)

    def test_uppercase_or_short_hash_refused(self):
        for h in ("A" * 64, "a" * 63, "a" * 65, "", "g" * 64):
            with self.assertRaises(A.AuthError, msg=h):
                pu([x.replace(H, h) for x in self.good()])

    def test_non_string_inputs_refuse_cleanly(self):
        for dev in (None, 5, b"nvme-x-yyyy"):
            with self.assertRaises((A.AuthError,), msg=repr(dev)):
                ct("x", "format", dev, SN)

    def test_missing_protected_list_fails_closed(self):
        """INV-57: None or an empty collection refuses everywhere; only the NO_PROTECTED sentinel means none"""
        with self.assertRaises(A.AuthError):
            A.check_typed(A.expected_phrase("format", DEV, SN), "format", DEV, SN)
        with self.assertRaises(A.AuthError):
            A.check_typed(A.expected_phrase("format", DEV, SN), "format", DEV, SN, protected_serials=None)
        with self.assertRaises(A.AuthError):
            A.parse_unattended(self.good())
        with self.assertRaises(A.AuthError):
            A.TokenRegistry().issue("format", DEV, SN, H)
        self.assertTrue(A.check_typed(A.expected_phrase("format", DEV, SN), "format", DEV, SN, protected_serials=A.NO_PROTECTED))
        for bad in ((), [], "", b"", set(), ["ok-serial", ""], ["x\n"], ["#c"], ["!none"], [f"S{i:03d}" for i in range(65)]):
            with self.assertRaises(A.AuthError, msg=repr(bad)):
                A.check_typed(A.expected_phrase("format", DEV, SN), "format", DEV, SN, protected_serials=bad)

    def test_unknown_op_refused(self):
        with self.assertRaises(A.AuthError):
            ct("x", "rm-rf", DEV, SN)
        with self.assertRaises(A.AuthError):
            R().issue("all", DEV, SN, H)

    def test_every_op_has_exact_phrase_and_no_cross_op(self):
        MD = "b" * 64
        md = lambda op: MD if op in getattr(A, "MANIFEST_OPS", ()) else None
        for op in A.OPS:
            if op == "unprotect":
                continue
            line = A.expected_phrase(op, DEV, SN, md(op))
            self.assertTrue(ct(line, op, DEV, SN, manifest_digest=md(op)), op)
            for other in A.OPS:
                if other != op and other != "unprotect":
                    with self.assertRaises(A.AuthError, msg=(op, other)):
                        ct(line, other, DEV, SN, manifest_digest=md(other))

    def test_manifest_bound_ops_need_exact_digest(self):
        MD = "b" * 64
        for op in sorted(getattr(A, "MANIFEST_OPS", ())):
            line = A.expected_phrase(op, DEV, SN, MD)
            self.assertTrue(ct(line, op, DEV, SN, manifest_digest=MD))
            for bad in (None, "c" * 64, "B" * 64, MD + "\n", "zz"):
                with self.assertRaises(A.AuthError, msg=repr(bad)):
                    ct(line, op, DEV, SN, manifest_digest=bad)
            with self.assertRaises(A.AuthError):
                ct(f"{op.upper()} {DEV} {SN}", op, DEV, SN, manifest_digest=MD)   # phrase without the digest
        with self.assertRaises(A.AuthError):                                      # digest given to an op that takes none
            ct(f"FORMAT {DEV} {SN}", "format", DEV, SN, manifest_digest=MD)

    def test_protected_serial_refused_everywhere(self):
        """protected devices are matched by serial; no op, phrase or token path authorizes them"""
        prot = (SN,)  # exact-equality list
        for op in A.OPS:
            if op == "unprotect":
                continue
            with self.assertRaises(A.AuthError, msg=op):
                ct(A.expected_phrase(op, DEV, SN), op, DEV, SN, protected_serials=prot)
            with self.assertRaises(A.AuthError, msg=op):
                R().issue(op, DEV, SN, H, protected_serials=prot)
        with self.assertRaises(A.AuthError):
            pu(self.good(), protected_serials=prot)

    def test_protected_matched_by_serial_not_by_id(self):
        """a different by-id name for the same serial is still protected (name swap between boots)"""
        with self.assertRaises(A.AuthError):
            ct(A.expected_phrase("format", "nvme-OTHER_ALIAS-9999", SN), "format",
                          "nvme-OTHER_ALIAS-9999", SN, protected_serials=(SN,))

    def test_interactive_only_ops_not_unattended(self):
        for op in sorted(A.INTERACTIVE_ONLY):
            with self.assertRaises(A.AuthError, msg=op):
                pu(self.good()[:-1] + [f"--authorize-op={op}"])

    def test_read_confirmation_eof_and_closed_mean_no(self):
        import io
        self.assertIsNone(A.read_confirmation(io.StringIO("")))
        self.assertIsNone(A.read_confirmation(io.StringIO("\n")) or None)
        s = io.StringIO("x")
        s.close()
        self.assertIsNone(A.read_confirmation(s))
        line = A.read_confirmation(io.StringIO(A.expected_phrase("format", DEV, SN) + "\n"))
        self.assertTrue(ct(line, "format", DEV, SN))
        self.assertEqual(A.read_confirmation(io.StringIO("YES  \n\n")), "YES  ")

    def test_unattended_ops_deduplicated_sorted(self):
        g = self.good() + ["--authorize-op=create-table", "--authorize-op=format"]
        self.assertEqual(pu(g)["ops"], ["create-table", "format"])

    def test_unattended_no_env_or_default_leakage(self):
        import os
        os.environ["AXIOVARN_YES"] = "1"
        try:
            with self.assertRaises(A.AuthError):
                pu(["--unattended"])
        finally:
            del os.environ["AXIOVARN_YES"]

    def test_unattended_bare_value_and_space_forms_refused(self):
        for bad in (["--authorize-device", DEV], [DEV], ["--YES"], ["-y"], [""]):
            with self.assertRaises(A.AuthError, msg=bad):
                pu(self.good() + bad)

    def test_ttl_bounds(self):
        r = R()
        self.assertLessEqual(A.DEFAULT_TTL, A.MAX_TTL)
        for ttl in (0, -1, A.MAX_TTL + 1):
            with self.assertRaises(A.AuthError, msg=ttl):
                r.issue("format", DEV, SN, H, ttl=ttl)
        r.issue("format", DEV, SN, H, ttl=A.MAX_TTL)

    def test_token_expiry_boundary_and_wrong_serial_burns(self):
        now = [0.0]
        r = R(clock=lambda: now[0])
        t = r.issue("format", DEV, SN, H, ttl=10)
        now[0] = 10.0  # exactly at expiry is still valid by the implementation
        self.assertTrue(r.consume(t, "format", DEV, SN, H))
        t = r.issue("format", DEV, SN, H)
        with self.assertRaises(A.AuthError):
            r.consume(t, "format", DEV, "OTHERSERIAL", H)
        with self.assertRaises(A.AuthError):
            r.consume(t, "format", DEV, SN, H)

    def test_tokens_unique_and_unknown_refused(self):
        r = R()
        toks = {r.issue("format", DEV, SN, H) for _ in range(50)}
        self.assertEqual(len(toks), 50)
        with self.assertRaises(A.AuthError):
            r.consume("0" * 32, "format", DEV, SN, H)
        with self.assertRaises(A.AuthError):
            r.consume(None, "format", DEV, SN, H)

    def test_plan_hash_helper(self):
        self.assertEqual(A.plan_hash(b""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855")


if __name__ == "__main__":
    unittest.main()
