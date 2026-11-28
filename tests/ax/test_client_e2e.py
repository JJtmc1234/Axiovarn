# SPDX-License-Identifier: MIT
"""End-to-end host tests of the ax client (T039, W10).

Drives `ax init/install/remove/list` through the real CLI (subprocess) against
a scratch rootfs DIRECTORY, using packages built by tools/ax/axpkg.py and a
local repo indexed and signed by tools/ax/axrepo.py with a THROWAWAY ed25519
key made by host openssl at test time. No key is committed. Nothing outside
the scratch dir is written. Scratch: ~/.cache/axiovarn/ax-tests (AX_TEST_TMP
overrides), private mktemp subdir per test, removed by the test's cleanup.

CLI follows the "Contract" section of agents/L12/T039-PLAN.md: `ax --root DIR
<cmd>`, install takes --repo/--channel/--arch/--keyring, exit codes 0 ok, 1 failure,
2 usage, 3 lock, 4 trust, 5 sandbox. ASSUMED beyond the contract (CONTRACT
block): the client script is tools/ax/axclient.py, and --repo file://<dir> names
the repo root (<dir>/<channel>/core/<arch>/INDEX). Global flags precede the command;
AX_ALLOW_HOST_OPENSSL=1 is set for the client (test-only, confirmed). Until axclient.py exists every
test is skipped with that reason; a skip is not a pass.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

import axtest

# ---- CONTRACT: assumed client CLI. Edit here only. ---------------------------
CLIENT = "axclient"                    # tools/ax/<CLIENT>.py
OK, E_FAIL, E_USAGE, E_LOCK, E_TRUST, E_SANDBOX = 0, 1, 2, 3, 4, 5
CHANNEL, ARCH = "stable", "x86_64"


def client_argv(cmd, root, repo_url, keyring, args=()):
    """argv (after the script path). Global flags go BEFORE the command (addendum)."""
    g = ["--root", root]
    if cmd in ("install", "upgrade"):
        g += ["--repo", repo_url, "--channel", CHANNEL, "--arch", ARCH, "--keyring", keyring]
    return g + [cmd, *args]


# Test-only trust switch (confirmed): lets the client verify via host openssl.
CLIENT_ENV = {"AX_ALLOW_HOST_OPENSSL": "1", "AX_VERIFY_BACKEND": "openssl"}


# ------------------------------------------------------------------------------
INFO = ("Name: %s\nVersion: %s\nArch: x86_64\nSummary: test package %s\n"
        "License: MIT\nMaintainer: Test <t@example.invalid>\n")
HAVE_OPENSSL = shutil.which("openssl") is not None


def _scratch_base():
    base = os.environ.get("AX_TEST_TMP") or os.path.expanduser("~/.cache/axiovarn/ax-tests")
    os.makedirs(base, exist_ok=True)
    return base


def run_tool(tool, *argv, env=None):
    script = os.path.join(axtest.TOOLS, tool + ".py")
    e = dict(os.environ, SOURCE_DATE_EPOCH="1700000000")
    e.update(env or {})
    return subprocess.run([sys.executable, "-I", script, *argv], env=e,
                          capture_output=True, text=True, timeout=120)


@unittest.skipUnless(HAVE_OPENSSL, "openssl not installed")
class ClientE2E(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        for t in ("axpkg", "axrepo", "axtrust"):
            axtest.load_tool(t)
        if not os.path.exists(os.path.join(axtest.TOOLS, CLIENT + ".py")):
            raise unittest.SkipTest("tools/ax/%s.py has not landed yet (W06)" % CLIENT)

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="axc-", dir=_scratch_base())
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.repo_dir = os.path.join(self.tmp, "repo", "stable", "core", "x86_64")
        os.makedirs(self.repo_dir)
        self.root = os.path.join(self.tmp, "rootfs")
        self.key = self._genkey("throwaway")
        self.pub = self.key[:-4] + ".pub.pem"
        self.keyring_dir = os.path.join(self.tmp, "keys")
        axtrust = axtest.load_tool("axtrust")
        axtrust.Keyring(self.keyring_dir).add_trusted(self.pub, "throwaway", "repo")
        self.repo_url = "file://" + os.path.join(self.tmp, "repo")

    # ---- helpers
    def _genkey(self, name):
        priv = os.path.join(self.tmp, name + ".pem")
        subprocess.run(["openssl", "genpkey", "-algorithm", "ed25519", "-out", priv],
                       check=True, capture_output=True)
        subprocess.run(["openssl", "pkey", "-in", priv, "-pubout", "-out", priv[:-4] + ".pub.pem"],
                       check=True, capture_output=True)
        return priv

    def ok(self, tool, *argv):
        r = run_tool(tool, *argv)
        self.assertEqual(r.returncode, 0, "%s %s: %s%s" % (tool, " ".join(argv), r.stdout, r.stderr))
        return r

    def build(self, name, version, deps=(), conf=None):
        """Build a package into the repo dir. conf = shipped /etc/<name>.conf text."""
        src = os.path.join(self.tmp, "src-%s-%s" % (name, version))
        os.makedirs(os.path.join(src, "root", "usr", "bin"))
        text = INFO % (name, version, name)
        if deps:
            text += "Depends: %s\n" % ", ".join(deps)
        with open(os.path.join(src, "AXINFO"), "w") as f:
            f.write(text)
        exe = os.path.join(src, "root", "usr", "bin", name)
        with open(exe, "w") as f:
            f.write("#!/bin/sh\necho %s %s\n" % (name, version))
        os.chmod(exe, 0o755)
        if conf is not None:
            os.makedirs(os.path.join(src, "root", "etc"))
            with open(os.path.join(src, "root", "etc", name + ".conf"), "w") as f:
                f.write(conf)
            with open(os.path.join(src, "AXCONFIG"), "w") as f:
                f.write("/etc/%s.conf\n" % name)
        self.ok("axpkg", "build", src, "-o", self.repo_dir)

    def publish(self):
        """(Re)index and sign the repo."""
        self.ok("axrepo", "index", self.repo_dir)
        self.ok("axrepo", "sign", self.repo_dir, "--key", self.key)

    def ax(self, cmd, *args):
        script = os.path.join(axtest.TOOLS, CLIENT + ".py")
        r = subprocess.run(
            [sys.executable, "-I", script,
             *client_argv(cmd, self.root, self.repo_url, self.keyring_dir, args)],
            capture_output=True, text=True, timeout=120,
            env=dict(os.environ, **CLIENT_ENV))
        return r

    def ax_ok(self, cmd, *args):
        r = self.ax(cmd, *args)
        self.assertEqual(r.returncode, OK, "[axclient W06] ax %s %s exit %d: %s%s"
                         % (cmd, " ".join(args), r.returncode, r.stdout, r.stderr))
        return r

    def path(self, p):
        return os.path.join(self.root, p.lstrip("/"))

    def read(self, p):
        with open(self.path(p)) as f:
            return f.read()

    # ---- tests
    def test_install_with_dependency_then_list_and_remove(self):
        self.build("libgreet", "1.0-1", conf="greeting = hello\n")
        self.build("greeter", "2.0-1", deps=["libgreet >= 1.0"])
        self.publish()
        self.ax_ok("init")
        self.assertTrue(os.path.isdir(self.root))
        self.ax_ok("install", "greeter")
        # both the package and its dependency landed in the rootfs
        self.assertTrue(os.access(self.path("/usr/bin/greeter"), os.X_OK))
        self.assertTrue(os.access(self.path("/usr/bin/libgreet"), os.X_OK))
        self.assertEqual(self.read("/etc/libgreet.conf"), "greeting = hello\n")
        out = self.ax_ok("list").stdout
        self.assertIn("greeter", out)
        self.assertIn("libgreet", out)
        # remove the dependent: its files go, the dependency stays
        self.ax_ok("remove", "greeter")
        self.assertFalse(os.path.exists(self.path("/usr/bin/greeter")))
        self.assertTrue(os.path.exists(self.path("/usr/bin/libgreet")))
        out = self.ax_ok("list").stdout
        self.assertNotIn("greeter", out)
        self.assertIn("libgreet", out)

    def test_upgrade_preserves_modified_config(self):
        self._upgrade_preserves_modified_config("install")

    def test_upgrade_cmd_preserves_modified_config(self):
        self._upgrade_preserves_modified_config("upgrade")

    def _upgrade_preserves_modified_config(self, how):
        self.build("libgreet", "1.0-1", conf="greeting = hello\n")
        self.publish()
        self.ax_ok("init")
        self.ax_ok("install", "libgreet")
        with open(self.path("/etc/libgreet.conf"), "w") as f:
            f.write("greeting = hi from the owner\n")
        # new version ships a different config and binary
        self.build("libgreet", "1.1-1", conf="greeting = hello v2\n")
        self.publish()
        # contract: `install` of a newer version upgrades; `upgrade` is the explicit form
        self.ax_ok(how, *(["libgreet"] if how == "install" else []))
        self.assertIn("1.1-1", self.ax_ok("list").stdout)
        self.assertIn("1.1-1", subprocess.run([self.path("/usr/bin/libgreet")],
                      capture_output=True, text=True).stdout)
        # PHILOSOPHY.md: never silently overwrite. Owner's file is kept...
        self.assertEqual(self.read("/etc/libgreet.conf"), "greeting = hi from the owner\n")
        # ...and the shipped file is stored separately (.axnew, CONFIG-SNAPSHOTS.md)
        self.assertEqual(self.read("/etc/libgreet.conf.axnew"), "greeting = hello v2\n")

    def test_unmodified_config_is_updated(self):
        self._unmodified_updated("install")

    def test_upgrade_cmd_updates_unmodified_config(self):
        self._unmodified_updated("upgrade")

    def _unmodified_updated(self, how):
        self.build("libgreet", "1.0-1", conf="greeting = hello\n")
        self.publish()
        self.ax_ok("init")
        self.ax_ok("install", "libgreet")
        self.build("libgreet", "1.1-1", conf="greeting = hello v2\n")
        self.publish()
        self.ax_ok(how, *(["libgreet"] if how == "install" else []))
        self.assertEqual(self.read("/etc/libgreet.conf"), "greeting = hello v2\n")
        self.assertFalse(os.path.exists(self.path("/etc/libgreet.conf.axnew")))

    def test_remove_keeps_modified_config(self):
        self.build("libgreet", "1.0-1", conf="greeting = hello\n")
        self.publish()
        self.ax_ok("init")
        self.ax_ok("install", "libgreet")
        with open(self.path("/etc/libgreet.conf"), "w") as f:
            f.write("owner edit\n")
        self.ax_ok("remove", "libgreet")
        self.assertFalse(os.path.exists(self.path("/usr/bin/libgreet")))
        # the owner's edit must survive somewhere under the config's directory
        kept = [n for n in os.listdir(self.path("/etc")) if n.startswith("libgreet.conf")]
        found = False
        for n in kept:
            with open(self.path("/etc/" + n)) as f:
                found = found or f.read() == "owner edit\n"
        self.assertTrue(found, "owner's modified config was deleted; /etc has %r" % kept)

    def test_install_into_uninitialised_dir_is_refused(self):
        self.build("libgreet", "1.0-1")
        self.publish()
        os.makedirs(self.root)
        r = self.ax("install", "libgreet")
        self.assertNotEqual(r.returncode, OK, "install into a dir without ax init must fail")
        self.assertEqual(os.listdir(self.root), [], "client wrote into an uninitialised dir")

    def test_unknown_package_fails_and_changes_nothing(self):
        self.build("libgreet", "1.0-1")
        self.publish()
        self.ax_ok("init")
        r = self.ax("install", "no-such-package")
        self.assertNotEqual(r.returncode, OK)
        self.assertEqual(r.returncode, E_FAIL, "want exit 1 (unresolvable): %s%s" % (r.stdout, r.stderr))
        # the client may log the attempt under var/, but must install nothing
        for top in os.listdir(self.root):
            self.assertIn(top, (".ax-root", "var"), "unexpected %s in root" % top)
        self.assertNotIn("no-such-package", self.ax_ok("list").stdout)

if __name__ == "__main__":
    unittest.main()
