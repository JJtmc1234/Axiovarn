# SPDX-License-Identifier: MIT
"""Tests for tools/ax/axverify.py (T039, W02). Host-run, stdlib plus the openssl
CLI. Throwaway keys are generated at test time under ~/.cache/axiovarn/ax-tests (AX_TEST_TMP overrides)
and deleted; no key is committed. Evidence: host-tested, no QEMU."""
import os
import shutil
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools", "ax"))
import axverify as V  # noqa: E402
import axtrust as T  # noqa: E402

HAVE_SSL = shutil.which("openssl") is not None


class EnvGuard(unittest.TestCase):
    def setUp(self):
        self._saved = {k: os.environ.pop(k, None)
                       for k in (V.ENV_BACKEND, V.ENV_ALLOW_OPENSSL)}

    def tearDown(self):
        for k, v in self._saved.items():
            os.environ.pop(k, None)
            if v is not None:
                os.environ[k] = v


class StubTests(EnvGuard):
    def test_default_is_stub(self):
        v = V.get_verifier()
        self.assertEqual(v.name, "stub")
        self.assertFalse(v.is_real)

    def test_stub_fails_closed_for_missing_file(self):
        r = V.get_verifier().verify_file("/nonexistent/x.axpkg")
        self.assertIs(r.ok, False)
        self.assertEqual(r.code, "E_VERIFY")
        self.assertFalse(r)

    def test_env_selects_backend(self):
        os.environ[V.ENV_BACKEND] = "nope"
        with self.assertRaises(V.VerifyError):
            V.get_verifier()

    def test_unknown_backend(self):
        with self.assertRaises(V.VerifyError):
            V.get_verifier("nope")

    def test_openssl_refused_without_env(self):
        with self.assertRaises(V.VerifyError):
            V.get_verifier("openssl", keyring=T.Keyring("/nonexistent"))

    def test_openssl_refused_with_wrong_env_value(self):
        os.environ[V.ENV_ALLOW_OPENSSL] = "yes"
        with self.assertRaises(V.VerifyError):
            V.get_verifier("openssl", keyring=T.Keyring("/nonexistent"))

    def test_builtin_names_cannot_be_replaced(self):
        for n in ("stub", "openssl", ""):
            with self.assertRaises(V.VerifyError):
                V.register_backend(n, lambda **kw: None)

    def test_register_custom_backend(self):
        class Fake(V.Verifier):
            name = "fake-t042"
            is_real = True

            def __init__(self, keyring=None, **o):
                pass

            def verify_file(self, path, sig_path=None, allowed=None, now=None):
                return V.Result(True, "ab" * 32)
        V.register_backend("fake-t042", Fake)
        try:
            self.assertIn("fake-t042", V.backends())
            r = V.get_verifier("fake-t042").verify_file("x")
            self.assertTrue(r.ok)
            with self.assertRaises(V.VerifyError):
                V.register_backend("fake-t042", Fake)
        finally:
            V._BACKENDS.pop("fake-t042", None)

    def test_result_ok_must_be_exactly_true(self):
        self.assertFalse(V.Result("yes").ok)
        self.assertFalse(V.Result(1).ok)


