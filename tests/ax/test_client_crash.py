# SPDX-License-Identifier: MIT
"""T039 crash-recovery tests for the ax client (W14).

The client is killed with SIGKILL (and SIGTERM) while a transaction is in
flight, then run again.  Only non-core-dumping signals are used.  Scratch is
under ~/.cache/axiovarn/ax-tests (AX_TEST_TMP), never /tmp, and never a host
root: every run uses `ax --root DIR` on a private directory.

Contract (agents/L12/T039-PLAN.md): `ax --root DIR <cmd>`, exit 0 ok, 1 failure,
2 usage, 3 lock held, 4 trust/verify failure, 5 sandbox refusal; log at
<root>/var/log/ax/ax.jsonl; journal dir <root>/var/lib/ax/journal.

Deterministic kill points use package scripts as a barrier: the script touches
a marker file and waits, the test waits for the marker, then signals the ax
process.  pre-* scripts run before commit; post-* scripts run after the commit
steps (TRANSACTIONS.md phases 7 and 8).  Journal-step-exact kills need a hook
that W05 has not published; those tests skip with that reason.  Tests skip
(never pass) while tools/ax/axclient.py has not landed.
"""
import json
import os
import shutil
import signal
import subprocess
import sys
import time
import unittest

import axtest

CLIENT = os.path.join(axtest.TOOLS, "axclient.py")
INFO = ("Name: %s\nVersion: %s\nArch: x86_64\nSummary: crash test package\n"
        "License: MIT\nMaintainer: Test <t@example.invalid>\n")
WAIT = 20.0


def have_client():
    return os.path.exists(CLIENT)


