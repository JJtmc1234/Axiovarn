# SPDX-License-Identifier: MIT
"""Host tests of the ax client: channels, pins and never-force-update (T039, W12).

Drives tools/ax/axclient.py through its CLI per the contract in
agents/L12/T039-PLAN.md (global flags before the command: --root, --repo,
--channel, --arch, --keyring, --no-verify, --dry-run, --ignore-pin) and
docs/ax/UPDATES.md, REPOSITORY.md section 8 and CONFIG-SNAPSHOTS.md section 2.
Skipped until tools/ax/axclient.py exists. Signature checks are covered
elsewhere, so repos here are used with --no-verify. Everything lives in a
private mktemp dir under ~/.cache/axiovarn/ax-tests (AX_TEST_TMP overrides),
removed by cleanup. Never touches host root: every call passes --root.
Failures name the owner in brackets.
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

import axtest

INFO = ("Name: %s\nVersion: %s\nArch: x86_64\nSummary: test package %s\n"
        "License: MIT\nMaintainer: Test <t@example.invalid>\n")
CLIENT_OWNER = "W06 (axclient)"


def _scratch():
    base = os.environ.get("AX_TEST_TMP") or os.path.expanduser("~/.cache/axiovarn/ax-tests")
    os.makedirs(base, exist_ok=True)
    return base


class ClientCase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        axtest.load_tool("axclient")  # SkipTest until it lands
        cls.client = os.path.join(axtest.TOOLS, "axclient.py")

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="axch-", dir=_scratch())
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.root = os.path.join(self.tmp, "root")
        self.base = os.path.join(self.tmp, "repo")
        self.n = 0
        os.makedirs(self.root)

    # ---- fixtures (generated at runtime)
    def tool(self, name, *argv):
        r = subprocess.run([sys.executable, "-I", os.path.join(axtest.TOOLS, name + ".py"), *argv],
                           capture_output=True, text=True, timeout=120,
                           env=dict(os.environ, SOURCE_DATE_EPOCH="1700000000"))
        self.assertEqual(r.returncode, 0, "%s %s: %s%s" % (name, argv, r.stdout, r.stderr))
        return r

    def add_pkg(self, channel, name, version, deps=(), repo="core"):
        d = os.path.join(self.base, channel, repo, "x86_64")
        os.makedirs(d, exist_ok=True)
        self.n += 1
        src = os.path.join(self.tmp, "src%d" % self.n)
        os.makedirs(os.path.join(src, "root", "usr", "bin"))
        text = INFO % (name, version, name)
        if deps:
            text += "Depends: %s\n" % ", ".join(deps)
        with open(os.path.join(src, "AXINFO"), "w") as f:
            f.write(text)
        with open(os.path.join(src, "root", "usr", "bin", name), "w") as f:
            f.write("#!/bin/sh\necho %s %s\n" % (name, version))
        self.tool("axpkg", "build", src, "-o", d)

    def reindex(self):
        for ch in ("stable", "dev"):
            d = os.path.join(self.base, ch, "core", "x86_64")
            if os.path.isdir(d):
                self.tool("axrepo", "index", d, "--repo", "core", "--channel", ch, "--arch", "x86_64", "--expires", "2099-01-01T00:00:00Z")

    # ---- client helpers
    def ax(self, *argv, channel=None, dry_run=False):
        g = ["--root", self.root, "--repo", self.base, "--arch", "x86_64", "--no-verify"]
        if channel:
            g += ["--channel", channel]
        if dry_run:
            g += ["--dry-run"]
        env = dict(os.environ, AX_ALLOW_HOST_OPENSSL="1")
        env.pop("AX_ROOT", None)
        return subprocess.run([sys.executable, "-I", self.client, *g, *argv],
                              capture_output=True, text=True, timeout=120, env=env)

    def ok(self, *argv, **kw):
        r = self.ax(*argv, **kw)
        if r.returncode != 0:
            raise self.failureException("[%s] %s exit %d: %s%s" % (CLIENT_OWNER, argv, r.returncode, r.stdout, r.stderr))
        return r

    def init(self):
        self.ok("init")

    def installed(self, name):
        """Installed version of name from `list`, or None."""
        # L12 ruling: one line per package, `NAME VERSION [channel]`, whitespace separated.
        for line in self.ok("list").stdout.splitlines():
            f = line.split()
            if len(f) >= 2 and f[0] == name:
                return f[1]
        return None

    def root_snapshot(self):
        """Path -> (size, mtime_ns) of every file under root except log/journal/cache dirs."""
        out = {}
        for dp, dn, fn in os.walk(self.root):
            rel = os.path.relpath(dp, self.root)
            if rel.startswith(("var/log", "var/lib/ax/journal", "var/cache", "var/lib/ax/state")):
                continue
            for f in fn:
                if os.path.join(rel, f) in ("var/lib/ax/lock", "var/lib/ax/tmpdirs.log"):
                    continue  # ax bookkeeping (lock file, temp-dir list) changes on every command
                st = os.stat(os.path.join(dp, f))
                out[os.path.join(rel, f)] = (st.st_size, st.st_mtime_ns)
        return out

    def log_records(self):
        p = os.path.join(self.root, "var", "log", "ax", "ax.jsonl")
        if not os.path.exists(p):
            return []
        with open(p, encoding="utf-8") as f:
            return [json.loads(l) for l in f if l.strip().startswith("{") and l.strip().endswith("}")]

    def real_txns(self):
        """txn.begin records of transactions that were allowed to change things (not dry runs)."""
        return [r for r in self.log_records() if r["event"] == "txn.begin" and not r.get("dry_run")]

    def two_channels(self):
        self.add_pkg("stable", "app", "1.0-1")
        self.add_pkg("dev", "app", "2.0-1")
        self.reindex()
        self.init()


class Channels(ClientCase):
    def test_default_channel_is_stable(self):
        self.two_channels()
        self.ok("install", "app")
        self.assertEqual(self.installed("app"), "1.0-1")

    def test_dev_channel_selected_explicitly(self):
        self.two_channels()
        self.ok("install", "app", channel="dev")
        self.assertEqual(self.installed("app"), "2.0-1")

    def test_dev_only_package_not_found_on_stable(self):
        self.add_pkg("stable", "app", "1.0-1")
        self.add_pkg("dev", "devtool", "0.1-1")
        self.reindex()
        self.init()
        r = self.ax("install", "devtool")
        self.assertEqual(r.returncode, 1, "[%s] dev-only package must be unresolvable on stable: %s%s" % (CLIENT_OWNER, r.stdout, r.stderr))
        self.assertIsNone(self.installed("devtool"))
        self.ok("install", "devtool", channel="dev")
        self.assertEqual(self.installed("devtool"), "0.1-1")

    def test_invalid_channel_is_usage_error(self):
        self.two_channels()
        r = self.ax("install", "app", channel="nightly")
        self.assertEqual(r.returncode, 2, "[%s] unknown channel must exit 2: %s%s" % (CLIENT_OWNER, r.stdout, r.stderr))

    def test_dependency_comes_from_selected_channel(self):
        self.add_pkg("stable", "lib", "1.0-1")
        self.add_pkg("dev", "lib", "2.0-1")
        self.add_pkg("stable", "tool", "1.0-1", deps=["lib >= 1.0"])
        self.reindex()
        self.init()
        self.ok("install", "tool")
        self.assertEqual(self.installed("lib"), "1.0-1")


class ChannelSwitch(ClientCase):
    def test_switch_to_dev_by_install_upgrades_only_the_named_package(self):
        # L12 ruling: `install NAME` with NAME installed at an older version upgrades that package.
        self.add_pkg("stable", "other", "1.0-1")
        self.add_pkg("dev", "other", "2.0-1")
        self.two_channels()
        self.ok("install", "app", "other")
        self.ok("install", "app", channel="dev")
        self.assertEqual(self.installed("app"), "2.0-1", "[%s] `--channel dev install app` did not upgrade app" % CLIENT_OWNER)
        self.assertEqual(self.installed("other"), "1.0-1", "[%s] install upgraded a package that was not named" % CLIENT_OWNER)

    def test_switch_to_dev_by_upgrade(self):
        self.two_channels()
        self.ok("install", "app")
        self.ok("upgrade", channel="dev")
        self.assertEqual(self.installed("app"), "2.0-1", "[%s] `--channel dev upgrade` did not move to dev" % CLIENT_OWNER)

    def test_install_same_or_newer_installed_version_is_noop(self):
        self.two_channels()
        self.ok("install", "app", channel="dev")
        before = self.root_snapshot()
        r = self.ok("install", "app", channel="dev")
        self.assertEqual(self.root_snapshot(), before)
        self.assertEqual(self.installed("app"), "2.0-1")

    def test_switch_back_does_not_silently_downgrade(self):
        self.two_channels()
        self.ok("install", "app", channel="dev")
        # L12 ruling: a no-op that says so, exit 0, unless an explicit app=VER is given.
        r = self.ax("install", "app", channel="stable")
        self.assertEqual(r.returncode, 0, "[%s] no-op switch must exit 0: %s%s" % (CLIENT_OWNER, r.stdout, r.stderr))
        self.assertEqual(self.installed("app"), "2.0-1",
                         "[%s] REPOSITORY.md 8: switching channel must not downgrade by itself" % CLIENT_OWNER)
        out = (r.stdout + r.stderr).lower()
        self.assertTrue(any(w in out for w in ("downgrade", "already", "nothing", "no change", "up to date", "newer")),
                        "[%s] the no-op must say so, got: %r" % (CLIENT_OWNER, out))

    def test_explicit_downgrade_is_possible_and_flagged(self):
        self.two_channels()
        self.ok("install", "app", channel="dev")
        r = self.ok("install", "app=1.0-1", channel="stable")
        self.assertEqual(self.installed("app"), "1.0-1")
        self.assertIn("downgrade", (r.stdout + r.stderr).lower(),
                      "[%s] UPDATES.md 8: a downgrade is flagged in the plan" % CLIENT_OWNER)

    def test_dry_run_switch_changes_nothing(self):
        self.two_channels()
        self.ok("install", "app")
        before = self.root_snapshot()
        r = self.ok("upgrade", channel="dev", dry_run=True)
        self.assertEqual(self.installed("app"), "1.0-1")
        self.assertEqual(self.root_snapshot(), before, "[%s] --dry-run modified the root" % CLIENT_OWNER)
        self.assertIn("2.0-1", r.stdout + r.stderr, "[%s] --dry-run prints no plan (W06 reported `would install NAME VER` lines)" % CLIENT_OWNER)


class Pins(ClientCase):
    def setUp(self):
        super().setUp()
        self.add_pkg("stable", "app", "1.0-1")
        self.reindex()
        self.init()
        self.ok("install", "app")
        self.add_pkg("stable", "app", "1.5-1")
        self.add_pkg("stable", "app", "2.0-1")
        self.reindex()
        self.pins = os.path.join(self.root, "etc", "ax", "pins.conf")

    def test_pin_add_list_remove(self):
        self.ok("pin", "add", "app", "<< 2.0")
        self.assertIn("app", self.ok("pin", "list").stdout)
        self.assertTrue(os.path.isfile(self.pins), "[%s] pins.conf (CONFIG-SNAPSHOTS 2.1) not written" % CLIENT_OWNER)
        self.ok("pin", "remove", "app")
        self.assertNotIn("app", self.ok("pin", "list").stdout)

    def test_upgrade_respects_version_pin(self):
        # L12 ruling (CONFIG-SNAPSHOTS 2.2): a pin is a predicate on candidates, so a range pin lets
        # `upgrade` move to the newest candidate that satisfies it (1.5-1), never to 2.0-1.
        self.ok("pin", "add", "app", "<< 2.0")
        self.ok("upgrade")
        self.assertEqual(self.installed("app"), "1.5-1",
                         "[%s] `pin app '<< 2.0'` + upgrade must reach 1.5-1 (not 2.0-1, not stay at 1.0-1)" % CLIENT_OWNER)

    def test_held_by_pin_when_no_newer_candidate_satisfies(self):
        # 2.3: "held by pin" is printed when no newer satisfying candidate exists.
        self.ok("pin", "add", "app", "<< 1.2")
        r = self.ok("upgrade")
        self.assertEqual(self.installed("app"), "1.0-1")
        self.assertIn("held by pin", r.stdout + r.stderr, "[%s] no satisfying newer candidate: expected 'held by pin'" % CLIENT_OWNER)

    def test_hold_skips_upgrade_and_says_so(self):
        self.ok("pin", "add", "app", "hold")
        r = self.ok("upgrade")
        self.assertEqual(self.installed("app"), "1.0-1")
        self.assertIn("pin", (r.stdout + r.stderr).lower(), "[%s] UPDATES/CONFIG-SNAPSHOTS: held package is reported" % CLIENT_OWNER)

    def test_hand_edited_pins_file_is_honoured_and_untouched(self):
        os.makedirs(os.path.dirname(self.pins), exist_ok=True)
        text = "# keep app\napp hold   # my reason\n"
        with open(self.pins, "w") as f:
            f.write(text)
        self.ok("upgrade")
        self.assertEqual(self.installed("app"), "1.0-1")
        with open(self.pins) as f:
            self.assertEqual(f.read(), text, "[%s] ax rewrote a hand-edited pins.conf" % CLIENT_OWNER)

    def test_install_violating_pin_fails_with_e_pin_unless_ignored(self):
        self.ok("pin", "add", "app", "hold")
        with open(self.pins) as f:
            before = f.read()
        r = self.ax("install", "app=2.0-1")
        self.assertEqual(r.returncode, 1, "[%s] pin violation must exit 1: %s%s" % (CLIENT_OWNER, r.stdout, r.stderr))
        self.assertIn("E_PIN", r.stdout + r.stderr)
        self.assertEqual(self.installed("app"), "1.0-1")
        r = self.ax("install", "--ignore-pin", "app", "app=2.0-1")
        self.assertEqual(r.returncode, 0, "[%s] --ignore-pin: %s%s" % (CLIENT_OWNER, r.stdout, r.stderr))
        self.assertEqual(self.installed("app"), "2.0-1")
        with open(self.pins) as f:
            self.assertEqual(f.read(), before, "[%s] --ignore-pin changed the pin file" % CLIENT_OWNER)

    def test_bad_pin_syntax_is_rejected(self):
        r = self.ax("pin", "add", "app", "< 2.0")  # bare '<' is a syntax error (CONFIG-SNAPSHOTS 2.2)
        self.assertNotEqual(r.returncode, 0, "[%s] bare '<' accepted as a pin" % CLIENT_OWNER)

    def test_pin_to_other_channel_keeps_channel(self):
        self.add_pkg("dev", "app", "3.0-1")
        self.reindex()
        self.ok("pin", "add", "app", "channel=stable")
        self.ax("install", "app", channel="dev")
        self.assertNotEqual(self.installed("app"), "3.0-1", "[%s] channel=stable pin let a dev build in" % CLIENT_OWNER)


class NeverForce(ClientCase):
    def setUp(self):
        super().setUp()
        self.add_pkg("stable", "app", "1.0-1")
        self.add_pkg("stable", "other", "1.0-1")
        self.add_pkg("stable", "tool", "1.0-1", deps=["app >= 1.0"])
        self.reindex()
        self.init()
        self.ok("install", "app")
        self.add_pkg("stable", "app", "1.5-1")  # a newer version appears later
        self.reindex()

    def test_new_version_in_repo_changes_nothing_by_itself(self):
        before = self.root_snapshot()
        self.ok("list")
        self.ok("list", "--available")
        self.ok("verify")
        self.assertEqual(self.installed("app"), "1.0-1")
        self.assertEqual(self.root_snapshot(), before, "[%s] read-only commands modified the root" % CLIENT_OWNER)

    def test_upgrade_dry_run_shows_plan_and_changes_nothing(self):
        before = self.root_snapshot()
        r = self.ok("upgrade", dry_run=True)
        self.assertIn("1.5-1", r.stdout + r.stderr)
        self.assertEqual(self.root_snapshot(), before)
        self.assertEqual(self.installed("app"), "1.0-1")

    def test_install_never_upgrades_a_package_it_was_not_asked_to(self):
        self.ok("install", "other")
        self.assertEqual(self.installed("app"), "1.0-1")
        self.ok("install", "tool")  # dependency app >= 1.0 already satisfied
        self.assertEqual(self.installed("app"), "1.0-1", "[%s] a satisfied dependency was upgraded" % CLIENT_OWNER)

    def test_only_explicit_request_moves_version(self):
        # `upgrade` moves everything; `install app` moves only app (L12 ruling).
        self.ok("upgrade")
        self.assertEqual(self.installed("app"), "1.5-1")

    def test_no_transaction_logged_for_read_only_commands(self):
        # LOGGING.md: txn.begin has a dry_run flag, so a dry run may log; list/verify never start a txn.
        n = len(self.real_txns())
        self.assertEqual([r["op"] for r in self.real_txns()], ["install"])
        self.ok("list")
        self.ok("verify")
        self.ok("upgrade", dry_run=True)
        self.assertEqual(len(self.real_txns()), n, "[%s] a read-only command started a real transaction" % CLIENT_OWNER)
        self.ok("upgrade")
        self.assertEqual([r["op"] for r in self.real_txns()], ["install", "upgrade"])

    def test_upgrade_of_nothing_new_is_a_noop_success(self):
        self.ok("upgrade")
        before = self.root_snapshot()
        r = self.ok("upgrade")
        self.assertEqual(self.root_snapshot(), before)


if __name__ == "__main__":
    unittest.main()