@unittest.skipUnless(HAVE_SSL, "openssl CLI not available")
class OpenSSLTests(EnvGuard):
    @classmethod
    def setUpClass(cls):
        base = os.environ.get("AX_TEST_TMP") or os.path.expanduser("~/.cache/axiovarn/ax-tests")
        os.makedirs(base, exist_ok=True)
        cls._td = tempfile.TemporaryDirectory(dir=base)
        d = cls.d = cls._td.name
        cls.priv = os.path.join(d, "a.pem")
        cls.pub = os.path.join(d, "a.pub")
        cls.kid = T.generate_key(cls.priv)
        T.export_public(cls.priv, cls.pub)
        cls.keys = os.path.join(d, "keys")
        cls.ring = T.Keyring(cls.keys)
        cls.ring.add_trusted(cls.pub, "test", "repo")
        cls.target = os.path.join(d, "pkg-1.0-1-x86_64.axpkg")
        with open(cls.target, "wb") as f:
            f.write(os.urandom(3000))
        T.sign_file(cls.target, cls.priv)

    @classmethod
    def tearDownClass(cls):
        cls._td.cleanup()

    def v(self):
        os.environ[V.ENV_ALLOW_OPENSSL] = "1"
        return V.get_verifier("openssl", keyring=self.ring)

    def test_good_signature(self):
        r = self.v().verify_file(self.target)
        self.assertTrue(r.ok, r)
        self.assertEqual(r.signer, self.kid)
        self.assertIsNone(r.code)

    def test_stub_rejects_the_same_good_file(self):
        self.assertFalse(V.get_verifier("stub").verify_file(self.target).ok)

    def test_tampered_file(self):
        t = os.path.join(self.d, "tam.axpkg")
        shutil.copy(self.target, t)
        shutil.copy(self.target + ".sig", t + ".sig")
        with open(t, "ab") as f:
            f.write(b"x")
        # signature file names the original basename, so rename check also fails
        r = self.v().verify_file(t)
        self.assertFalse(r.ok)
        self.assertEqual(r.code, "E_VERIFY")

    def test_same_name_tampered(self):
        sub = os.path.join(self.d, "sub")
        os.makedirs(sub, exist_ok=True)
        t = os.path.join(sub, os.path.basename(self.target))
        shutil.copy(self.target, t)
        shutil.copy(self.target + ".sig", t + ".sig")
        with open(t, "r+b") as f:
            f.seek(10)
            f.write(b"\x00\x01\x02\x03")
        r = self.v().verify_file(t)
        self.assertFalse(r.ok)
        self.assertEqual(r.code, "E_VERIFY")

    def test_missing_signature(self):
        t = os.path.join(self.d, "nosig.axpkg")
        with open(t, "wb") as f:
            f.write(b"data")
        r = self.v().verify_file(t)
        self.assertFalse(r.ok)
        self.assertEqual(r.code, "E_TRUST")

    def test_unknown_signer(self):
        empty = T.Keyring(os.path.join(self.d, "emptykeys"))
        os.environ[V.ENV_ALLOW_OPENSSL] = "1"
        r = V.get_verifier("openssl", keyring=empty).verify_file(self.target)
        self.assertFalse(r.ok)
        self.assertEqual(r.code, "E_TRUST")

    def test_revoked_signer(self):
        d = os.path.join(self.d, "revkeys")
        ring = T.Keyring(d)
        ring.add_trusted(self.pub, "test", "repo")
        ring.revoke(self.kid, "test")
        os.environ[V.ENV_ALLOW_OPENSSL] = "1"
        r = V.get_verifier("openssl", keyring=ring).verify_file(self.target)
        self.assertFalse(r.ok)
        self.assertEqual(r.code, "E_TRUST")

    def test_openssl_needs_keyring(self):
        os.environ[V.ENV_ALLOW_OPENSSL] = "1"
        with self.assertRaises(V.VerifyError):
            V.get_verifier("openssl")


@unittest.skipUnless(HAVE_SSL, "openssl CLI not available")
class ArchiveTests(OpenSSLTests):
    def va(self, **kw):
        return V.verify_archive(self.target, T.sha256_file(self.target), **kw)

    def test_signed_ok(self):
        ok, code, msg, lvl = self.va(level="signed", verifier=self.v())
        self.assertTrue(ok, msg)
        self.assertEqual((code, lvl), (None, "signed"))

    def test_strict_pinned_ok_and_wrong_pin(self):
        self.assertTrue(self.va(level="strict", verifier=self.v(), keys=[self.kid])[0])
        ok, code, _, _ = self.va(level="strict", verifier=self.v(), keys=["00" * 32])
        self.assertFalse(ok)
        self.assertEqual(code, "E_TRUST")

    def test_stub_fails_closed_when_sig_present(self):
        ok, code, _, _ = self.va(level="signed")
        self.assertFalse(ok)
        self.assertEqual(code, "E_VERIFY")

    def test_hash_mismatch_always_fails(self):
        for kw in ({"level": "hash-only"}, {"level": "signed"}, {"no_verify": True}):
            ok, code, _, _ = V.verify_archive(self.target, "0" * 64, **kw)
            self.assertFalse(ok)
            self.assertEqual(code, "E_VERIFY")

    def test_size_mismatch(self):
        ok, code, _, _ = self.va(level="hash-only", size=1)
        self.assertEqual((ok, code), (False, "E_VERIFY"))

    def test_hash_only_and_no_verify_levels(self):
        self.assertEqual(self.va(level="hash-only")[3], "hash-only")
        r = self.va(level="strict", no_verify=True)
        self.assertTrue(r[0])
        self.assertEqual(r[3], "hash-only")

    def test_strict_requires_sig(self):
        t = os.path.join(self.d, "unsigned.axpkg")
        with open(t, "wb") as f:
            f.write(b"abc")
        ok, code, _, _ = V.verify_archive(t, T.sha256_file(t), level="strict", keys=[self.kid])
        self.assertEqual((ok, code), (False, "E_TRUST"))
        self.assertTrue(V.verify_archive(t, T.sha256_file(t), level="signed")[0])

    def test_unsigned_package_at_signed_default_and_opt_in(self):
        t = os.path.join(self.d, "u2.axpkg")
        with open(t, "wb") as f:
            f.write(b"abc")
        h = T.sha256_file(t)
        self.assertTrue(V.verify_archive(t, h, level="signed")[0])
        ok, code, _, _ = V.verify_archive(t, h, level="signed", require_sig=True)
        self.assertEqual((ok, code), (False, "E_TRUST"))
        self.assertTrue(V.verify_archive(t, h, level="hash-only", require_sig=True)[0])
        # wrong hash from the index is never accepted without a signature
        self.assertEqual(V.verify_archive(t, "0" * 64, level="signed")[1], "E_VERIFY")
        with self.assertRaises(V.Refused):
            V.RepoVerifier(level="signed", require_package_sig=True).verify(t, "package", h)
        self.assertIsNone(V.RepoVerifier(level="signed").verify(t, "package", h))

    def test_no_verify_keeps_revocation(self):
        d = os.path.join(self.d, "rk2")
        ring = T.Keyring(d)
        ring.add_trusted(self.pub, "t", "repo")
        ring.revoke(self.kid, "test")
        ok, code, _, _ = self.va(level="signed", no_verify=True, keyring=ring)
        self.assertEqual((ok, code), (False, "E_TRUST"))

    def test_unknown_level(self):
        self.assertFalse(self.va(level="loose")[0])


