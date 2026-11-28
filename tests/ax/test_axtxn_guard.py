#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axtxn path guard: nothing outside the root is ever removed, renamed or written."""
import json, os, shutil, sys, tempfile, unittest
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../tools/ax"))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import axtxn, axlog
from test_axtxn import Fake, BASE


def rd(p):
    with open(p) as f:
        return f.read()


class Guard(unittest.TestCase):
    def setUp(self):
        os.makedirs(BASE, exist_ok=True)
        self.d = tempfile.mkdtemp(prefix="w05g-", dir=BASE)
        self.root = os.path.join(self.d, "root"); os.mkdir(self.root)
        self.out = os.path.join(self.d, "outside"); os.mkdir(self.out)
        with open(os.path.join(self.out, "victim"), "w") as f: f.write("keep")
        self.b = Fake(self.root, {"a": ["usr/bin/a"]})

    def tearDown(self): shutil.rmtree(self.d, ignore_errors=True)

    def victim_ok(self):
        self.assertEqual(rd(os.path.join(self.out, "victim")), "keep")

    def run_t(self, op, t, **kw):
        return axtxn.Txn(self.root, op, t, self.b, fsync=False, **kw).run()

    def test_helpers_refuse_outside_paths(self):
        for fn, args in ((axtxn._rmtree, (self.out,)), (axtxn._rmtree, (self.root,)),
                         (axtxn._rename, (self.out, os.path.join(self.root, "x"))),
                         (axtxn._rename, (os.path.join(self.root, "x"), self.out + "2")),
                         (axtxn._mkdirs, (os.path.join(self.d, "new"),))):
            with self.assertRaises(axtxn.TxnError) as c: fn(self.root, *args)
            self.assertEqual(c.exception.code, "E_SANDBOX")
        self.victim_ok(); self.assertFalse(os.path.exists(os.path.join(self.d, "new")))

    def test_dotdot_and_symlink_escape_refused(self):
        os.symlink(self.out, os.path.join(self.root, "link"))
        for p in (os.path.join(self.root, "..", "outside"), os.path.join(self.root, "link"),
                  os.path.join(self.root, "link", "victim")):
            with self.assertRaises(axtxn.TxnError): axtxn._rmtree(self.root, p)
        self.victim_ok()

    def test_backend_item_name_outside_is_refused(self):
        for bad in ("../outside", "../../outside", "a/../../outside", "/abs"):
            r = self.run_t("remove", [bad])
            self.assertEqual((r.result, r.code, r.exit), ("failed", "E_SANDBOX", 5), (bad, r))
        self.victim_ok()

    def test_symlinked_state_dir_is_refused(self):
        os.makedirs(os.path.join(self.root, "var/lib/ax"))
        os.symlink(self.out, os.path.join(self.root, "var/lib/ax/staging"))
        r = self.run_t("install", ["a"])
        self.assertEqual((r.result, r.code), ("failed", "E_SANDBOX"), r)
        self.victim_ok(); self.assertEqual(os.listdir(self.out), ["victim"])
        self.assertFalse(os.path.exists(os.path.join(self.root, "usr/bin/a")))

    def test_symlinked_var_lib_creates_nothing_outside(self):
        os.makedirs(os.path.join(self.root, "var"))
        os.symlink(self.out, os.path.join(self.root, "var/lib"))
        for op, tg in (("install", ["a"]), ("remove", ["a"])):
            r = self.run_t(op, tg)
            self.assertEqual((r.result, r.code, r.exit), ("failed", "E_SANDBOX", 5), r)
        with self.assertRaises(axtxn.TxnError) as c: axtxn.recover(self.root, self.b)
        self.assertEqual(c.exception.code, "E_SANDBOX")
        self.assertEqual(os.listdir(self.out), ["victim"]); self.victim_ok()
        self.assertFalse(os.path.exists(os.path.join(self.root, "usr/bin/a")))

    def test_symlinked_state_subdirs_create_nothing_outside(self):
        for sub in ("journal", "snapshots", "lock"):
            base = os.path.join(self.root, "var/lib/ax"); os.makedirs(base, exist_ok=True)
            link = os.path.join(base, sub)
            target = self.out if sub != "lock" else os.path.join(self.out, "victim")
            os.symlink(target, link)
            r = self.run_t("install", ["a"])
            self.assertEqual((r.result, r.code, r.exit), ("failed", "E_SANDBOX", 5), (sub, r))
            os.unlink(link)
            self.assertEqual(os.listdir(self.out), ["victim"], sub); self.victim_ok()

    def test_symlinked_var_log_is_refused_for_default_log(self):
        os.makedirs(os.path.join(self.root, "var"))
        os.symlink(self.out, os.path.join(self.root, "var/log"))
        with self.assertRaises(axtxn.TxnError) as c: self.run_t("install", ["a"])
        self.assertEqual(c.exception.code, "E_SANDBOX")
        self.assertEqual(os.listdir(self.out), ["victim"])

    def test_symlinked_hook_dir_is_refused(self):
        os.makedirs(os.path.join(self.root, "var/lib/ax/scripts"))
        os.symlink(self.out, os.path.join(self.root, "var/lib/ax/scripts/pkg"))
        undo = os.path.join(self.root, "var/lib/ax/snapshots/T/undo")
        with self.assertRaises(axtxn.TxnError): axtxn._hooks_del(self.root, undo, "pkg")
        with self.assertRaises(axtxn.TxnError): axtxn._hooks_undo(self.root, undo, "pkg")
        with self.assertRaises(axtxn.TxnError): axtxn._hooks_del(self.root, undo, "../pkg")
        self.victim_ok()

    def test_planted_journal_with_unsafe_txn_is_refused_by_recover(self):
        jd = os.path.join(self.root, "var/lib/ax/journal"); os.makedirs(jd)
        for fname, txn in (("evil.json", "evil"), ("20261128T010101Z-abcdef.json", "../../../outside"),
                           ("20261128T010101Z-abcdef.json", "20261128T010101Z-000000")):
            with open(os.path.join(jd, fname), "w") as f:
                json.dump({"v": 1, "txn": txn, "state": "running", "phase": "stage", "steps": []}, f)
            with self.assertRaises(axtxn.TxnError) as c: axtxn.recover(self.root, self.b)
            self.assertEqual(c.exception.code, "E_SANDBOX")
            os.unlink(os.path.join(jd, fname))
        self.victim_ok(); self.assertEqual(os.listdir(self.out), ["victim"])

    def test_normal_transaction_still_works(self):
        r = self.run_t("install", ["a"]); self.assertEqual(r.result, "ok", r)
        r = self.run_t("remove", ["a"]); self.assertEqual(r.result, "ok", r)


if __name__ == "__main__":
    unittest.main()
