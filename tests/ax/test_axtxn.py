#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axtxn engine tests with a fake in-memory/dir backend (real stage/db: W04/W03 tests)."""
import fcntl, os, shutil, sys, tempfile, unittest
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../tools/ax"))
import axtxn, axlog

BASE = os.environ.get("AX_TEST_TMP") or os.path.expanduser("~/.cache/axiovarn/ax-tests")


class Fake(object):
    def __init__(self, root, pkgs):
        self.root, self.pkgs, self.db, self.dbf = root, pkgs, {}, {}
        self.verify_result = (True, None, None, "signed")
    def plan(self, op, targets):
        out = []
        for t in targets:
            if op == "remove":
                out.append(dict(name=t, version="1", action="remove"))
            else:
                out.append(dict(name=t, version="1", archive=t, sha256="0", repo="r", channel="stable",
                                reason="explicit", action="install"))
        return out
    def fetch(self, it): return it["name"]
    def verify(self, it, path): return self.verify_result
    def extract(self, it, path, sd):
        fl = [dict(rel=r, kind="f", mode=0o644, sha256="x", config=False) for r in self.pkgs[it["name"]]]
        return {"info": {"name": it["name"], "version": "1"}, "files": fl}
    def owner_of(self, rel):
        for n, fs in self.dbf.items():
            if rel in [f[0] for f in fs]: return n
    def get(self, n): return self.db.get(n)
    def files(self, n): return self.dbf.get(n, [])
    def db_prev(self, n):
        return {"info": self.db[n], "files": [list(f) for f in self.dbf[n]]} if n in self.db else None
    def db_put(self, n, man, item, txn):
        self.db[n] = dict(man["info"]); self.dbf[n] = [(f["rel"], f["sha256"], f["mode"]) for f in man["files"]]
    def db_restore(self, n, prev):
        self.db[n] = prev["info"]; self.dbf[n] = [tuple(f) for f in prev["files"]]
    def db_delete(self, n): self.db.pop(n, None); self.dbf.pop(n, None)
    def _p(self, rel): return os.path.join(self.root, rel)
    def place(self, e, sd, undo):
        p = self._p(e["rel"]); os.makedirs(os.path.dirname(p), exist_ok=True)
        if os.path.exists(p):
            os.makedirs(undo, exist_ok=True); shutil.move(p, os.path.join(undo, e["rel"].replace("/", "_")))
        with open(p, "w") as f: f.write("new")
    def unplace(self, rel, undo):
        p = self._p(rel)
        if os.path.exists(p):
            os.makedirs(undo, exist_ok=True); shutil.move(p, os.path.join(undo, rel.replace("/", "_")))
    def undo_place(self, rel, undo):
        p, u = self._p(rel), os.path.join(undo, rel.replace("/", "_"))
        if os.path.exists(p): os.unlink(p)
        if os.path.exists(u): shutil.move(u, p)
    def undo_unplace(self, rel, undo):
        u = os.path.join(undo, rel.replace("/", "_"))
        if os.path.exists(u): shutil.move(u, self._p(rel))


def _child(root):
    b = Fake(root, {"a": ["usr/bin/a"], "b": ["usr/bin/b"]})
    axtxn.Txn(root, "install", ["a", "b"], b, fsync=False).run()