@unittest.skipUnless(HAVE_SSL, "openssl CLI not available")
class IndexTests(OpenSSLTests):
    def mk(self, name, serial=5, expires="2099-01-01T00:00:00Z", sign=True, tamper_index=False):
        d = os.path.join(self.d, name)
        os.makedirs(d, exist_ok=True)
        ip, mp = os.path.join(d, "INDEX"), os.path.join(d, "INDEX.meta")
        with open(ip, "wb") as f:
            f.write(b"Index-Format: 1\n")
        meta = "Serial: %d\nExpires: %s\nINDEX-SHA256: %s\n" % (serial, expires, T.sha256_file(ip))
        with open(mp, "w") as f:
            f.write(meta)
        if sign:
            T.sign_file(ip, self.priv)
            T.sign_file(mp, self.priv)
        if tamper_index:
            with open(ip, "ab") as f:
                f.write(b"x")
        return ip, mp

    def vi(self, ip, mp, **kw):
        kw.setdefault("verifier", self.v())
        return V.verify_index(ip, mp, **kw)

    def test_good(self):
        ip, mp = self.mk("good")
        r = self.vi(ip, mp)
        self.assertTrue(r.ok, r)
        self.assertEqual((r.serial, r.signer), (5, self.kid))

    def test_stub_fails_closed(self):
        ip, mp = self.mk("stub")
        r = V.verify_index(ip, mp)
        self.assertFalse(r.ok)
        self.assertEqual(r.code, "E_VERIFY")

    def test_missing_sig_is_trust_error(self):
        ip, mp = self.mk("nosig", sign=False)
        r = self.vi(ip, mp)
        self.assertEqual((r.ok, r.code), (False, "E_TRUST"))

    def test_index_tampered_after_signing(self):
        ip, mp = self.mk("tam", tamper_index=True)
        r = self.vi(ip, mp)
        self.assertEqual((r.ok, r.code), (False, "E_VERIFY"))

    def test_serial_rollback(self):
        ip, mp = self.mk("roll", serial=3)
        r = self.vi(ip, mp, stored_serial=4)
        self.assertEqual((r.ok, r.code), (False, "E_TRUST"))
        self.assertTrue(self.vi(ip, mp, stored_serial=4, allow_rollback=True).ok)
        self.assertTrue(self.vi(ip, mp, stored_serial=3).ok)

    def test_expired_warn_and_fail(self):
        ip, mp = self.mk("exp", expires="2000-01-01T00:00:00Z")
        r = self.vi(ip, mp)
        self.assertTrue(r.ok)
        self.assertEqual(len(r.warnings), 1)
        r = self.vi(ip, mp, on_expired="fail")
        self.assertEqual((r.ok, r.code), (False, "E_TRUST"))

    def test_hash_only_skips_signatures_not_binding(self):
        ip, mp = self.mk("ho", sign=False)
        r = V.verify_index(ip, mp, level="hash-only")
        self.assertTrue(r.ok, r)
        self.assertEqual(r.level_used, "hash-only")
        ip, mp = self.mk("ho2", sign=False, tamper_index=True)
        self.assertEqual(V.verify_index(ip, mp, level="hash-only").code, "E_VERIFY")

    def test_strict_pins(self):
        ip, mp = self.mk("st")
        self.assertTrue(self.vi(ip, mp, level="strict", keys=[self.kid]).ok)
        self.assertEqual(self.vi(ip, mp, level="strict", keys=["00" * 32]).code, "E_TRUST")
        self.assertEqual(self.vi(ip, mp, level="strict").code, "E_TRUST")

    def mk_with_pkg(self, name, tamper_index=False, sign=True):
        d = os.path.join(self.d, name)
        os.makedirs(d, exist_ok=True)
        pkg = os.path.join(d, "p-1.0-1-x86_64.axpkg")
        with open(pkg, "wb") as f:
            f.write(b"payload-bytes")
        ip, mp = os.path.join(d, "INDEX"), os.path.join(d, "INDEX.meta")
        with open(ip, "w") as f:
            f.write("Index-Format: 1\n\nName: p\nFilename: %s\nSize: %d\nSHA256: %s\n"
                    % (os.path.basename(pkg), os.path.getsize(pkg), T.sha256_file(pkg)))
        with open(mp, "w") as f:
            f.write("Serial: 1\nExpires: 2099-01-01T00:00:00Z\nINDEX-SHA256: %s\n" % T.sha256_file(ip))
        if sign:
            T.sign_file(ip, self.priv)
            T.sign_file(mp, self.priv)
        if tamper_index:
            with open(ip, "a") as f:
                f.write("\nFilename: evil\nSize: 1\nSHA256: " + "a" * 64 + "\n")
        return pkg, ip, mp

    def test_hash_comes_only_from_accepted_index(self):
        pkg, ip, mp = self.mk_with_pkg("fromidx")
        r = self.vi(ip, mp)
        self.assertTrue(r.ok, r)
        ok, code, msg, _ = V.verify_package_from_index(pkg, r, level="signed")
        self.assertTrue(ok, msg)
        self.assertEqual(r.package_entry(os.path.basename(pkg))[1], os.path.getsize(pkg))

    def test_unlisted_file_refused(self):
        pkg, ip, mp = self.mk_with_pkg("unlisted")
        r = self.vi(ip, mp)
        other = os.path.join(os.path.dirname(pkg), "other-1.0-1-x86_64.axpkg")
        with open(other, "wb") as f:
            f.write(b"x")
        ok, code, _, _ = V.verify_package_from_index(other, r)
        self.assertEqual((ok, code), (False, "E_TRUST"))

    def test_rejected_index_yields_no_hashes(self):
        # tampered INDEX (binding fails), stub verifier, missing sigs: none may give entries
        pkg, ip, mp = self.mk_with_pkg("rej1", tamper_index=True)
        r = self.vi(ip, mp)
        self.assertFalse(r.ok)
        with self.assertRaises(V.Refused):
            r.package_entry(os.path.basename(pkg))
        self.assertFalse(V.verify_package_from_index(pkg, r)[0])
        pkg, ip, mp = self.mk_with_pkg("rej2")
        r = V.verify_index(ip, mp)  # stub: fails closed
        self.assertFalse(r.ok)
        self.assertFalse(V.verify_package_from_index(pkg, r)[0])
        pkg, ip, mp = self.mk_with_pkg("rej3", sign=False)
        r = self.vi(ip, mp)
        self.assertFalse(r.ok)
        with self.assertRaises(V.Refused):
            r.package_entry(os.path.basename(pkg))

    def test_any_arch_filename_prefix(self):
        pkg, ip, mp = self.mk_with_pkg("anyarch")
        with open(ip) as f:
            txt = f.read()
        txt = txt.replace("Filename: " + os.path.basename(pkg), "Filename: ../any/" + os.path.basename(pkg))
        with open(ip, "w") as f:
            f.write(txt)
        with open(mp, "w") as f:
            f.write("Serial: 1\nExpires: 2099-01-01T00:00:00Z\nINDEX-SHA256: %s\n" % T.sha256_file(ip))
        T.sign_file(ip, self.priv)
        T.sign_file(mp, self.priv)
        r = self.vi(ip, mp)
        self.assertTrue(r.ok, r)
        self.assertTrue(V.verify_package_from_index(pkg, r, level="hash-only")[0])
        self.assertTrue(V.verify_package_from_index(pkg, r, filename="../any/" + os.path.basename(pkg), level="hash-only")[0])
        ok, code, _, _ = V.verify_package_from_index(pkg, r, filename="../any/other", level="hash-only")
        self.assertEqual((ok, code), (False, "E_TRUST"))
        # a different base name never matches through the prefix fallback
        other = os.path.join(os.path.dirname(pkg), "zzz-1.0-1-any.axpkg")
        with open(other, "wb") as f:
            f.write(b"payload-bytes")
        self.assertEqual(V.verify_package_from_index(other, r, level="hash-only")[1], "E_TRUST")

    def test_package_not_matching_indexed_hash_refused(self):
        pkg, ip, mp = self.mk_with_pkg("badpkg")
        r = self.vi(ip, mp)
        with open(pkg, "ab") as f:
            f.write(b"!")
        ok, code, _, _ = V.verify_package_from_index(pkg, r, level="hash-only")
        self.assertEqual((ok, code), (False, "E_VERIFY"))

    def test_unknown_level(self):
        ip, mp = self.mk("ul")
        self.assertFalse(V.verify_index(ip, mp, level="x").ok)


