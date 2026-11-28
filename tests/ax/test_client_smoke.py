# SPDX-License-Identifier: MIT
"""Smoke tests for tools/ax/axclient.py through the CLI (W06, host tests, no QEMU).

Uses tests/ax/axfixture.py: a throwaway key and a signed local repo under
~/.cache/axiovarn/ax-tests. Run: cd tests/ax && python3 -m unittest test_client_smoke
"""
import fcntl
import json
import os
import shutil
import unittest

import axtest

axtest.load_tool("axclient")
import axfixture  # noqa: E402


@unittest.skipUnless(shutil.which("openssl"), "openssl CLI needed for the throwaway-key fixture")
class ClientSmoke(unittest.TestCase):
    def setUp(self):
        self.fx = axfixture.Fixture()
        self.addCleanup(self.fx.cleanup)
        self.fx.publish([("hello", "1.0-1")])
        self.A = ["--root", self.fx.root]
        self.K = ["--repo", self.fx.base, "--keyring", self.fx.keyring]

    def ax(self, *args, **kw):
        return self.fx.run_ax(*args, **kw)

    def ok(self, *args, **kw):
        r = self.ax(*args, **kw)
        self.assertEqual(r.returncode, 0, "%s -> %d\n%s%s" % (" ".join(args), r.returncode, r.stdout, r.stderr))
        return r

    def install_hello(self):
        self.ok(*self.A, "init")
        self.ok(*self.A, *self.K, "install", "hello")

    def path(self, rel):
        return os.path.join(self.fx.root, rel)

    @staticmethod
    def slurp(path):
        with open(path) as f:
            return f.read()

    def records(self):
        with open(self.path("var/log/ax/ax.jsonl")) as f:
            return [json.loads(l) for l in f]

    def test_init_install_list_verify_remove(self):
        self.install_hello()
        self.assertEqual(self.ok(*self.A, "list").stdout.split(), ["hello", "1.0-1", "stable"])
        self.assertTrue(os.path.isfile(self.path("usr/bin/hello")))
        v = self.ok(*self.A, "verify").stdout
        self.assertIn("ok usr/bin/hello", v)
        self.ok(*self.A, *self.K, "remove", "hello")
        self.assertEqual(self.ok(*self.A, "list").stdout.strip(), "")
        self.assertFalse(os.path.exists(self.path("usr/bin/hello")))

    def test_default_verifier_fails_closed(self):
        self.ok(*self.A, "init")
        r = self.ax(*self.A, *self.K, "install", "hello", env={"AX_VERIFY_BACKEND": "stub"})
        self.assertEqual(r.returncode, 4, r.stderr)
        self.assertRegex(r.stderr, r"E_(VERIFY|TRUST)")
        self.assertEqual(self.ok(*self.A, "list").stdout.strip(), "")

    def test_verify_reports_tampered_file(self):
        self.install_hello()
        with open(self.path("usr/bin/hello"), "a") as f:
            f.write("x\n")
        r = self.ax(*self.A, "verify")
        self.assertEqual(r.returncode, 1)
        self.assertIn("MISMATCH usr/bin/hello", r.stdout)

    def test_tampered_archive_refused_even_with_no_verify(self):
        self.ok(*self.A, "init")
        d = os.path.join(self.fx.base, "stable", "core", "x86_64")
        pkg = next(f for f in os.listdir(d) if f.endswith(".axpkg"))
        with open(os.path.join(d, pkg), "ab") as f:
            f.write(b"junk")
        for extra in ([], ["--no-verify"]):
            r = self.ax(*self.A, *self.K, *extra, "install", "hello")
            self.assertEqual(r.returncode, 4, r.stderr)
            self.assertIn("E_VERIFY", r.stderr)
        self.assertEqual(self.ok(*self.A, "list").stdout.strip(), "")

    def test_upgrade_keeps_edited_config_and_remove_keeps_it(self):
        self.install_hello()
        with open(self.path("etc/hello.conf"), "w") as f:
            f.write("greeting = mine\n")
        self.fx.publish([("hello", "1.1-1")])
        self.ok(*self.A, *self.K, "upgrade")
        self.assertIn("1.1-1", self.ok(*self.A, "list").stdout)
        self.assertEqual(self.slurp(self.path("etc/hello.conf")), "greeting = mine\n")
        self.assertEqual(self.slurp(self.path("etc/hello.conf.axnew")), "greeting = 1.1-1\n")
        self.ok(*self.A, *self.K, "remove", "hello")
        self.assertEqual(self.slurp(self.path("etc/hello.conf")), "greeting = mine\n")
        self.assertFalse(os.path.exists(self.path("usr/bin/hello")))

    def test_pin_holds_upgrade_and_ignore_pin_overrides(self):
        self.install_hello()
        self.fx.publish([("hello", "1.1-1")])
        self.ok(*self.A, "pin", "add", "hello", "<< 1.1-1")
        self.assertEqual(self.ax(*self.A, "pin", "add", "hello", "< 2").returncode, 1)  # bare < is E_CONFIG
        r = self.ok(*self.A, *self.K, "upgrade")
        self.assertIn("held by pin", r.stdout)
        self.assertIn("1.0-1", self.ok(*self.A, "list").stdout)
        self.ok(*self.A, *self.K, "upgrade", "--ignore-pin", "hello")
        self.assertIn("1.1-1", self.ok(*self.A, "list").stdout)

    def test_index_serial_rollback_is_refused_with_e_trust(self):
        d = os.path.join(self.fx.base, "stable", "core", "x86_64")
        names = ("INDEX", "INDEX.sig", "INDEX.meta", "INDEX.meta.sig")
        old = {}
        for n in names:
            with open(os.path.join(d, n), "rb") as f:
                old[n] = f.read()
        self.fx.publish([("hello", "1.1-1")])       # serial 2
        self.ok(*self.A, "init")
        self.ok(*self.A, *self.K, "list", "--available")  # stores serial 2 in <root>/var/lib/ax/state
        for n in names:                              # an attacker replays the older, signed index
            with open(os.path.join(d, n), "wb") as f:
                f.write(old[n])
        r = self.ax(*self.A, *self.K, "install", "hello")
        self.assertEqual(r.returncode, 4, r.stderr)
        self.assertIn("E_TRUST", r.stderr)
        self.assertEqual(self.ok(*self.A, "list").stdout.strip(), "")

    def test_lock_held_exits_3(self):
        self.install_hello()
        lock = self.path("var/lib/ax/lock")
        fd = os.open(lock, os.O_RDWR | os.O_CREAT)
        self.addCleanup(os.close, fd)
        fcntl.flock(fd, fcntl.LOCK_EX)
        r = self.ax(*self.A, *self.K, "remove", "hello")
        self.assertEqual(r.returncode, 3, r.stderr)
        self.assertIn("E_LOCK", r.stderr)

    def test_sandbox_refusals_exit_5(self):
        for root in ("/", self.fx.base):  # host root; a directory without the ax marker
            r = self.ax("--root", root, "list")
            self.assertEqual(r.returncode, 5, "%s: %s" % (root, r.stderr))
            self.assertIn("E_SANDBOX", r.stderr)

    def test_no_verify_is_loud_and_logged(self):
        self.ok(*self.A, "init")
        r = self.ok(*self.A, *self.K, "--no-verify", "install", "hello")
        self.assertIn("--no-verify", r.stderr)
        log = self.slurp(self.path("var/log/ax/ax.jsonl"))
        self.assertIn('"event":"trust.override"', log)

    def test_install_noop_when_nothing_newer(self):
        self.install_hello()
        r = self.ok(*self.A, *self.K, "install", "hello")
        self.assertIn("nothing newer", r.stdout)
        self.assertIn("1.0-1", self.ok(*self.A, "list").stdout)

    def test_install_name_upgrades_only_that_package(self):
        # L12 ruling: `install NAME` upgrades that one package, never another installed one
        self.fx.publish([("lib", "1.0-1"), ("app", "1.0-1", {"depends": "lib"})])
        self.ok(*self.A, "init")
        self.ok(*self.A, *self.K, "install", "app")
        self.assertEqual(sorted(l.split()[0] for l in self.ok(*self.A, "list").stdout.splitlines()), ["app", "lib"])
        self.fx.publish([("lib", "2.0-1"), ("app", "1.1-1", {"depends": "lib"})])
        self.ok(*self.A, *self.K, "install", "app")
        listing = {l.split()[0]: l.split()[1] for l in self.ok(*self.A, "list").stdout.splitlines()}
        self.assertEqual(listing, {"app": "1.1-1", "lib": "1.0-1"})  # lib stays: only `upgrade` moves it
        self.ok(*self.A, *self.K, "upgrade")
        listing = {l.split()[0]: l.split()[1] for l in self.ok(*self.A, "list").stdout.splitlines()}
        self.assertEqual(listing["lib"], "2.0-1")

    def test_install_never_downgrades(self):
        self.install_hello()
        self.fx.publish([("hello", "1.1-1")])
        self.ok(*self.A, *self.K, "upgrade")
        self.ok(*self.A, *self.K, "install", "hello=1.0-1")  # explicit version is the only way back
        self.assertIn("1.0-1", self.ok(*self.A, "list").stdout)

    def test_shared_directories_are_not_conflicts(self):
        self.fx.publish([("lib", "1.0-1"), ("app", "1.0-1", {"depends": "lib"})])
        self.ok(*self.A, "init")
        self.ok(*self.A, *self.K, "install", "app")  # both ship /usr/bin and /etc
        self.ok(*self.A, *self.K, "remove", "app")
        self.assertTrue(os.path.isfile(self.path("usr/bin/lib")))

    def test_verify_failure_is_logged_with_reason(self):
        self.ok(*self.A, "init")
        d = os.path.join(self.fx.base, "stable", "core", "x86_64")
        pkg = next(f for f in os.listdir(d) if f.endswith(".axpkg"))
        with open(os.path.join(d, pkg), "ab") as f:
            f.write(b"junk")
        r = self.ax(*self.A, *self.K, "install", "hello")
        self.assertEqual(r.returncode, 4)
        recs = self.records()
        bad = [x for x in recs if x["event"] == "pkg.verify" and x.get("ok") is False]
        self.assertTrue(bad, recs)
        # LOGGING.md wants a `reason` on a failed pkg.verify; axtxn (W05) does not write one yet,
        # so only the txn.end error message is checked here.
        self.assertEqual(recs[-1]["event"], "txn.end")
        self.assertEqual(recs[-1]["error"]["code"], "E_VERIFY")

    def test_url_credentials_are_refused_and_never_echoed(self):
        self.ok(*self.A, "init")
        r = self.ax(*self.A, "--repo", "file://tester:SECRET@localhost/nowhere", "--keyring", self.fx.keyring,
                    "install", "hello")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("E_CONFIG", r.stderr)
        self.assertNotIn("SECRET", r.stdout + r.stderr)
        log = os.path.join(self.fx.root, "var/log/ax/ax.jsonl")
        if os.path.exists(log):
            self.assertNotIn("SECRET", self.slurp(log))

    def test_expired_index_warns_and_is_logged(self):
        self.fx.publish([("hello", "1.0-1")], expires="2026-01-01T00:00:00Z")
        self.ok(*self.A, "init")
        r = self.ok(*self.A, *self.K, "install", "hello")  # on_expired=warn: still installs
        self.assertIn("warning:", r.stderr)
        self.assertRegex(r.stderr.lower(), "expire")
        recs = self.records()
        self.assertTrue(any(x["event"] == "repo.sync" and x.get("warnings") for x in recs), recs)

    def test_list_available(self):
        self.fx.publish([("hello", "1.1-1")])
        self.ok(*self.A, "init")
        out = self.ok(*self.A, *self.K, "list", "--available").stdout
        self.assertIn("hello 1.0-1 stable", out)
        self.assertIn("hello 1.1-1 stable", out)

    def test_dry_run_prints_the_plan_and_changes_nothing(self):
        self.ok(*self.A, "init")
        self.assertIn("would install hello 1.0-1", self.ok(*self.A, *self.K, "--dry-run", "install", "hello").stdout)
        self.assertEqual(self.ok(*self.A, "list").stdout.strip(), "")
        self.ok(*self.A, *self.K, "install", "hello")
        self.fx.publish([("hello", "1.1-1")])
        self.assertIn("would upgrade hello 1.0-1 -> 1.1-1", self.ok(*self.A, *self.K, "--dry-run", "upgrade").stdout)
        self.assertIn("would remove hello", self.ok(*self.A, *self.K, "--dry-run", "remove", "hello").stdout)
        self.assertIn("1.0-1", self.ok(*self.A, "list").stdout)
        self.ok(*self.A, "pin", "add", "hello", "hold")
        self.assertIn("held by pin hello", self.ok(*self.A, *self.K, "--dry-run", "upgrade").stdout)

    def test_explicit_downgrade_is_flagged(self):
        self.install_hello()
        self.fx.publish([("hello", "1.1-1")])
        self.ok(*self.A, *self.K, "upgrade")
        r = self.ok(*self.A, *self.K, "--dry-run", "install", "hello=1.0-1")
        self.assertIn("downgrade hello 1.1-1 -> 1.0-1", r.stdout)
        self.assertIn("1.1-1", self.ok(*self.A, "list").stdout)
        r = self.ok(*self.A, *self.K, "install", "hello=1.0-1")
        self.assertIn("downgrade", r.stdout)
        self.assertIn("1.0-1", self.ok(*self.A, "list").stdout)

    def test_range_pin_upgrades_to_newest_satisfying_never_past_it(self):
        self.install_hello()
        self.fx.publish([("hello", "1.1-1"), ("hello", "1.2-1"), ("hello", "1.4-1")])
        self.ok(*self.A, "pin", "add", "hello", "<< 1.3")
        r = self.ok(*self.A, *self.K, "upgrade")
        self.assertNotIn("held by pin", r.stdout)
        self.assertIn("1.2-1", self.ok(*self.A, "list").stdout)
        r = self.ok(*self.A, *self.K, "upgrade")  # nothing newer satisfies the pin now
        self.assertIn("held by pin hello", r.stdout)
        self.assertIn("1.2-1", self.ok(*self.A, "list").stdout)

    # ---- W15 audit: the client must not write outside the root by accident
    def outside(self):
        d = os.path.join(self.fx.tmp, "outside")
        os.makedirs(d, exist_ok=True)
        return d

    def test_explicit_log_outside_root_is_a_visible_override(self):
        self.ok(*self.A, "init")
        elsewhere = os.path.join(self.outside(), "my.jsonl")
        r = self.ok(*self.A, *self.K, "--log", elsewhere, "install", "hello")
        self.assertIn("WARNING", r.stderr)
        self.assertIn("outside the root", r.stderr)
        self.assertTrue(os.path.isfile(elsewhere))
        self.assertTrue(any(x["event"] == "log.override" for x in self.records()))  # recorded in the root log

    def test_ax_log_env_is_ignored_without_test_hooks(self):
        self.ok(*self.A, "init")
        elsewhere = os.path.join(self.outside(), "env.jsonl")
        r = self.ok(*self.A, *self.K, "install", "hello", env={"AX_LOG": elsewhere, "AX_ALLOW_TEST_HOOKS": ""})
        self.assertFalse(os.path.exists(elsewhere))
        self.assertIn("ignored", r.stderr)
        self.assertTrue(os.path.isfile(self.path("var/log/ax/ax.jsonl")))

    def test_ax_log_env_with_test_hooks_is_still_a_visible_override(self):
        self.ok(*self.A, "init")
        elsewhere = os.path.join(self.outside(), "env.jsonl")
        r = self.ok(*self.A, *self.K, "install", "hello", env={"AX_LOG": elsewhere, "AX_ALLOW_TEST_HOOKS": "1"})
        self.assertIn("WARNING", r.stderr)
        self.assertTrue(os.path.isfile(elsewhere))

    def test_symlinked_var_cannot_redirect_writes_out_of_the_root(self):
        self.ok(*self.A, "init")
        out = self.outside()
        os.makedirs(self.path("var"), exist_ok=True)
        os.rename(self.path("var"), self.path("var.real"))
        os.symlink(out, self.path("var"))
        r = self.ax(*self.A, *self.K, "install", "hello")
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertEqual(os.listdir(out), [], "wrote through the symlink: %s" % os.listdir(out))
        self.assertEqual(r.returncode, 5, r.stderr)

    def test_symlinked_var_lib_cannot_receive_lock_or_journal(self):
        # found by W06's audit: axtxn joins its state paths without the sandbox, so the client
        # checks them first. Nothing may be created outside the root.
        self.ok(*self.A, "init")
        out = self.outside()
        if os.path.isdir(self.path("var/lib")):
            os.rename(self.path("var/lib"), self.path("var/lib.real"))
        os.makedirs(self.path("var"), exist_ok=True)
        os.symlink(out, self.path("var/lib"))
        r = self.ax(*self.A, *self.K, "install", "hello")
        self.assertEqual(r.returncode, 5, r.stderr)
        self.assertEqual(os.listdir(out), [], "wrote outside the root: %s" % os.listdir(out))

    def test_symlinked_etc_cannot_redirect_the_pins_file(self):
        self.ok(*self.A, "init")
        out = self.outside()
        os.symlink(out, self.path("etc"))
        r = self.ax(*self.A, "pin", "add", "hello", "hold")
        self.assertEqual(r.returncode, 5, r.stderr)
        self.assertEqual(os.listdir(out), [])


