# SPDX-License-Identifier: MIT
"""SIGKILL/SIGTERM at every journal step of axtxn, then recovery (T039, W14).

A child process runs a real axtxn.Txn with a file-backed fake backend whose
hooks hang at a chosen point (touch a marker, sleep).  The test waits for the
marker, signals the child with SIGKILL or SIGTERM (never a core-dumping
signal), then runs axtxn.recover() in the test process and checks that the
tree and the db are exactly the pre-transaction state (rolled_back / aborted)
or the post-state (ok).  Scratch lives under ~/.cache/axiovarn/ax-tests.

Each step is killed twice: before its side effect and after the side effect but
before the journal marks it done (the hardest window).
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

axtxn = axtest.load_tool("axtxn")
axlog = axtest.load_tool("axlog")
HERE = os.path.dirname(os.path.abspath(__file__))
WAIT = 20.0
PKGS = {"a": ["usr/bin/a"], "b": ["usr/bin/b", "etc/b.conf"]}


class FileBackend(object):
    """axtxn Backend whose db is a JSON file in the root, so it survives a kill."""

    def __init__(self, root, hang=None):
        self.root = root
        self.hang = hang  # (kind, index, when, marker) or None
        self.calls = 0
        self.dbpath = os.path.join(root, "dbstate.json")

    # -- hang machinery
    def _hook(self, when):
        if self.hang is None:
            return
        kind, idx, w, marker = self.hang
        if kind != "step":
            return
        if w == when and self.calls == idx:
            open(marker, "w").close()
            time.sleep(600)

    def _step(self, fn):
        self._hook("before")
        fn()
        self._hook("after")
        self.calls += 1

    def _phase_hang(self, name):
        if self.hang and self.hang[0] == name:
            open(self.hang[3], "w").close()
            time.sleep(600)

    # -- db
    def _load(self):
        if os.path.exists(self.dbpath):
            with open(self.dbpath) as f:
                return json.load(f)
        return {"db": {}, "files": {}}

    def _store(self, d):
        tmp = self.dbpath + ".tmp"
        with open(tmp, "w") as f:
            json.dump(d, f)
        os.replace(tmp, self.dbpath)

    def plan(self, op, targets):
        out = []
        for t in targets:
            if op == "remove":
                out.append(dict(name=t, version="1", action="remove"))
            else:
                out.append(dict(name=t, version="1", archive=t, sha256="0", repo="r", channel="stable",
                                reason="explicit", action="install"))
        return out

    def fetch(self, it):
        self._phase_hang("download")
        return it["name"]

    def verify(self, it, path):
        self._phase_hang("verify")
        return (True, None, None, "signed")

    def extract(self, it, path, sd):
        self._phase_hang("stage")
        fl = [dict(rel=r, kind="f", mode=0o644, sha256="x", config=False) for r in PKGS[it["name"]]]
        return {"info": {"name": it["name"], "version": "1"}, "files": fl}

    def owner_of(self, rel):
        d = self._load()
        for n, fs in d["files"].items():
            if rel in [f[0] for f in fs]:
                return n

    def get(self, n):
        return self._load()["db"].get(n)

    def files(self, n):
        return [tuple(f) for f in self._load()["files"].get(n, [])]

    def db_prev(self, n):
        d = self._load()
        return {"info": d["db"][n], "files": d["files"][n]} if n in d["db"] else None

    def db_put(self, n, man, item, txn):
        def go():
            d = self._load()
            d["db"][n] = dict(man["info"], reason=item.get("reason", "explicit"))
            d["files"][n] = [[f["rel"], f["sha256"], f["mode"]] for f in man["files"]]
            self._store(d)
        self._step(go)

    def db_restore(self, n, prev):
        d = self._load()
        d["db"][n], d["files"][n] = prev["info"], prev["files"]
        self._store(d)

    def db_delete(self, n):
        def go():
            d = self._load()
            d["db"].pop(n, None)
            d["files"].pop(n, None)
            self._store(d)
        self._step(go)

    def _p(self, rel):
        return os.path.join(self.root, rel)

    def place(self, e, sd, undo):
        def go():
            p = self._p(e["rel"])
            os.makedirs(os.path.dirname(p), exist_ok=True)
            if os.path.exists(p):
                os.makedirs(undo, exist_ok=True)
                shutil.move(p, os.path.join(undo, e["rel"].replace("/", "_")))
            with open(p, "w") as f:
                f.write("new")
        self._step(go)

    def unplace(self, rel, undo):
        def go():
            p = self._p(rel)
            if os.path.exists(p):
                os.makedirs(undo, exist_ok=True)
                shutil.move(p, os.path.join(undo, rel.replace("/", "_")))
        self._step(go)

    def undo_place(self, rel, undo):
        p, u = self._p(rel), os.path.join(undo, rel.replace("/", "_"))
        if os.path.exists(p):
            os.unlink(p)
        if os.path.exists(u):
            shutil.move(u, p)

    def undo_unplace(self, rel, undo):
        u = os.path.join(undo, rel.replace("/", "_"))
        if os.path.exists(u):
            shutil.move(u, self._p(rel))


def child_main(argv):
    """Entry point of the victim process: python -c 'import test_axtxn_crash as m; m.child_main(...)'."""
    root, op, targets, hang_json = argv[0], argv[1], argv[2].split(","), argv[3]
    hang = json.loads(hang_json) if hang_json != "-" else None
    b = FileBackend(root, tuple(hang) if hang else None)
    # calls counted per-transaction in the victim only
    r = axtxn.Txn(root, op, targets, b, fsync=True).run()
    print("child finished", r)


def snapshot_tree(root):
    """Sorted payload files with content, plus the db: everything recovery must restore."""
    out = {}
    for base in ("usr", "etc"):
        for dp, _dn, fn in os.walk(os.path.join(root, base)):
            for f in fn:
                p = os.path.join(dp, f)
                with open(p) as fh:
                    out[os.path.relpath(p, root)] = fh.read()
    dbp = os.path.join(root, "dbstate.json")
    db = None
    if os.path.exists(dbp):
        with open(dbp) as f:
            db = json.load(f)
    return out, db


class KillAtStepTests(unittest.TestCase):
    def setUp(self):
        self.tmp = axtest.mkdtemp("txnkill-")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.root = os.path.join(self.tmp, "root")
        os.makedirs(self.root)
        self.procs = []
        self.addCleanup(self._reap)

    def _reap(self):
        for p in self.procs:
            if p.poll() is None:
                p.kill()
            p.wait()
            for s in (p.stdout, p.stderr):
                if s:
                    s.close()

    def run_ok(self, op, targets):
        b = FileBackend(self.root)
        r = axtxn.Txn(self.root, op, targets, b, fsync=False).run()
        self.assertEqual(r.result, "ok", r)

    def kill_child(self, op, targets, hang, sig):
        marker = os.path.join(self.tmp, "m-%d" % len(self.procs))
        h = list(hang) + [marker]
        code = "import sys; sys.path.insert(0, %r); import test_axtxn_crash as m; m.child_main(sys.argv[1:])" % HERE
        p = subprocess.Popen([sys.executable, "-c", code, self.root, op, ",".join(targets), json.dumps(h)],
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE, start_new_session=True,
                             env=dict(os.environ, PYTHONPATH=axtest.TOOLS + os.pathsep + HERE))
        self.procs.append(p)
        end = time.time() + WAIT
        while not os.path.exists(marker):
            if p.poll() is not None:
                self.fail("victim exited %s before the hang point %r: %s %s"
                          % (p.returncode, hang, p.stdout.read().decode(), p.stderr.read().decode()))
            if time.time() > end:
                self.fail("hang point %r not reached" % (hang,))
            time.sleep(0.01)
        self.assertIn(sig, (signal.SIGKILL, signal.SIGTERM))
        os.killpg(p.pid, sig)
        p.wait(timeout=30)
        self.assertEqual(p.returncode, -sig)

    def recover(self):
        return axtxn.recover(self.root, FileBackend(self.root), None)

    def assert_clean(self):
        p = axtxn.paths(self.root)
        stg = p["staging"]
        if os.path.isdir(stg):
            self.assertEqual(os.listdir(stg), [], "staging left behind")
        # lock must be takeable again
        r = axtxn.Txn(self.root, "install", ["a"], FileBackend(self.root), fsync=False, dry_run=True).run()
        self.assertNotEqual(r.code, "E_LOCK", "lock still held after recovery")
        self.assertEqual(axlog.validate_file(p["log"]) if os.path.exists(p["log"]) else [], [] ,
                         "log invalid after crash+recovery (torn tail should have been recovered)")

    def _sweep(self, op, targets, nsteps, prestate_cb):
        for sig in (signal.SIGKILL, signal.SIGTERM):
            for when in ("before", "after"):
                for n in range(nsteps):
                    with self.subTest(op=op, step=n, when=when, sig=sig.name):
                        # fresh tree per case
                        shutil.rmtree(self.root, True)
                        os.makedirs(self.root)
                        prestate_cb()
                        before = snapshot_tree(self.root)
                        self.kill_child(op, targets, ("step", n, when), sig)
                        out = self.recover()
                        results = [x[1] for x in out]
                        self.assertEqual(results, ["rolled_back"], "recovery results %r" % (results,))
                        self.assertEqual(snapshot_tree(self.root), before,
                                         "tree/db differ from pre-transaction state after recovery")
                        self.assert_clean()
                        # a second recover finds nothing to do
                        self.assertEqual(self.recover(), [])

    def test_install_killed_at_every_commit_step_rolls_back(self):
        # install b = place usr/bin/b, place etc/b.conf, dbput b  -> 3 steps
        self._sweep("install", ["b"], 3, lambda: self.run_ok("install", ["a"]))

    def test_remove_killed_at_every_commit_step_rolls_back(self):
        # remove b = unplace x2, dbdel b -> 3 steps
        self._sweep("remove", ["b"], 3, lambda: self.run_ok("install", ["a", "b"]))

    def test_killed_before_commit_phases_recover_as_aborted(self):
        for phase in ("download", "verify", "stage"):
            for sig in (signal.SIGKILL, signal.SIGTERM):
                with self.subTest(phase=phase, sig=sig.name):
                    shutil.rmtree(self.root, True)
                    os.makedirs(self.root)
                    self.run_ok("install", ["a"])
                    before = snapshot_tree(self.root)
                    self.kill_child("install", ["b"], (phase, 0, "before"), sig)
                    out = self.recover()
                    self.assertEqual([x[1] for x in out], ["aborted"], out)
                    self.assertEqual(snapshot_tree(self.root), before)
                    self.assert_clean()

    def test_rerun_after_kill_completes_the_install(self):
        self.run_ok("install", ["a"])
        self.kill_child("install", ["b"], ("step", 1, "after"), signal.SIGKILL)
        # a normal mutating run must perform recovery itself, then proceed
        b = FileBackend(self.root)
        r = axtxn.Txn(self.root, "install", ["b"], b, fsync=False).run()
        self.assertEqual(r.result, "ok", r)
        files, db = snapshot_tree(self.root)
        self.assertIn("usr/bin/b", files)
        self.assertIn("etc/b.conf", files)
        self.assertIn("b", db["db"])
        ends = [e.get("result") for e in axlog.read_log(axtxn.paths(self.root)["log"]) if e["event"] == "txn.end"]
        self.assertEqual(ends[-1], "ok")
        self.assertIn("rolled_back", ends)

    def test_second_client_during_hung_commit_gets_lock_error(self):
        # victim is alive and hung inside commit: it holds the flock
        marker = os.path.join(self.tmp, "held")
        code = "import sys; sys.path.insert(0, %r); import test_axtxn_crash as m; m.child_main(sys.argv[1:])" % HERE
        p = subprocess.Popen([sys.executable, "-c", code, self.root, "install", "b",
                              json.dumps(["step", 0, "before", marker])],
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE, start_new_session=True,
                             env=dict(os.environ, PYTHONPATH=axtest.TOOLS + os.pathsep + HERE))
        self.procs.append(p)
        end = time.time() + WAIT
        while not os.path.exists(marker) and time.time() < end:
            time.sleep(0.01)
        self.assertTrue(os.path.exists(marker))
        try:
            r = axtxn.Txn(self.root, "install", ["a"], FileBackend(self.root), fsync=False).run()
            self.assertEqual((r.code, r.exit), ("E_LOCK", 3))
        finally:
            os.killpg(p.pid, signal.SIGKILL)
            p.wait(timeout=30)
        # after the holder is dead the lock is free and recovery handles its journal
        self.assertEqual([x[1] for x in self.recover()], ["rolled_back"])


if __name__ == "__main__":
    unittest.main()