@unittest.skipUnless(HAVE_SSL, "openssl CLI not available")
class RepoVerifierTests(OpenSSLTests):
    def rv(self, **kw):
        kw.setdefault("verifier", self.v())
        kw.setdefault("keyring", self.ring)
        return V.RepoVerifier(**kw)

    def test_package_signed(self):
        self.assertEqual(self.rv().verify(self.target, "package", T.sha256_file(self.target)), self.kid)

    def test_file_kinds_signed(self):
        t = os.path.join(self.d, "INDEX")
        with open(t, "wb") as f:
            f.write(b"i\n")
        T.sign_file(t, self.priv)
        for k in ("index", "meta", "revoked"):
            self.assertEqual(self.rv().verify(t, k, T.sha256_file(t), 2), self.kid)

    def test_refusals(self):
        t = os.path.join(self.d, "INDEX")
        with self.assertRaises(V.Refused) as c:
            self.rv().verify(t, "index", "0" * 64)
        self.assertEqual(c.exception.code, "E_VERIFY")
        u = os.path.join(self.d, "unsigned")
        with open(u, "wb") as f:
            f.write(b"u")
        with self.assertRaises(V.Refused) as c:
            self.rv().verify(u, "meta")
        self.assertEqual(c.exception.code, "E_TRUST")
        with self.assertRaises(V.Refused):
            self.rv().verify(u, "bogus")

    def test_revoked_ignores_pins_others_do_not(self):
        t = os.path.join(self.d, "REVOKED")
        with open(t, "wb") as f:
            f.write(b"axrevoked 1\n")
        T.sign_file(t, self.priv)
        other = ["00" * 32]
        self.assertEqual(self.rv(level="strict", keys=other).verify(t, "revoked"), self.kid)
        self.assertEqual(self.rv(level="strict", keys=None).verify(t, "revoked"), self.kid)
        with self.assertRaises(V.Refused) as c:
            self.rv(level="strict", keys=other).verify(t, "index")
        self.assertEqual(c.exception.code, "E_TRUST")

    def test_revoked_still_needs_trusted_signer(self):
        t = os.path.join(self.d, "REVOKED")
        empty = T.Keyring(os.path.join(self.d, "emptyk2"))
        with self.assertRaises(V.Refused) as c:
            V.RepoVerifier(level="strict", keys=["00" * 32], verifier=self.v_with(empty), keyring=empty).verify(t, "revoked")
        self.assertEqual(c.exception.code, "E_TRUST")

    def v_with(self, ring):
        os.environ[V.ENV_ALLOW_OPENSSL] = "1"
        return V.get_verifier("openssl", keyring=ring)

    def test_default_verifier_fails_closed(self):
        with self.assertRaises(V.Refused):
            V.RepoVerifier().verify(self.target, "package", T.sha256_file(self.target))

    def test_hash_only_returns_none(self):
        self.assertIsNone(V.RepoVerifier(level="hash-only").verify(self.target, "package", T.sha256_file(self.target)))

    def test_role(self):
        self.assertEqual(self.rv().role(self.kid), "repo")
        self.assertIsNone(V.RepoVerifier().role(self.kid))


if __name__ == "__main__":
    unittest.main()
