# SPDX-License-Identifier: MIT
"""Trust verification tests per docs/ax/TRUST.md draft 1 (W04).

Evidence label: host-tested against tests/ax/axtrust_ref.py, a reference
implementation written from the spec (no shipped ax tool verifies .sig files
yet). These tests prove the spec'd flow and openssl behaviour, and give W11/W04
a conformance suite; they do not test a production verifier.
Throwaway keys are generated per test run under ~/.cache/axiovarn/scratch.
Run: python3 -m unittest tests/ax/test_axtrust.py
"""
import base64
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import axtrust_ref as T  # noqa: E402


@unittest.skipUnless(T.have_openssl(), "openssl CLI not available")
class TrustTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cache = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
        os.makedirs(cache, exist_ok=True)
        cls._td = tempfile.TemporaryDirectory(dir=cache)
        d = cls.d = cls._td.name
        cls.keyA = T.gen_key(d, "a")
        cls.keyB = T.gen_key(d, "b")
        cls.idA = T.keyid(cls.keyA[1])
        cls.idB = T.keyid(cls.keyB[1])
        cls.target = os.path.join(d, "core-1.2.3-1.axpkg")
        with open(cls.target, "wb") as f:
            f.write(os.urandom(5000))
        cls.sig = T.sign(cls.target, cls.keyA[0], cls.keyA[1], d)

    @classmethod
    def tearDownClass(cls):
        cls._td.cleanup()

    def ring(self, **kw):
        return {self.idA: self.keyA[1], self.idB: self.keyB[1]}

    def v(self, sig=None, target=None, ring=None, revoked=()):
        return T.verify(sig or self.sig, target or self.target,
                        self.ring() if ring is None else ring, set(revoked), self.d)

    def assertRejects(self, reason, *a, **k):
        with self.assertRaises(T.TrustError) as cm:
            self.v(*a, **k)
        self.assertIn(reason, str(cm.exception))

    def copy_target(self, mutate):
        p = os.path.join(self.d, "mut.axpkg")
        with open(self.target, "rb") as f:
            b = bytearray(f.read())
        b = mutate(b)
        with open(p, "wb") as f:
            f.write(bytes(b))
        return p

    # ---- key handling ----
    def test_keyid_is_sha256_of_raw_key_64_hex(self):
        self.assertRegex(self.idA, r"^[0-9a-f]{64}$")
        self.assertNotEqual(self.idA, self.idB)
        self.assertEqual(len(T.raw_pubkey(self.keyA[1])), 32)

    def test_non_ed25519_key_rejected(self):
        rsa = os.path.join(self.d, "rsa.pem")
        pub = os.path.join(self.d, "rsa.pub")
        self.assertEqual(T._run(["genpkey", "-algorithm", "RSA", "-pkeyopt", "rsa_keygen_bits:2048", "-out", rsa]).returncode, 0)
        self.assertEqual(T._run(["pkey", "-in", rsa, "-pubout", "-out", pub]).returncode, 0)
        with self.assertRaises(T.TrustError):
            T.raw_pubkey(pub)

    # ---- verification ----
    def test_good_signature_verifies(self):
        self.v()

    def test_sig_format(self):
        lines = self.sig.split("\n")
        self.assertEqual(lines[0], "axsig 1")
        self.assertEqual([l.split(":")[0] for l in lines[1:6]],
                         ["file", "size", "sha256", "signer", "signature"])
        self.assertTrue(self.sig.endswith("\n"))
        self.assertEqual(len(base64.b64decode(lines[5].split(": ", 1)[1])), 64)

    def test_tampered_file_rejected(self):
        def flip(b):
            b[100] ^= 1
            return b
        self.assertRejects("sha256 mismatch", target=self.copy_target(flip))

    def test_appended_file_size_mismatch(self):
        self.assertRejects("size mismatch", target=self.copy_target(lambda b: b + b"x"))

    def test_tampered_statement_rejected(self):
        # change size and sha to a different (valid) file: statement is altered, signature stale
        other = self.copy_target(lambda b: b[::-1])
        forged = self.sig.replace("size: 5000", "size: 5000").replace(
            T.sha256_file(self.target), T.sha256_file(other))
        self.assertRejects("signature invalid", sig=forged, target=other)

    def test_wrong_key_rejected(self):
        # signed by B but claiming A's key id
        sig = T.sign(self.target, self.keyB[0], self.keyB[1], self.d, signer=self.idA)
        self.assertRejects("signature invalid", sig=sig)

    def test_unknown_key_rejected(self):
        self.assertRejects("unknown key", ring={self.idB: self.keyB[1]})

    def test_revoked_key_wins_over_keyring(self):
        self.assertRejects("revoked", revoked=[self.idA])

    def test_keyring_file_swapped_for_other_key_rejected(self):
        self.assertRejects("does not match", ring={self.idA: self.keyB[1]})

    def test_truncated_base64_rejected(self):
        self.assertRejects("", sig=self.sig.rstrip("\n")[:-8] + "\n")

    def test_non_base64_signature_rejected(self):
        head = self.sig.rsplit("signature: ", 1)[0]
        self.assertRejects("bad base64", sig=head + "signature: !!not base64!!\n")

    def test_wrong_signature_length_rejected(self):
        head = self.sig.rsplit("signature: ", 1)[0]
        short = base64.b64encode(b"\x00" * 63).decode()
        self.assertRejects("64 bytes", sig=head + "signature: " + short + "\n")
        longer = base64.b64encode(b"\x00" * 65).decode()
        self.assertRejects("64 bytes", sig=head + "signature: " + longer + "\n")

    def test_missing_signature_line_rejected(self):
        self.assertRejects("no signature", sig=self.sig.rsplit("signature: ", 1)[0])

    def test_unknown_axsig_version_rejected(self):
        self.assertRejects("version", sig=self.sig.replace("axsig 1", "axsig 2", 1))

    def test_signer_with_path_tricks_rejected(self):
        for bad in ("../../etc/passwd", self.idA[:16], self.idA.upper(), self.idA + "/x"):
            sig = self.sig.replace("signer: " + self.idA, "signer: " + bad)
            self.assertRejects("signer", sig=sig)

    def test_missing_field_rejected(self):
        self.assertRejects("missing field", sig=self.sig.replace("size: 5000\n", ""))

    # ---- trust levels (TRUST.md section 4) ----
    def pc(self, level, sig="default", **k):
        return T.policy_check(level, self.sig if sig == "default" else sig, self.target,
                              self.ring(), set(), self.d, **k)

    def test_strict_requires_signature(self):
        with self.assertRaises(T.TrustError):
            self.pc("strict", sig=None, pinned=[self.idA])

    def test_strict_requires_pinned_signer(self):
        with self.assertRaises(T.TrustError) as cm:
            self.pc("strict", pinned=[self.idB])
        self.assertIn("pinned", str(cm.exception))
        self.assertEqual(self.pc("strict", pinned=[self.idA]), "verified")

    def test_signed_accepts_unsigned_package_but_checks_present_signature(self):
        self.assertEqual(self.pc("signed", sig=None), "unsigned-ok")
        self.assertEqual(self.pc("signed"), "verified")
        bad = self.sig.replace(T.sha256_file(self.target), "0" * 64)
        with self.assertRaises(T.TrustError):
            self.pc("signed", sig=bad)

    def test_signed_does_not_need_pin(self):
        self.assertEqual(self.pc("signed", pinned=[]), "verified")

    def test_hash_only_needs_allow_flag(self):
        with self.assertRaises(T.TrustError):
            self.pc("hash-only", sig=None)
        self.assertEqual(self.pc("hash-only", sig=None, allow_unsigned=True), "hash-only")

    def test_unknown_level_rejected(self):
        with self.assertRaises(T.TrustError):
            self.pc("lax")

    # ---- index replay protection (section 5) ----
    def test_serial_rollback_refused_equal_and_higher_ok(self):
        T.check_serial(5, 5)
        T.check_serial(5, 6)
        with self.assertRaises(T.TrustError):
            T.check_serial(5, 4)


if __name__ == "__main__":
    unittest.main()
