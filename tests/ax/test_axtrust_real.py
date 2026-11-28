# SPDX-License-Identifier: MIT
"""Tests for tools/ax/axtrust.py (W04, 86c34107) against docs/ax/TRUST.md draft 4.
Host-tested. Needs the openssl CLI (skipped cleanly if missing). Throwaway keys
live in a temp dir under ~/.cache/axiovarn/scratch. axtrust_ref.py is used only
as an independent cross-check of the signature format.
Run: python3 -m unittest tests/ax/test_axtrust_real.py
"""
import base64
import calendar
import os
import shutil
import stat
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools", "ax"))
import axtrust_ref as REF  # noqa: E402
import axtrust as A  # noqa: E402


def epoch(s):
    return calendar.timegm(time.strptime(s, "%Y-%m-%dT%H:%M:%SZ"))


NOW = epoch("2026-11-28T12:00:00Z")


@unittest.skipUnless(REF.have_openssl(), "openssl CLI not available")
class TrustRealTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cache = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
        os.makedirs(cache, exist_ok=True)
        cls._td = tempfile.TemporaryDirectory(dir=cache)
        cls.keydir = cls._td.name
        cls.k = {}
        for n in ("root", "repo", "other", "third"):
            priv = os.path.join(cls.keydir, n + ".pem")
            pub = os.path.join(cls.keydir, n + ".pub")
            kid = A.generate_key(priv)
            A.export_public(priv, pub)
            cls.k[n] = (priv, pub, kid)

    @classmethod
    def tearDownClass(cls):
        cls._td.cleanup()

    def setUp(self):
        self.d = tempfile.mkdtemp(dir=self.keydir)
        self.ring = A.Keyring(os.path.join(self.d, "keys"))
        self.ring.add_trusted(self.k["root"][1], "root", "root", created="2026-01-01T00:00:00Z")
        self.ring.add_trusted(self.k["repo"][1], "repo", "repo")
        self.pkg = os.path.join(self.d, "foo-1.0-1-x86_64.axpkg")
        with open(self.pkg, "wb") as f:
            f.write(os.urandom(3000))

    def kid(self, n):
        return self.k[n][2]

    def sign(self, path=None, who="repo"):
        return A.sign_file(path or self.pkg, self.k[who][0])

    def assertCode(self, code, fn, *a, **kw):
        with self.assertRaises(A.TrustError) as cm:
            fn(*a, **kw)
        self.assertEqual(cm.exception.code, code, str(cm.exception))
        return cm.exception

    def rewrite_sig(self, fn, path=None):
        sp = (path or self.pkg) + ".sig"
        with open(sp, "rb") as f:
            raw = f.read()
        with open(sp, "wb") as f:
            f.write(fn(raw))

    # ---- keys ----
    def test_generate_key_is_private_0600_and_keyid_is_sha256_of_raw(self):
        mode = stat.S_IMODE(os.stat(self.k["repo"][0]).st_mode)
        self.assertEqual(mode, 0o600)
        self.assertEqual(self.kid("repo"), REF.keyid(self.k["repo"][1]))

    def test_add_trusted_validates_role_and_expiry(self):
        self.assertCode("E_TRUST", self.ring.add_trusted, self.k["other"][1], "o", "wizard")
        with self.assertRaises(Exception):
            self.ring.add_trusted(self.k["other"][1], "o", "repo", expires="tomorrow")

    def test_keyring_lists_and_meta(self):
        self.assertEqual(self.ring.keys(), sorted([self.kid("root"), self.kid("repo")]))
        self.assertEqual(self.ring.role(self.kid("root")), "root")
        self.assertEqual(self.ring.role(self.kid("third")), None)

    # ---- sign / verify matrix ----
    def test_good_signature_and_reference_crosscheck(self):
        self.assertEqual(self.sign(), self.kid("repo"))
        self.assertEqual(A.verify_file(self.pkg, keyring=self.ring, now=NOW), self.kid("repo"))
        with open(self.pkg + ".sig") as f:
            REF.verify(f.read(), self.pkg, {self.kid("repo"): self.k["repo"][1]}, set(), self.d)

    def test_reference_signature_accepted_by_tool(self):
        text = REF.sign(self.pkg, self.k["repo"][0], self.k["repo"][1], self.d)
        with open(self.pkg + ".sig", "w") as f:
            f.write(text)
        self.assertEqual(A.verify_file(self.pkg, keyring=self.ring), self.kid("repo"))

    def test_explicit_pubkey_without_keyring(self):
        self.sign()
        self.assertEqual(A.verify_file(self.pkg, pubkey=self.k["repo"][1]), self.kid("repo"))

    def test_no_keyring_or_key_is_error_not_skip(self):
        self.sign()
        self.assertCode("E_TRUST", A.verify_file, self.pkg)

    def test_missing_sig_file(self):
        self.assertCode("E_TRUST", A.verify_file, self.pkg, keyring=self.ring)

    def test_tampered_content_same_size(self):
        self.sign()
        with open(self.pkg, "rb") as f:
            b = bytearray(f.read())
        b[10] ^= 1
        with open(self.pkg, "wb") as f:
            f.write(bytes(b))
        e = self.assertCode("E_VERIFY", A.verify_file, self.pkg, keyring=self.ring)
        self.assertIn("sha256", str(e))

    def test_size_mismatch(self):
        self.sign()
        with open(self.pkg, "ab") as f:
            f.write(b"x")
        e = self.assertCode("E_VERIFY", A.verify_file, self.pkg, keyring=self.ring)
        self.assertIn("size", str(e))

    def test_sig_for_other_file_name(self):
        self.sign()
        other = os.path.join(self.d, "bar-1.0-1-x86_64.axpkg")
        shutil.copy(self.pkg, other)
        shutil.copy(self.pkg + ".sig", other + ".sig")
        self.assertCode("E_VERIFY", A.verify_file, other, keyring=self.ring)

    def test_forged_statement_fails_signature(self):
        self.sign()
        with open(self.pkg, "ab") as f:
            f.write(b"more")
        import hashlib
        with open(self.pkg, "rb") as f:
            data = f.read()
        def forge(raw):
            lines = raw.decode().split("\n")
            lines[2] = "size: %d" % len(data)
            lines[3] = "sha256: " + hashlib.sha256(data).hexdigest()
            return "\n".join(lines).encode()
        self.rewrite_sig(forge)
        e = self.assertCode("E_VERIFY", A.verify_file, self.pkg, keyring=self.ring)
        self.assertIn("does not verify", str(e))

    def test_wrong_key_claiming_other_keyid(self):
        self.sign(who="other")
        self.ring.add_trusted(self.k["other"][1], "other", "repo")
        # re-sign with 'other' key but claim the repo key id
        text = REF.sign(self.pkg, self.k["other"][0], self.k["other"][1], self.d, signer=self.kid("repo"))
        with open(self.pkg + ".sig", "w") as f:
            f.write(text)
        self.assertCode("E_VERIFY", A.verify_file, self.pkg, keyring=self.ring)

    def test_unknown_signer(self):
        self.sign(who="third")
        e = self.assertCode("E_TRUST", A.verify_file, self.pkg, keyring=self.ring)
        self.assertIn("not in keyring", str(e))

    def test_key_file_renamed_to_another_keyid(self):
        self.sign(who="repo")
        # put the third key's file under the repo key id: signer id matches the name but not the key
        shutil.copy(self.k["third"][1], os.path.join(self.ring.trusted, self.kid("repo") + ".pub"))
        e = self.assertCode("E_TRUST", A.verify_file, self.pkg, keyring=self.ring)
        self.assertIn("different key", str(e))

    def test_pubkey_not_matching_signer(self):
        self.sign(who="repo")
        self.assertCode("E_TRUST", A.verify_file, self.pkg, pubkey=self.k["third"][1])

    # ---- malformed .sig ----
    def test_malformed_sig_variants_all_e_verify(self):
        self.sign()
        with open(self.pkg + ".sig", "rb") as f:
            good = f.read()
        head = good.rsplit(b"signature: ", 1)[0]
        b64 = lambda n: base64.b64encode(b"\0" * n)
        cases = {
            "bad base64": head + b"signature: !!!\n",
            "truncated": good[:-10] + b"\n",
            "63 bytes": head + b"signature: " + b64(63) + b"\n",
            "65 bytes": head + b"signature: " + b64(65) + b"\n",
            "no signature line": head,
            "no final newline": good.rstrip(b"\n"),
            "version": good.replace(b"axsig 1", b"axsig 2", 1),
            "crlf": good.replace(b"\n", b"\r\n"),
            "signer not hex": good.replace(self.kid("repo").encode(), b"../../etc/passwd" + b"0" * 48),
            "upper signer": good.replace(self.kid("repo").encode(), self.kid("repo").upper().encode()),
            "size not canonical": good.replace(b"size: 3000", b"size: 03000"),
            "extra field": head + b"extra: 1\nsignature: " + b64(64) + b"\n",
            "missing field": good.replace(b"size: 3000\n", b""),
            "field order": good.replace(b"file: ", b"xfile: ", 1),
            "text after signature": good + b"junk\n",
            "not utf8": b"\xff\xfe" + good,
            "empty": b"",
        }
        for name, raw in cases.items():
            with open(self.pkg + ".sig", "wb") as f:
                f.write(raw)
            with self.assertRaises(A.TrustError, msg=name) as cm:
                A.verify_file(self.pkg, keyring=self.ring)
            self.assertEqual(cm.exception.code, "E_VERIFY", name)

    def test_oversized_sig_file_rejected(self):
        self.sign()
        with open(self.pkg + ".sig", "ab") as f:
            f.write(b"#" * 10000)
        self.assertCode("E_VERIFY", A.verify_file, self.pkg, keyring=self.ring)

    # ---- keyring state: expiry, revocation, pins ----
    def test_expired_key_rejected_and_boundary(self):
        self.ring.add_trusted(self.k["other"][1], "o", "repo", expires="2026-11-28T12:00:00Z")
        self.sign(who="other")
        self.assertEqual(A.verify_file(self.pkg, keyring=self.ring, now=NOW - 1), self.kid("other"))
        self.assertCode("E_TRUST", A.verify_file, self.pkg, keyring=self.ring, now=NOW + 1)

    def test_revoked_key_wins_over_trusted(self):
        self.sign()
        self.ring.revoke(self.kid("repo"), "test")
        e = self.assertCode("E_TRUST", A.verify_file, self.pkg, keyring=self.ring)
        self.assertIn("revoked", str(e))

    def test_revoked_beats_explicit_pubkey_when_keyring_given(self):
        self.sign()
        self.ring.revoke(self.kid("repo"))
        self.assertCode("E_TRUST", A.verify_file, self.pkg, keyring=self.ring, pubkey=self.k["repo"][1])

    def test_unrevoke_restores(self):
        self.sign()
        self.ring.revoke(self.kid("repo"))
        self.ring.unrevoke(self.kid("repo"))
        self.ring.unrevoke(self.kid("repo"))  # idempotent
        A.verify_file(self.pkg, keyring=self.ring)

    def test_revoke_rejects_bad_keyid(self):
        for bad in ("short", "../x", self.kid("repo").upper()):
            self.assertCode("E_TRUST", self.ring.revoke, bad)

    def test_pinned_keys(self):
        self.sign()
        A.verify_file(self.pkg, keyring=self.ring, allowed=[self.kid("repo")])
        e = self.assertCode("E_TRUST", A.verify_file, self.pkg, keyring=self.ring, allowed=[self.kid("root")])
        self.assertIn("pinned", str(e))

    # ---- policy / trust levels ----
    def test_policy_construction(self):
        self.assertCode("E_TRUST", A.Policy, "lax")
        self.assertCode("E_TRUST", A.Policy, "strict")
        self.assertCode("E_TRUST", A.Policy, "strict", keys=[])
        self.assertCode("E_TRUST", A.Policy, "hash-only")
        self.assertCode("E_TRUST", A.Policy, "signed", on_expired="ignore")
        A.Policy("strict", keys=[self.kid("repo")])
        A.Policy("hash-only", allow_unsigned=True)
        self.assertEqual(A.Policy().level, "signed")
        self.assertEqual(A.Policy().on_expired, "warn")

    def sha(self):
        return REF.sha256_file(self.pkg), os.path.getsize(self.pkg)

    def test_strict_package_needs_signature_and_pin(self):
        sh, sz = self.sha()
        pol = A.Policy("strict", keys=[self.kid("repo")])
        self.assertCode("E_TRUST", A.check_package, self.pkg, pol, self.ring, sh, sz)
        self.sign()
        self.assertEqual(A.check_package(self.pkg, pol, self.ring, sh, sz), self.kid("repo"))
        self.sign(who="other")
        self.ring.add_trusted(self.k["other"][1], "o", "repo")
        self.assertCode("E_TRUST", A.check_package, self.pkg, pol, self.ring, sh, sz)

    def test_signed_package_unsigned_ok_but_present_signature_checked(self):
        sh, sz = self.sha()
        pol = A.Policy("signed")
        self.assertIsNone(A.check_package(self.pkg, pol, self.ring, sh, sz))
        self.sign()
        self.assertEqual(A.check_package(self.pkg, pol, self.ring, sh, sz), self.kid("repo"))
        self.rewrite_sig(lambda r: r.replace(b"sha256: ", b"sha256: 0", 1)[:0] + r[:-5] + b"AAAA\n")
        self.assertCode("E_VERIFY", A.check_package, self.pkg, pol, self.ring, sh, sz)

    def test_signed_package_with_unknown_signer_fails(self):
        sh, sz = self.sha()
        self.sign(who="third")
        self.assertCode("E_TRUST", A.check_package, self.pkg, A.Policy("signed"), self.ring, sh, sz)

    def test_hash_only_skips_signature_but_checks_sha_and_size(self):
        sh, sz = self.sha()
        pol = A.Policy("hash-only", allow_unsigned=True)
        self.assertIsNone(A.check_package(self.pkg, pol, self.ring, sh, sz))
        self.assertCode("E_VERIFY", A.check_package, self.pkg, pol, self.ring, "0" * 64, sz)
        self.assertCode("E_VERIFY", A.check_package, self.pkg, pol, self.ring, sh, sz + 1)

    def test_override_still_checks_sha256_and_size(self):
        sh, sz = self.sha()
        pol = A.Policy("strict", keys=[self.kid("repo")])
        self.assertIsNone(A.check_package(self.pkg, pol, self.ring, sh, sz, override=True))
        self.assertCode("E_VERIFY", A.check_package, self.pkg, pol, self.ring, "f" * 64, sz, override=True)
        self.assertCode("E_VERIFY", A.check_package, self.pkg, pol, self.ring, sh, sz - 1, override=True)

    def test_override_never_overrides_local_revocation(self):
        # TRUST.md 4.1: --no-verify never overrides a local revocation.
        sh, sz = self.sha()
        self.sign()
        self.ring.revoke(self.kid("repo"), "compromised")
        pol = A.Policy("signed")
        self.assertCode("E_TRUST", A.check_package, self.pkg, pol, self.ring, sh, sz, override=True)

    def test_index_file_levels(self):
        idx = os.path.join(self.d, "INDEX")
        with open(idx, "w") as f:
            f.write("Index-Format: 1\n")
        self.assertIsNone(A.check_index_file(idx, A.Policy("hash-only", allow_unsigned=True), self.ring))
        self.assertCode("E_TRUST", A.check_index_file, idx, A.Policy("signed"), self.ring)
        self.assertCode("E_TRUST", A.check_index_file, idx, A.Policy("strict", keys=[self.kid("repo")]), self.ring)
        self.sign(idx)
        self.assertEqual(A.check_index_file(idx, A.Policy("signed"), self.ring), self.kid("repo"))
        self.assertEqual(A.check_index_file(idx, A.Policy("strict", keys=[self.kid("repo")]), self.ring), self.kid("repo"))
        self.assertCode("E_TRUST", A.check_index_file, idx, A.Policy("strict", keys=[self.kid("root")]), self.ring)

    # ---- INDEX.meta: serial, expiry ----
    META = "Serial: 5\nExpires: 2026-12-28T00:00:00Z\nINDEX-SHA256: %s\n"

    def test_parse_meta_validation(self):
        self.assertEqual(A.parse_meta(self.META % ("0" * 64))["Serial"], "5")
        for bad in ("Expires: 2026-12-28T00:00:00Z\n", "Serial: 5\n", "Serial: x\nExpires: 2026-12-28T00:00:00Z\n",
                    "Serial: 5\nExpires: soon\n", "Serial: 5\nSerial: 6\nExpires: 2026-12-28T00:00:00Z\n",
                    "Serial: 5\nExpires: 2026-12-28T00:00:00Z\nRevoked-Serial: x\n"):
            with self.assertRaises(Exception, msg=bad):
                A.parse_meta(bad)

    def test_serial_rollback(self):
        m = A.parse_meta(self.META % ("0" * 64))
        self.assertEqual(A.check_meta(m, stored_serial=None, now=NOW), [])
        self.assertEqual(A.check_meta(m, stored_serial=5, now=NOW), [])
        self.assertEqual(A.check_meta(m, stored_serial=4, now=NOW), [])
        self.assertCode("E_TRUST", A.check_meta, m, stored_serial=6, now=NOW)
        self.assertEqual(A.check_meta(m, stored_serial=6, now=NOW, allow_rollback=True), [])

    def test_expiry_warn_and_fail(self):
        m = A.parse_meta(self.META % ("0" * 64))
        late = epoch("2027-01-01T00:00:00Z")
        w = A.check_meta(m, now=late)
        self.assertEqual(len(w), 1)
        self.assertIn("expired", w[0])
        self.assertCode("E_TRUST", A.check_meta, m, now=late, on_expired="fail")
        self.assertEqual(A.check_meta(m, now=NOW, on_expired="fail"), [])

    def test_index_hash_binding(self):
        idx = os.path.join(self.d, "INDEX")
        with open(idx, "w") as f:
            f.write("Index-Format: 1\n")
        good = A.parse_meta(self.META % REF.sha256_file(idx))
        A.check_index_hash(good, idx)
        self.assertCode("E_VERIFY", A.check_index_hash, A.parse_meta(self.META % ("0" * 64)), idx)
        with open(idx, "a") as f:
            f.write("x")
        self.assertCode("E_VERIFY", A.check_index_hash, good, idx)

    def test_need_revoked_fetch(self):
        m = A.parse_meta(self.META % ("0" * 64))
        self.assertFalse(A.need_revoked_fetch(m, None))
        m2 = A.parse_meta(self.META % ("0" * 64) + "Revoked-Serial: 3\n")
        self.assertTrue(A.need_revoked_fetch(m2, None))
        self.assertTrue(A.need_revoked_fetch(m2, 2))
        self.assertFalse(A.need_revoked_fetch(m2, 3))
        self.assertFalse(A.need_revoked_fetch(m2, 4))

    # ---- REVOKED list ----
    def revoked_file(self, signer, entries, serial=3, name="REVOKED"):
        p = os.path.join(self.d, name)
        lines = ["axrevoked 1", "Serial: %d" % serial, "Date: 2026-11-28T12:00:00Z", ""]
        lines += ["%s 2026-11-28 %s" % e for e in entries]
        with open(p, "w") as f:
            f.write("\n".join(lines) + "\n")
        self.sign(p, who=signer)
        return p

    def test_revoked_root_may_revoke_any_key(self):
        p = self.revoked_file("root", [(self.kid("third"), "stolen"), (self.kid("repo"), "x")])
        rv = A.load_revoked(p, self.ring, now=NOW)
        self.assertEqual(rv.serial, 3)
        self.assertEqual(sorted(rv.keyids()), sorted([self.kid("third"), self.kid("repo")]))
        self.assertEqual(sorted(A.apply_revoked(rv, self.ring)), sorted(rv.keyids()))
        self.assertEqual(A.apply_revoked(rv, self.ring), [])  # idempotent
        self.assertTrue(self.ring.is_revoked(self.kid("repo")))

    def test_revoked_non_root_may_only_revoke_itself(self):
        p = self.revoked_file("repo", [(self.kid("repo"), "self")])
        self.assertEqual(A.load_revoked(p, self.ring, now=NOW).keyids(), [self.kid("repo")])
        p = self.revoked_file("repo", [(self.kid("repo"), "self"), (self.kid("third"), "other")], name="REVOKED2")
        self.assertCode("E_TRUST", A.load_revoked, p, self.ring, now=NOW)
        p = self.revoked_file("repo", [(self.kid("root"), "attack on root")], name="REVOKED3")
        self.assertCode("E_TRUST", A.load_revoked, p, self.ring, now=NOW)

    def test_revoked_unsigned_or_untrusted_signer(self):
        p = os.path.join(self.d, "REVOKED")
        with open(p, "w") as f:
            f.write("axrevoked 1\nSerial: 1\nDate: 2026-11-28T12:00:00Z\n\n")
        self.assertCode("E_TRUST", A.load_revoked, p, self.ring)
        self.sign(p, who="third")
        self.assertCode("E_TRUST", A.load_revoked, p, self.ring)

    def test_revoked_serial_rollback(self):
        p = self.revoked_file("root", [], serial=2)
        self.assertCode("E_TRUST", A.load_revoked, p, self.ring, stored_serial=3, now=NOW)
        self.assertEqual(A.load_revoked(p, self.ring, stored_serial=2, now=NOW).serial, 2)

    def test_revoked_empty_list_is_valid(self):
        p = self.revoked_file("root", [])
        self.assertEqual(A.load_revoked(p, self.ring, now=NOW).entries, [])

    def test_parse_revoked_rejects_bad_input(self):
        k = self.kid("third")
        ok = "axrevoked 1\nSerial: 1\nDate: 2026-11-28T12:00:00Z\n\n%s 2026-11-28 why\n" % k
        self.assertEqual(A.parse_revoked(ok.encode()).keyids(), [k])
        bad = {
            "duplicate entry": ok + "%s 2026-11-28 again\n" % k,
            "crlf": ok.replace("\n", "\r\n"),
            "bad header": ok.replace("axrevoked 1", "axrevoked 2"),
            "no serial": ok.replace("Serial: 1\n", ""),
            "dup serial": ok.replace("Serial: 1\n", "Serial: 1\nSerial: 2\n"),
            "unknown line": ok + "garbage\n",
            "upper keyid": ok.replace(k, k.upper()),
            "short keyid": ok.replace(k, k[:60]),
            "bad entry date": ok.replace("2026-11-28 why", "yesterday why"),
            "no trailing newline": ok.rstrip("\n"),
            "no blank line": "axrevoked 1\nSerial: 1\nDate: 2026-11-28T12:00:00Z\n",
            "bad serial": ok.replace("Serial: 1", "Serial: -1"),
        }
        for name, text in bad.items():
            with self.assertRaises(A.TrustError, msg=name) as cm:
                A.parse_revoked(text.encode())
            self.assertEqual(cm.exception.code, "E_VERIFY", name)
        with self.assertRaises(A.TrustError):
            A.parse_revoked(b"\xff\xfe")

    # ---- reserved ax- prefix ----
    def test_reserved_prefix(self):
        k = self.kid("repo")
        crp = A.check_reserved_prefix
        self.assertIs(crp("foo", None, self.ring), False)
        self.assertIs(crp("ax", None, self.ring), False)   # no dash: not reserved
        self.assertIs(crp("xax-thing", k, self.ring), False)
        self.assertCode("E_TRUST", crp, "ax-core", None, self.ring)
        self.assertCode("E_TRUST", crp, "ax-core", k, self.ring)
        self.assertCode("E_TRUST", crp, "ax-core", self.kid("third"), self.ring)  # unknown key
        # an official key: only set by the keyring package (writes 'official: yes' to .meta)
        with open(os.path.join(self.ring.trusted, k + ".meta"), "a") as f:
            f.write("official: yes\n")
        self.assertTrue(A.is_official_signer(self.ring, k))
        self.assertIs(crp("ax-core", k, self.ring), False)
        self.assertCode("E_TRUST", crp, "ax-core", self.kid("root"), self.ring)

    def test_reserved_prefix_override_reports_when_needed(self):
        crp = A.check_reserved_prefix
        self.assertIs(crp("ax-core", None, self.ring, override=True), True)
        self.assertIs(crp("ax-core", self.kid("repo"), self.ring, override=True), True)
        self.assertIs(crp("foo", None, self.ring, override=True), False)  # not needed: caller need not warn
        k = self.kid("repo")
        with open(os.path.join(self.ring.trusted, k + ".meta"), "a") as f:
            f.write("official: yes\n")
        self.assertIs(crp("ax-core", k, self.ring, override=True), False)

    def test_import_never_marks_key_official(self):
        self.assertFalse(A.is_official_signer(self.ring, self.kid("root")))
        self.assertFalse(A.is_official_signer(self.ring, self.kid("third")))


if __name__ == "__main__":
    unittest.main()
