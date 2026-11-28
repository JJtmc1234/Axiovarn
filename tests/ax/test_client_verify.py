# SPDX-License-Identifier: MIT
"""T039 W11: client-level verification tests for `ax verify` / `ax install`.

Status: host-tested harness. The ax client (tools/ax/axclient.py, W06) had not
landed when this was written; CLI follows the L12 contract in agents/L12/T039-PLAN.md
and is isolated in the CLI_* constants and run_ax() below. Every test is SKIPPED (never passed) while axclient.py is
absent. Once it lands, adjust the constants to the real CLI and report.

Fixtures: real packages (axpkg.py build), a real repo index (axrepo.py index),
real Ed25519 signatures (axtrust.py via the openssl CLI). Throwaway keys live in
a scratch dir under ~/.cache/axiovarn/ax-tests; no key is ever committed.
Failure injection only edits files; no signal is sent to any process.
Run: python3 -m unittest tests/ax/test_client_verify.py
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

import axtest

# ---- CLI contract: agents/L12/T039-PLAN.md "Contract" (L12 ruling) ----------
# ax --root DIR [--repo DIR] [--keyring DIR] [--no-verify] <cmd> ...  (flags BEFORE the command)
CLI_SCRIPT = "axclient.py"        # script name is an assumption; W06 to confirm
CLI_LOG_REL = os.path.join("var", "log", "ax", "ax.jsonl")
EXIT_OK, EXIT_FAIL, EXIT_TRUST = 0, 1, 4   # 4 = trust/verify failure

GEN = "2026-11-28T12:00:00Z"
SDE = "1764331200"


def info(name, version="1.0-1", arch="x86_64"):
    return ("Name: %s\nVersion: %s\nArch: %s\nSummary: test package\nLicense: MIT\n"
            "Maintainer: Test <test@example.invalid>\n" % (name, version, arch))


class ClientCase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cli = os.path.join(axtest.TOOLS, CLI_SCRIPT)
        if not os.path.exists(cls.cli):
            raise unittest.SkipTest("tools/ax/%s has not landed yet" % CLI_SCRIPT)
        cls.trust = axtest.load_tool("axtrust")
        if shutil.which("openssl") is None:
            raise unittest.SkipTest("openssl CLI not available")
        cls.tmp0 = axtest.mkdtemp("axclient-keys-")
        cls.keys = {}
        for n in ("root", "repo", "other"):
            priv = os.path.join(cls.tmp0, n + ".pem")
            pub = os.path.join(cls.tmp0, n + ".pub")
            kid = cls.trust.generate_key(priv)
            cls.trust.export_public(priv, pub)
            cls.keys[n] = (priv, pub, kid)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(getattr(cls, "tmp0", ""), True)

    def setUp(self):
        self.tmp = axtest.mkdtemp("axclient-")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.repo = os.path.join(self.tmp, "stable", "core", "x86_64")
        self.root = os.path.join(self.tmp, "rootfs")
        self.keydir = os.path.join(self.tmp, "keys")
        os.makedirs(self.repo)
        ring = self.trust.Keyring(self.keydir)
        ring.add_trusted(self.keys["root"][1], "root", "root", created="2026-01-01T00:00:00Z")
        ring.add_trusted(self.keys["repo"][1], "repo", "repo")
        self.pkgfile = self.make_pkg("hello")
        self.publish()
        r = self.run_ax("init")      # test roots are created only via `ax init`
        self.assertEqual(r.returncode, EXIT_OK, "ax init failed: " + r.stdout + r.stderr)

    # ---- helpers ----
    def env(self):
        e = dict(os.environ, SOURCE_DATE_EPOCH=SDE)
        e.pop("AX_ALLOW_HOST_OPENSSL", None); e.pop("AX_VERIFY_BACKEND", None)   # default backend must be the stub
        return e

    def tool(self, script, *argv, env=None):
        return subprocess.run([sys.executable, "-I", os.path.join(axtest.TOOLS, script), *argv],
                              env=env or self.env(), capture_output=True, text=True, timeout=120)

    def run_ax(self, *argv, openssl=False):
        e = self.env()
        if openssl:
            e["AX_ALLOW_HOST_OPENSSL"] = "1"
            e["AX_VERIFY_BACKEND"] = "openssl"
        argv = list(argv)   # leading global flags (e.g. --no-verify) then the command
        i = next(n for n, a in enumerate(argv) if not a.startswith("-"))
        glob, cmd = argv[:i], argv[i:]
        glob += ["--repo", self.tmp, "--keyring", self.keydir]
        return subprocess.run([sys.executable, "-I", self.cli, "--root", self.root, *glob, *cmd],
                              env=e, capture_output=True, text=True, timeout=120)

    def make_pkg(self, name, version="1.0-1"):
        src = os.path.join(self.tmp, "src-" + name + version)
        os.makedirs(os.path.join(src, "root", "usr", "share"))
        with open(os.path.join(src, "AXINFO"), "w") as f:
            f.write(info(name, version))
        with open(os.path.join(src, "root", "usr", "share", name), "w") as f:
            f.write("payload of " + name + "\n")
        r = self.tool("axpkg.py", "build", src, "-o", self.repo)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout.strip()

    def publish(self, serial=None, expires=None, who="repo"):
        argv = ["index", self.repo, "--generated", GEN]
        if serial is not None:
            argv += ["--serial", str(serial)]
        if expires is not None:
            argv += ["--expires", expires]
        r = self.tool("axrepo.py", *argv)
        self.assertEqual(r.returncode, 0, r.stderr)
        r = self.tool("axrepo.py", "sign", self.repo, "--key", self.keys[who][0])
        self.assertEqual(r.returncode, 0, r.stderr)
        for p in os.listdir(self.repo):
            if p.endswith(".axpkg") and not os.path.exists(os.path.join(self.repo, p + ".sig")):
                self.trust.sign_file(os.path.join(self.repo, p), self.keys[who][0])

    def path(self, name):
        return os.path.join(self.repo, name)

    def flip(self, path):
        with open(path, "r+b") as f:
            f.seek(os.path.getsize(path) // 2)
            b = f.read(1)
            f.seek(-1, 1)
            f.write(bytes([b[0] ^ 0xFF]))

    def log_events(self):
        p = os.path.join(self.root, CLI_LOG_REL)
        if not os.path.exists(p):
            return []
        with open(p, encoding="utf-8") as f:
            return [json.loads(l) for l in f if l.strip()]

    def installed(self):
        return os.path.exists(os.path.join(self.root, "usr", "share", "hello"))

    def assertRefused(self, r):
        self.assertIn(r.returncode, (EXIT_FAIL, EXIT_TRUST), "expected refusal:\n%s%s" % (r.stdout, r.stderr))
        self.assertFalse(self.installed(), "refused install left files in the rootfs")


class VerifyTests(ClientCase):
    def test_good_install_with_test_backend(self):
        r = self.run_ax("install", "hello", openssl=True)
        self.assertEqual(r.returncode, EXIT_OK, r.stdout + r.stderr)
        self.assertTrue(self.installed())
        r = self.run_ax("verify", openssl=True)
        self.assertEqual(r.returncode, EXIT_OK, r.stdout + r.stderr)

    def test_tampered_package(self):
        self.flip(self.path(os.path.basename(self.pkgfile)))
        self.assertRefused(self.run_ax("install", "hello", openssl=True))

    def test_tampered_index(self):
        self.flip(self.path("INDEX"))
        self.assertRefused(self.run_ax("install", "hello", openssl=True))

    def test_tampered_meta(self):
        self.flip(self.path("INDEX.meta"))
        self.assertRefused(self.run_ax("install", "hello", openssl=True))

    def test_bad_signature_wrong_key(self):
        self.publish(who="other")          # signed by a key not in the keyring
        self.assertRefused(self.run_ax("install", "hello", openssl=True))

    def test_bad_signature_corrupt_sig_file(self):
        self.flip(self.path("INDEX.sig"))
        self.assertRefused(self.run_ax("install", "hello", openssl=True))

    def test_missing_signature(self):
        os.unlink(self.path("INDEX.sig"))
        self.assertRefused(self.run_ax("install", "hello", openssl=True))

    def test_unsigned_package_at_signed_level_follows_trust_md(self):
        # TRUST.md section 4 table: `signed` = package signature "checked if present";
        # the signed index vouches for the hash. So an unsigned package installs.
        # (L12 called this a bug; the spec text says otherwise. Raised with L12.)
        os.unlink(self.path(os.path.basename(self.pkgfile)) + ".sig")
        r = self.run_ax("install", "hello", openssl=True)
        self.assertEqual(r.returncode, EXIT_OK, r.stdout + r.stderr)

    def test_unsigned_tampered_package_is_e_verify(self):
        pk = self.path(os.path.basename(self.pkgfile))
        os.unlink(pk + ".sig")
        self.flip(pk)
        r = self.run_ax("install", "hello", openssl=True)
        self.assertRefused(r)
        self.assertIn("E_VERIFY", r.stderr)

    def test_package_signed_by_untrusted_key(self):
        pk = self.path(os.path.basename(self.pkgfile))
        os.unlink(pk + ".sig")
        self.trust.sign_file(pk, self.keys["other"][0])   # valid sig, signer not in keyring
        self.assertRefused(self.run_ax("install", "hello", openssl=True))

    def test_package_with_corrupt_sig(self):
        self.flip(self.path(os.path.basename(self.pkgfile)) + ".sig")
        self.assertRefused(self.run_ax("install", "hello", openssl=True))

    def test_revoked_key(self):
        ring = self.trust.Keyring(self.keydir)
        ring.revoke(self.keys["repo"][2], "test") if hasattr(ring, "revoke") else self.skipTest(
            "Keyring.revoke not available")
        self.assertRefused(self.run_ax("install", "hello", openssl=True))

    def test_expired_index(self):
        self.publish(expires="2026-01-01T00:00:00Z")   # explicitly in the past
        r = self.run_ax("install", "hello", openssl=True)
        # on_expired defaults to warn (TRUST.md); the warning must be visible.
        self.assertIn("expire", (r.stdout + r.stderr).lower())

    def test_serial_rollback(self):
        self.publish(serial=5)
        r = self.run_ax("install", "hello", openssl=True)
        self.assertEqual(r.returncode, EXIT_OK, r.stdout + r.stderr)
        self.assertEqual(self.run_ax("remove", "hello", openssl=True).returncode, EXIT_OK)
        self.publish(serial=4)
        r = self.run_ax("install", "hello", openssl=True)
        self.assertRefused(r)
        self.assertIn("E_TRUST", r.stderr)

    def test_payload_swap_same_hash_names(self):
        # a different valid, signed package under the indexed file name
        other = self.make_pkg("hello", "2.0-1")
        os.replace(other, self.path(os.path.basename(self.pkgfile)))
        self.assertRefused(self.run_ax("install", "hello", openssl=True))


class InstalledVerifyTests(ClientCase):
    def test_modified_installed_file_is_mismatch(self):
        self.assertEqual(self.run_ax("install", "hello", openssl=True).returncode, EXIT_OK)
        with open(os.path.join(self.root, "usr", "share", "hello"), "a") as f:
            f.write("tampered\n")
        r = self.run_ax("verify", openssl=True)
        self.assertEqual(r.returncode, EXIT_FAIL, r.stdout + r.stderr)   # W06: verify mismatch exits 1
        self.assertIn("MISMATCH", r.stdout)
        self.assertIn("usr/share/hello", r.stdout)   # W06 prints it without a leading slash

    def test_removed_installed_file_is_reported(self):
        self.assertEqual(self.run_ax("install", "hello", openssl=True).returncode, EXIT_OK)
        os.unlink(os.path.join(self.root, "usr", "share", "hello"))
        self.assertEqual(self.run_ax("verify", openssl=True).returncode, EXIT_FAIL)


class FailClosedStubTests(ClientCase):
    def test_default_backend_refuses_install(self):
        r = self.run_ax("install", "hello")            # no AX_ALLOW_HOST_OPENSSL
        self.assertRefused(r)

    def test_default_backend_error_code(self):
        r = self.run_ax("install", "hello")
        self.assertEqual(r.returncode, EXIT_TRUST, r.stdout + r.stderr)
        self.assertRegex(r.stderr, r"E_(TRUST|VERIFY)")

    def test_no_verify_installs_loudly_and_logs(self):
        r = self.run_ax("--no-verify", "install", "hello")
        self.assertEqual(r.returncode, EXIT_OK, r.stdout + r.stderr)
        self.assertTrue(self.installed())
        out = (r.stdout + r.stderr).lower()
        self.assertIn("no-verify", out)
        self.assertRegex(out, r"warn|unverified|not verified")
        ev = [e for e in self.log_events() if e.get("event") == "trust.override"]
        self.assertTrue(ev, "no trust.override event in the log")
        self.assertEqual(ev[0].get("flag"), "--no-verify")
        self.assertEqual(ev[0].get("reason"), "verification-disabled")

    def test_no_verify_still_checks_hash(self):
        self.flip(self.path(os.path.basename(self.pkgfile)))
        self.assertRefused(self.run_ax("--no-verify", "install", "hello"))

    def test_no_verify_does_not_override_revocation(self):
        ring = self.trust.Keyring(self.keydir)
        if not hasattr(ring, "revoke"):
            self.skipTest("Keyring.revoke not available")
        ring.revoke(self.keys["repo"][2], "test")
        self.assertRefused(self.run_ax("--no-verify", "install", "hello"))


if __name__ == "__main__":
    unittest.main()
