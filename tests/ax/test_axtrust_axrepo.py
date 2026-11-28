# SPDX-License-Identifier: MIT
"""Trust tests against the real tools/ax/axrepo.py signing (W11, e8d2f93a):
sign_file, verify_sig and the `sign` / `verify --pubkey/--keyring/--require-sig` CLI.
Host-tested. Throwaway keys and packages are created under ~/.cache/axiovarn/scratch.
Cross-checks axrepo against the independent reference in axtrust_ref.py.
Run: python3 -m unittest tests/ax/test_axtrust_axrepo.py
"""
import io
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools", "ax"))
import axtrust_ref as T  # noqa: E402
import axrepo  # noqa: E402

TOOL = os.path.join(ROOT, "tools", "ax", "axrepo.py")


def make_axpkg(path, name, version):
    info = ("Format: 1\nName: %s\nVersion: %s\nArch: x86_64\nSummary: test package\nLicense: MIT\n"
            "Maintainer: Test <test@example.invalid>\nBuildDate: 2026-11-28T00:00:00Z\nInstalledSize: 1\n"
            % (name, version)).encode()
    with tarfile.open(path, "w:xz") as tf:
        ti = tarfile.TarInfo("AXINFO")
        ti.size = len(info)
        tf.addfile(ti, io.BytesIO(info))