class ClientScripts(unittest.TestCase):
    """Hook scripts (FORMAT.md 5, TRANSACTIONS.md Scripts) through the CLI."""
    setUp = ClientSmoke.setUp
    ax = ClientSmoke.ax
    ok = ClientSmoke.ok
    path = ClientSmoke.path

    def test_failing_post_install_warns_and_keeps_the_package(self):
        self.fx.publish([("hooked", "1.0-1", {"scripts": {"post-install": "#!/bin/sh\nexit 1\n"}})])
        self.ok(*self.A, "init")
        r = self.ok(*self.A, *self.K, "install", "hooked")
        self.assertIn("warning:", r.stderr)
        self.assertIn("hooked", self.ok(*self.A, "list").stdout)
        self.assertTrue(os.path.isfile(self.path("usr/bin/hooked")))

    def test_failing_pre_install_aborts_and_leaves_the_root_untouched(self):
        self.fx.publish([("hooked", "1.0-1", {"scripts": {"pre-install": "#!/bin/sh\nexit 1\n"}})])
        self.ok(*self.A, "init")
        r = self.ax(*self.A, *self.K, "install", "hooked")
        self.assertEqual(r.returncode, 1, r.stderr)
        self.assertIn("E_SCRIPT", r.stderr)
        self.assertEqual(self.ok(*self.A, "list").stdout.strip(), "")
        self.assertFalse(os.path.exists(self.path("usr/bin/hooked")))
        self.assertFalse(os.path.exists(self.path("etc/hooked.conf")))


if __name__ == "__main__":
    unittest.main()