class T(unittest.TestCase):
    def setUp(self):
        os.makedirs(BASE, exist_ok=True)
        self.root = tempfile.mkdtemp(prefix="w05-", dir=BASE)
        self.b = Fake(self.root, {"a": ["usr/bin/a"], "b": ["usr/bin/b", "etc/b.conf"]})
    def tearDown(self): shutil.rmtree(self.root, ignore_errors=True)
    def run_t(self, op, t, **kw):
        return axtxn.Txn(self.root, op, t, self.b, fsync=False, **kw).run()
    def events(self):
        return [r["event"] for r in axlog.read_log(axtxn.paths(self.root)["log"])]
    def end(self):
        return [r for r in axlog.read_log(axtxn.paths(self.root)["log"]) if r["event"] == "txn.end"][-1]

    def test_install_remove(self):
        r = self.run_t("install", ["a", "b"])
        self.assertEqual((r.result, r.exit), ("ok", 0))
        self.assertTrue(os.path.exists(os.path.join(self.root, "usr/bin/a")))
        self.assertEqual(sorted(self.b.db), ["a", "b"])
        r = self.run_t("remove", ["a"])
        self.assertEqual(r.result, "ok")
        self.assertFalse(os.path.exists(os.path.join(self.root, "usr/bin/a")))
        self.assertEqual(axlog.validate_file(axtxn.paths(self.root)["log"]), [])

    def test_dry_run(self):
        r = self.run_t("install", ["a"], dry_run=True)
        self.assertEqual(r.result, "ok"); self.assertEqual(self.b.db, {})

    def test_verify_fail_touches_nothing(self):
        self.b.verify_result = (False, "E_VERIFY", "bad sig", "signed")
        r = self.run_t("install", ["a"])
        self.assertEqual((r.result, r.code, r.exit), ("failed", "E_VERIFY", 4))
        self.assertFalse(os.path.exists(os.path.join(self.root, "usr/bin/a")))
        pv = [x for x in axlog.read_log(axtxn.paths(self.root)["log"]) if x["event"] == "pkg.verify"][-1]
        self.assertEqual((pv["ok"], pv["reason"]), (False, "bad sig"))

    def test_lock_held(self):
        p = axtxn.paths(self.root)["lock"]; os.makedirs(os.path.dirname(p))
        fd = os.open(p, os.O_RDWR | os.O_CREAT); fcntl.flock(fd, fcntl.LOCK_EX)
        try:
            r = self.run_t("install", ["a"])
        finally: os.close(fd)
        self.assertEqual((r.code, r.exit), ("E_LOCK", 3))

    def test_rollback_midcommit(self):
        self.run_t("install", ["a"])
        r = self.run_t("install", ["b"], fail_at="commit:1")
        self.assertEqual((r.result, r.code), ("rolled_back", "E_INTERNAL"))
        self.assertFalse(os.path.exists(os.path.join(self.root, "usr/bin/b")))
        self.assertFalse(os.path.exists(os.path.join(self.root, "etc/b.conf")))
        self.assertEqual(sorted(self.b.db), ["a"])
        self.assertEqual(self.end()["result"], "rolled_back")

    def test_rollback_remove(self):
        self.run_t("install", ["a"])
        n = len(self.b.files("a")) + 0
        r = self.run_t("remove", ["a"], fail_at="commit:1")  # after unplace, before dbdel
        self.assertEqual(r.result, "rolled_back")
        self.assertTrue(os.path.exists(os.path.join(self.root, "usr/bin/a")))
        self.assertIn("a", self.b.db)

    def test_conflict(self):
        self.run_t("install", ["a"])
        self.b.pkgs["b"] = ["usr/bin/a"]
        r = self.run_t("install", ["b"])
        self.assertEqual((r.result, r.code), ("failed", "E_CONFLICT"))

    def test_crash_recovery(self):
        self.run_t("install", ["a"])
        # simulate crash: journal left in commit with step 0 done and file placed
        t = axtxn.Txn(self.root, "install", ["b"], self.b, fsync=False)
        t.lock.take(t.txn); os.makedirs(t.p["journal"], exist_ok=True)
        t.log.begin("install", ["b"]); t.j = {"v":1,"txn":t.txn,"op":"install","targets":["b"],"pid":1,"state":"running","phase":"commit","items":[],"steps":[]}
        t.items = t.b.plan("install", ["b"]); t.items[0]["path"]="b"
        t._stage(); t.j["phase"] = "commit"; t.undo = os.path.join(t.p["snapshots"], t.txn, "undo")
        t.b.place(t.plan_steps[0]["entry"], "", t.undo); t.j["steps"][0]["started"] = True; t.j["steps"][0]["done"] = True; t._save()
        t.lock.release(); t.log.close()
        self.assertTrue(os.path.exists(os.path.join(self.root, "usr/bin/b")))
        out = axtxn.recover(self.root, self.b)
        self.assertEqual([x[1] for x in out], ["rolled_back"])
        self.assertFalse(os.path.exists(os.path.join(self.root, "usr/bin/b")))

class Pause(unittest.TestCase):
    setUp, tearDown, run_t, events = T.setUp, T.tearDown, T.run_t, T.events

    def test_pause_kill_recover(self):
        import signal, subprocess, time
        pf = os.path.join(self.root, "paused")
        env = dict(os.environ, AX_ALLOW_TEST_HOOKS="1", AX_TXN_PAUSE_AT="commit:1", AX_TXN_PAUSE_FILE=pf)
        pr = subprocess.Popen([sys.executable, "-I", os.path.abspath(__file__), "child", self.root], env=env)
        try:
            for _ in range(100):
                if os.path.exists(pf): break
                time.sleep(0.1)
            self.assertTrue(os.path.exists(pf))
            self.assertTrue(os.path.exists(os.path.join(self.root, "usr/bin/a")))
            pr.send_signal(signal.SIGKILL)
        finally:
            pr.kill(); pr.wait()
        out = axtxn.recover(self.root, self.b)
        self.assertEqual([x[1] for x in out], ["rolled_back"])
        self.assertFalse(os.path.exists(os.path.join(self.root, "usr/bin/a")))
        self.assertIn("test.hook", self.events())
        self.assertEqual(axlog.validate_file(axtxn.paths(self.root)["log"]), [])

    def test_hook_ignored_without_allow(self):
        os.environ.pop("AX_ALLOW_TEST_HOOKS", None)
        os.environ["AX_TXN_PAUSE_AT"] = "commit:0"; os.environ["AX_TXN_PAUSE_FILE"] = os.path.join(self.root, "x")
        try:
            r = self.run_t("install", ["a"])
        finally:
            del os.environ["AX_TXN_PAUSE_AT"]; del os.environ["AX_TXN_PAUSE_FILE"]
        self.assertEqual(r.result, "ok")


if __name__ == "__main__":
    if len(sys.argv) > 2 and sys.argv[1] == "child":
        _child(sys.argv[2]); sys.exit(0)
    unittest.main()