@unittest.skipUnless(have_client(), "tools/ax/axclient.py has not landed yet (W06)")
class CrashRecoveryTests(unittest.TestCase):
    def setUp(self):
        self.tmp = axtest.mkdtemp("crash-")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.root = os.path.join(self.tmp, "root")
        self.base = os.path.join(self.tmp, "repo")
        self.repo = os.path.join(self.base, "stable", "core", "x86_64")
        os.makedirs(self.repo)
        self.procs = []
        self.addCleanup(self._reap)
        self.axpkg = axtest.load_tool("axpkg")
        self.axrepo = axtest.load_tool("axrepo")
        self.ax("init", must=0)

    def _reap(self):
        for p in self.procs:
            if p.poll() is None:
                p.kill()
            p.wait()
            for s in (p.stdout, p.stderr):
                if s:
                    s.close()

    # ---- helpers
    def env(self, extra=None):
        e = dict(os.environ)
        e["AX_TEST_TMP"] = os.path.dirname(self.tmp)
        e.pop("AX_ROOT", None)
        if extra:
            e.update(extra)
        return e

    def argv(self, *a):
        return [sys.executable, CLIENT, "--root", self.root] + list(a)

    def ax(self, *a, must=None, extra_env=None):
        r = subprocess.run(self.argv(*a), capture_output=True, text=True, env=self.env(extra_env), timeout=120)
        if must is not None and r.returncode != must:
            self.fail("ax %s: exit %d, want %d\n%s%s" % (" ".join(a), r.returncode, must, r.stdout, r.stderr))
        return r

    def build_pkg(self, name, version, scripts=None):
        src = os.path.join(self.tmp, "src-%s-%s" % (name, version))
        os.makedirs(os.path.join(src, "root", "usr", "bin"))
        with open(os.path.join(src, "AXINFO"), "w") as f:
            f.write(INFO % (name, version))
        p = os.path.join(src, "root", "usr", "bin", name)
        with open(p, "w") as f:
            f.write("#!/bin/sh\necho %s %s\n" % (name, version))
        os.chmod(p, 0o755)
        if scripts:
            os.makedirs(os.path.join(src, "scripts"))
            for sname, body in scripts.items():
                sp = os.path.join(src, "scripts", sname)
                with open(sp, "w") as f:
                    f.write("#!/bin/sh\n" + body)
                os.chmod(sp, 0o755)
        r = subprocess.run([sys.executable, os.path.join(axtest.TOOLS, "axpkg.py"), "build", src, "-o", self.repo],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def build_index(self):
        r = subprocess.run([sys.executable, os.path.join(axtest.TOOLS, "axrepo.py"), "index", self.repo,
                            "--repo", "core", "--channel", "stable", "--arch", "x86_64"],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def install_args(self, *pkgs):
        return ["--repo", self.base, "--no-verify", "install"] + list(pkgs)

    def spawn_paused(self, argv_tail, pause_at, tag):
        """Start ax with W05's test-only pause hook; returns (proc, marker).

        ax creates the marker file when it reaches `pause_at` (a phase name or
        commit:N) and then sleeps until killed.  Package scripts are not run in
        phase 1, so the pause hook is the only deterministic kill point."""
        marker = os.path.join(self.tmp, "pause-" + tag)
        env = self.env({"AX_ALLOW_TEST_HOOKS": "1", "AX_TXN_PAUSE_AT": pause_at, "AX_TXN_PAUSE_FILE": marker})
        p = subprocess.Popen(self.argv(*argv_tail), stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                             env=env, start_new_session=True)
        self.procs.append(p)
        end = time.time() + WAIT
        while not os.path.exists(marker):
            if p.poll() is not None:
                self.fail("ax exited %s before pause point %s: %s %s" % (
                    p.returncode, pause_at, p.stdout.read().decode(), p.stderr.read().decode()))
            if time.time() > end:
                self.fail("pause point %s not reached within %ds" % (pause_at, WAIT))
            time.sleep(0.02)
        return p, marker

    def spawn_and_kill(self, argv_tail, pause_at, sig, tag="k"):
        assert sig in (signal.SIGKILL, signal.SIGTERM)  # never a core-dumping signal
        p, marker = self.spawn_paused(argv_tail, pause_at, tag)
        try:
            os.killpg(p.pid, sig)
        except ProcessLookupError:
            pass
        p.wait(timeout=30)
        return p.returncode

    def log_events(self):
        path = os.path.join(self.root, "var", "log", "ax", "ax.jsonl")
        if not os.path.exists(path):
            return []
        out = []
        with open(path, encoding="utf-8") as f:
            for ln in f:
                ln = ln.strip()
                if ln:
                    try:
                        out.append(json.loads(ln))
                    except ValueError:
                        pass  # a torn tail after SIGKILL is allowed; axlog recovers it
        return out

    def listed(self):
        r = self.ax("list", must=0)
        return r.stdout

    def assert_consistent(self):
        """verify passes, no lock left held, no staging left over after recovery."""
        r = self.ax("verify")
        self.assertEqual(r.returncode, 0, "ax verify after recovery: %s%s" % (r.stdout, r.stderr))
        stg = os.path.join(self.root, "var", "lib", "ax", "staging")
        if os.path.isdir(stg):
            self.assertEqual(os.listdir(stg), [], "staging not cleaned after recovery")

    def last_txn_results(self):
        return [e.get("result") for e in self.log_events() if e.get("event") == "txn.end"]

    # ---- helper: results of every txn recorded in the log
    def pkg_present(self, name):
        return name in self.listed()

    def payload(self, name):
        return os.path.join(self.root, "usr", "bin", name)

    def test_sigkill_and_sigterm_at_every_phase_before_commit_abort(self):
        for pause in ("lock", "plan", "download", "verify", "snapshot", "stage"):
            for sig in (signal.SIGKILL, signal.SIGTERM):
                with self.subTest(pause=pause, sig=sig.name):
                    name = "pre%s%s" % (pause, sig.name.lower())
                    self.build_pkg(name, "1.0")
                    self.build_index()
                    rc = self.spawn_and_kill(self.install_args(name), pause, sig, tag=name)
                    self.assertEqual(rc, -sig)
                    self.assertFalse(os.path.exists(self.payload(name)), "payload placed before commit")
                    self.assertNotIn(name, self.listed())
                    # the next mutating command recovers, then succeeds
                    self.ax(*self.install_args(name), must=0)
                    self.assertTrue(os.path.exists(self.payload(name)))
                    self.assertIn(name, self.listed())
                    self.assert_consistent()
                    res = self.last_txn_results()
                    self.assertEqual(res[-1], "ok")
                    if pause != "lock":  # killed before the journal existed: nothing to recover
                        self.assertIn("aborted", res)

    def test_sigkill_and_sigterm_at_every_commit_step_roll_back(self):
        # install of one package with one file: place, dbput -> steps 0 and 1
        for n in (0, 1):
            for sig in (signal.SIGKILL, signal.SIGTERM):
                with self.subTest(step=n, sig=sig.name):
                    name = "cs%d%s" % (n, sig.name.lower())
                    self.build_pkg(name, "1.0")
                    self.build_index()
                    self.spawn_and_kill(self.install_args(name), "commit:%d" % n, sig, tag=name)
                    # before recovery nothing may claim the package is installed unless it fully was
                    self.ax(*self.install_args(name), must=0)
                    res = self.last_txn_results()
                    self.assertIn("rolled_back", res, "recovery of a mid-commit kill must roll back: %r" % res)
                    self.assertEqual(res[-1], "ok")
                    self.assertTrue(os.path.exists(self.payload(name)))
                    self.assertIn(name, self.listed())
                    self.assert_consistent()

    def test_sigkill_after_commit_before_unlock_finishes_ok(self):
        self.build_pkg("late", "1.0")
        self.build_index()
        self.spawn_and_kill(self.install_args("late"), "post", signal.SIGKILL, tag="late")
        self.ax("verify")  # read-only, must not need recovery
        self.ax(*self.install_args("late"), must=0)
        self.assertIn("late", self.listed())
        self.assertTrue(os.path.exists(self.payload("late")))
        self.assert_consistent()
        res = self.last_txn_results()
        self.assertTrue(res[-1] == "ok" and set(res) <= {"ok", "aborted", "rolled_back"}, res)

    def test_kill_during_upgrade_never_leaves_mixed_state(self):
        for n in (0, 1):
            name = "up%d" % n
            with self.subTest(step=n):
                self.build_pkg(name, "1.0")
                self.build_index()
                self.ax(*self.install_args(name), must=0)
                self.build_pkg(name, "2.0")
                self.build_index()
                self.spawn_and_kill(["--repo", self.base, "--no-verify", "upgrade", name], "commit:%d" % n,
                                    signal.SIGKILL, tag=name)
                self.ax("--repo", self.base, "--no-verify", "upgrade", name, must=0)
                with open(self.payload(name)) as f:
                    body = f.read()
                self.assertIn("%s 2.0" % name, self.listed())
                self.assertIn("2.0", body)
                self.assert_consistent()
                self.assertIn("rolled_back", self.last_txn_results())

    def snapshot_dirs(self):
        d = os.path.join(self.root, "var", "lib", "ax", "snapshots")
        return sorted(os.listdir(d)) if os.path.isdir(d) else []

    def assert_snapshots_complete_or_absent(self):
        """manifest.json is written last: a snapshot dir has a valid manifest or none at all."""
        for t in self.snapshot_dirs():
            mp = os.path.join(self.root, "var", "lib", "ax", "snapshots", t, "manifest.json")
            if os.path.exists(mp):
                with open(mp, encoding="utf-8") as f:
                    json.load(f)  # raises on a torn manifest

    def test_kill_around_snapshot_leaves_complete_or_absent_snapshot(self):
        for pause in ("snapshot", "stage", "commit:0"):
            for sig in (signal.SIGKILL, signal.SIGTERM):
                with self.subTest(pause=pause, sig=sig.name):
                    name = "sn%s%s" % (pause.replace(":", ""), sig.name.lower())
                    self.build_pkg(name, "1.0")
                    self.build_index()
                    self.spawn_and_kill(self.install_args(name), pause, sig, tag=name)
                    self.assert_snapshots_complete_or_absent()
                    if pause != "snapshot":  # snapshot phase is done by then: not vacuous
                        self.assertTrue(self.snapshot_dirs(), "no snapshot dir after kill at %s" % pause)
                    self.ax(*self.install_args(name), must=0)
                    self.assert_snapshots_complete_or_absent()
                    self.assertIn(name, self.listed())
                    self.assert_consistent()
                    self.assertEqual(self.last_txn_results()[-1], "ok")

    def test_kill_during_install_name_upgrade_then_install_again(self):
        for n in (0, 1):
            name = "iu%d" % n
            with self.subTest(step=n):
                self.build_pkg(name, "1.0")
                self.build_index()
                self.ax(*self.install_args(name), must=0)
                self.build_pkg(name, "2.0")
                self.build_index()
                self.spawn_and_kill(self.install_args(name), "commit:%d" % n, signal.SIGKILL, tag=name)
                self.assert_snapshots_complete_or_absent()
                self.ax(*self.install_args(name), must=0)  # `install NAME` upgrades (W06 fe1eb33c)
                with open(self.payload(name)) as f:
                    body = f.read()
                self.assertIn("%s 2.0" % name, self.listed())
                self.assertIn("2.0", body)
                self.assert_consistent()
                self.assertIn("rolled_back", self.last_txn_results())

    def test_killed_client_does_not_leave_lock_held(self):
        self.build_pkg("lk", "1.0")
        self.build_index()
        self.spawn_and_kill(self.install_args("lk"), "commit:0", signal.SIGKILL, tag="lk")
        r = self.ax("remove", "no-such-pkg")
        self.assertNotEqual(r.returncode, 3, "lock still held after SIGKILL: %s%s" % (r.stdout, r.stderr))

    def test_live_lock_holder_gives_exit_3_and_readonly_still_works(self):
        self.build_pkg("holdme", "1.0")
        self.build_pkg("other", "1.0")
        self.build_index()
        p, _m = self.spawn_paused(self.install_args("holdme"), "commit:0", "held")
        try:
            r = self.ax(*self.install_args("other"))
            self.assertEqual(r.returncode, 3, "second mutating ax: %s%s" % (r.stdout, r.stderr))
            self.assertEqual(self.ax("list").returncode, 0)
            self.assertEqual(self.ax("verify").returncode, 0)
        finally:
            os.killpg(p.pid, signal.SIGKILL)
            p.wait(timeout=30)
        self.assertNotIn("other", self.listed())

    def test_pause_hook_is_ignored_without_allow_flag(self):
        self.build_pkg("nohook", "1.0")
        self.build_index()
        marker = os.path.join(self.tmp, "nohook-marker")
        r = self.ax(*self.install_args("nohook"), must=0,
                    extra_env={"AX_TXN_PAUSE_AT": "commit:0", "AX_TXN_PAUSE_FILE": marker})
        self.assertFalse(os.path.exists(marker), "pause hook fired without AX_ALLOW_TEST_HOOKS=1")


if __name__ == "__main__":
    unittest.main()