@unittest.skipUnless(T.have_openssl(), "openssl CLI not available")
class AxrepoSignTests(unittest.TestCase):
    IDX = ("--repo", "core", "--channel", "stable", "--arch", "x86_64")

    @classmethod
    def setUpClass(cls):
        cache = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
        os.makedirs(cache, exist_ok=True)
        cls._td = tempfile.TemporaryDirectory(dir=cache)
        cls.keys = cls._td.name
        cls.keyA = T.gen_key(cls.keys, "a")
        cls.keyB = T.gen_key(cls.keys, "b")
        cls.idA, cls.idB = T.keyid(cls.keyA[1]), T.keyid(cls.keyB[1])

    @classmethod
    def tearDownClass(cls):
        cls._td.cleanup()

    def setUp(self):
        self.repo = tempfile.mkdtemp(dir=self.keys)
        make_axpkg(os.path.join(self.repo, "foo-1.0-1-x86_64.axpkg"), "foo", "1.0-1")
        self.cli("index", self.repo, *self.IDX)
        # keyring layout per TRUST.md: <ring>/trusted/<keyid>.pub, <ring>/revoked/<keyid>.rev
        self.ring = os.path.join(self.keys, "ring")
        shutil.rmtree(self.ring, ignore_errors=True)
        os.makedirs(os.path.join(self.ring, "trusted"))
        os.makedirs(os.path.join(self.ring, "revoked"))
        shutil.copy(self.keyA[1], os.path.join(self.ring, "trusted", self.idA + ".pub"))

    def cli(self, *args):
        return subprocess.run([sys.executable, "-I", TOOL] + list(args),
                              capture_output=True, text=True, timeout=60)

    def sign(self, key=None):
        r = self.cli("sign", self.repo, "--key", (key or self.keyA)[0])
        self.assertEqual(r.returncode, 0, r.stderr)

    def p(self, n):
        return os.path.join(self.repo, n)

    # ---- sign_file / verify_sig ----
    def test_sign_returns_keyid_and_writes_sig_files(self):
        self.assertEqual(axrepo.sign_file(self.p("INDEX"), self.keyA[0]), self.idA)
        self.assertTrue(os.path.isfile(self.p("INDEX.sig")))

    def test_axrepo_signature_verifies_with_independent_reference(self):
        axrepo.sign_file(self.p("INDEX"), self.keyA[0])
        with open(self.p("INDEX.sig")) as f:
            text = f.read()
        T.verify(text, self.p("INDEX"), {self.idA: self.keyA[1]}, set(), self.keys)

    def test_reference_signature_verifies_in_axrepo(self):
        text = T.sign(self.p("INDEX"), self.keyA[0], self.keyA[1], self.keys)
        with open(self.p("INDEX.sig"), "w") as f:
            f.write(text)
        self.assertEqual(axrepo.verify_sig(self.p("INDEX"), pub_pem=self.keyA[1]), [])

    def test_good_signature_pubkey_and_keyring(self):
        axrepo.sign_file(self.p("INDEX"), self.keyA[0])
        self.assertEqual(axrepo.verify_sig(self.p("INDEX"), pub_pem=self.keyA[1]), [])
        self.assertEqual(axrepo.verify_sig(self.p("INDEX"), keys_dir=self.ring), [])

    def test_missing_signature(self):
        self.assertTrue(any("no signature" in x for x in axrepo.verify_sig(self.p("INDEX"), pub_pem=self.keyA[1])))

    def test_wrong_key(self):
        axrepo.sign_file(self.p("INDEX"), self.keyA[0])
        probs = axrepo.verify_sig(self.p("INDEX"), pub_pem=self.keyB[1])
        self.assertTrue(probs)

    def test_unknown_signer_not_in_keyring(self):
        axrepo.sign_file(self.p("INDEX"), self.keyB[0])
        probs = axrepo.verify_sig(self.p("INDEX"), keys_dir=self.ring)
        self.assertTrue(any("not in keyring" in x for x in probs))

    def test_tampered_file(self):
        axrepo.sign_file(self.p("INDEX"), self.keyA[0])
        with open(self.p("INDEX"), "ab") as f:
            f.write(b"\n")
        probs = axrepo.verify_sig(self.p("INDEX"), pub_pem=self.keyA[1])
        self.assertTrue(any("E_VERIFY" in x and "size" in x for x in probs), probs)

    def test_same_size_tamper_detected_by_hash(self):
        axrepo.sign_file(self.p("INDEX"), self.keyA[0])
        with open(self.p("INDEX"), "rb") as f:
            b = bytearray(f.read())
        b[-2] ^= 0x01
        with open(self.p("INDEX"), "wb") as f:
            f.write(bytes(b))
        probs = axrepo.verify_sig(self.p("INDEX"), pub_pem=self.keyA[1])
        self.assertTrue(any("sha256" in x for x in probs))

    def test_forged_statement_fails_signature(self):
        axrepo.sign_file(self.p("INDEX"), self.keyA[0])
        with open(self.p("INDEX"), "ab") as f:
            f.write(b"x")
        # attacker updates size/sha in the sig file but cannot re-sign
        import hashlib
        with open(self.p("INDEX"), "rb") as f:
            data = f.read()
        with open(self.p("INDEX.sig")) as f:
            s = f.read().split("\n")
        s[2] = "size: %d" % len(data)
        s[3] = "sha256: " + hashlib.sha256(data).hexdigest()
        with open(self.p("INDEX.sig"), "w") as f:
            f.write("\n".join(s))
        probs = axrepo.verify_sig(self.p("INDEX"), pub_pem=self.keyA[1])
        self.assertTrue(any("does not verify" in x for x in probs))

    def test_malformed_sig_files(self):
        axrepo.sign_file(self.p("INDEX"), self.keyA[0])
        with open(self.p("INDEX.sig")) as f:
            good = f.read()
        head = good.rsplit("signature: ", 1)[0]
        import base64
        cases = {
            "bad base64": head + "signature: !!!\n",
            "want 64": head + "signature: " + base64.b64encode(b"\0" * 63).decode() + "\n",
            "want 64 (long)": head + "signature: " + base64.b64encode(b"\0" * 65).decode() + "\n",
            "no signature line": head,
            "bad header": good.replace("axsig 1", "axsig 2", 1),
            "bad signer id": good.replace("signer: " + self.idA, "signer: ../../etc/x"),
        }
        for want, text in cases.items():
            with open(self.p("INDEX.sig"), "w") as f:
                f.write(text)
            probs = axrepo.verify_sig(self.p("INDEX"), pub_pem=self.keyA[1])
            self.assertTrue(any(want.split(" (")[0] in x for x in probs), (want, probs))

    def test_signature_for_other_file_name_rejected(self):
        axrepo.sign_file(self.p("INDEX"), self.keyA[0])
        os.replace(self.p("INDEX.sig"), self.p("INDEX.meta.sig"))
        probs = axrepo.verify_sig(self.p("INDEX.meta"), pub_pem=self.keyA[1])
        self.assertTrue(any("signs" in x for x in probs))

    def test_revoked_key_fails_even_if_trusted(self):
        axrepo.sign_file(self.p("INDEX"), self.keyA[0])
        self.assertEqual(axrepo.verify_sig(self.p("INDEX"), keys_dir=self.ring), [])
        with open(os.path.join(self.ring, "revoked", self.idA + ".rev"), "w") as f:
            f.write("revoked: test\n")
        probs = axrepo.verify_sig(self.p("INDEX"), keys_dir=self.ring)
        self.assertTrue(any("revoked" in x for x in probs), probs)

    def test_untrusted_key_in_wrong_directory_not_accepted(self):
        axrepo.sign_file(self.p("INDEX"), self.keyB[0])
        shutil.copy(self.keyB[1], os.path.join(self.ring, self.idB + ".pub"))  # not under trusted/
        probs = axrepo.verify_sig(self.p("INDEX"), keys_dir=self.ring)
        self.assertTrue(any("not in keyring" in x for x in probs))

    # ---- CLI ----
    def test_cli_verify_signed_repo_ok(self):
        self.sign()
        r = self.cli("verify", self.repo, "--keyring", self.ring, "--require-sig")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_cli_require_sig_unsigned_fails(self):
        r = self.cli("verify", self.repo, "--keyring", self.ring, "--require-sig")
        self.assertEqual(r.returncode, 1)
        self.assertIn("no signature", r.stdout)

    def test_cli_require_sig_without_key_fails(self):
        self.sign()
        r = self.cli("verify", self.repo, "--require-sig")
        self.assertEqual(r.returncode, 1)
        self.assertIn("needs --pubkey or --keyring", r.stdout)

    def test_cli_revoked_signer_fails(self):
        self.sign()
        with open(os.path.join(self.ring, "revoked", self.idA + ".rev"), "w") as f:
            f.write("revoked: test\n")
        r = self.cli("verify", self.repo, "--keyring", self.ring, "--require-sig")
        self.assertEqual(r.returncode, 1)
        self.assertIn("revoked", r.stdout)

    def test_cli_unsigned_ok_without_signature_flags(self):
        self.assertEqual(self.cli("verify", self.repo).returncode, 0)

    def test_cli_wrong_key_fails(self):
        self.sign(self.keyB)
        r = self.cli("verify", self.repo, "--pubkey", self.keyA[1])
        self.assertEqual(r.returncode, 1)

    def test_cli_tampered_package_fails_even_if_index_signed(self):
        self.sign()
        with open(self.p("foo-1.0-1-x86_64.axpkg"), "ab") as f:
            f.write(b"junk")
        r = self.cli("verify", self.repo, "--keyring", self.ring, "--require-sig")
        self.assertEqual(r.returncode, 1)
        self.assertIn("mismatch", r.stdout)

    def test_cli_tampered_meta_detected(self):
        self.sign()
        with open(self.p("INDEX.meta"), "a") as f:
            f.write("\n")
        r = self.cli("verify", self.repo, "--keyring", self.ring, "--require-sig")
        self.assertEqual(r.returncode, 1)

    def test_serial_rollback_refused(self):
        self.cli("index", self.repo, *self.IDX, "--serial", "5")
        import shutil
        prev = self.p("prev.meta")  # not a legal repo file name check is on dir listing; keep outside repo
        prev = os.path.join(self.keys, "prev.meta")
        shutil.copy(self.p("INDEX.meta"), prev)
        self.cli("index", self.repo, *self.IDX, "--serial", "4")
        r = self.cli("verify", self.repo, "--prev-meta", prev)
        self.assertEqual(r.returncode, 1)
        self.assertIn("lower than the stored", r.stdout)
        self.cli("index", self.repo, *self.IDX, "--serial", "5")
        r = self.cli("verify", self.repo, "--prev-meta", prev)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)


if __name__ == "__main__":
    unittest.main()
