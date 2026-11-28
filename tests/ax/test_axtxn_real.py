#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""axtxn wired to the real axsandbox, axdb, axstage, and axpkg-built packages (skips if a module is missing)."""
import os, shutil, sys, tempfile, unittest
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../tools/ax"))
try:
    import axtxn, axlog, axpkg, axsandbox, axdb, axstage
    MISSING = None
except ImportError as e:
    MISSING = str(e)

BASE = os.environ.get("AX_TEST_TMP") or os.path.expanduser("~/.cache/axiovarn/ax-tests")


def rd(p):
    with open(p) as fh:
        return fh.read()


class Real(object):
    def __init__(self, root, pkgs):
        self.sb = axsandbox.Root(root)
        self.root, self.pkgs, self.vers = root, pkgs, {}
        db = axdb.Db(self.sb); db.init()
        self.dbad, self.stad = axtxn.DbAdapter(db), axtxn.StageAdapter(root)
    def plan(self, op, targets):
        if op == "remove":
            return [dict(name=t, version="1", action="remove") for t in targets]
        return [dict(name=t, version=self.vers.get(t, "1"), archive=self.pkgs[t], sha256="0", repo="r", channel="stable",
                     reason="explicit", action="install") for t in targets]
    def fetch(self, it): return it["archive"]
    def verify(self, it, path): return (True, None, None, "hash-only")
    def __getattr__(self, n):
        for o in (self.dbad, self.stad):
            if hasattr(o, n): return getattr(o, n)
        raise AttributeError(n)


@unittest.skipIf(MISSING, "modules missing: %s" % MISSING)
class T(unittest.TestCase):
    def setUp(self):
        os.makedirs(BASE, exist_ok=True)
        self.d = tempfile.mkdtemp(prefix="w05r-", dir=BASE)
        self.root = os.path.join(self.d, "root"); os.mkdir(self.root); axsandbox.init_root(self.root)
        self.pk = {}
        for n, ver in (("hello", "1"), ("hello2", "2")):
            src = os.path.join(self.d, "src-" + n); os.makedirs(src + "/root/usr/bin")
            name = "hello"
            with open(src + "/AXINFO", "w") as f:
                f.write("Format: 1\nName: hello\nVersion: %s\nArch: any\nSummary: x\nLicense: MIT\nMaintainer: t <t@example.com>\n" % ver)
            with open(src + "/root/usr/bin/hello", "w") as f: f.write("v" + ver)
            os.makedirs(src + "/root/etc")
            with open(src + "/root/etc/hello.conf", "w") as f: f.write("conf" + ver)
            with open(src + "/AXCONFIG", "w") as f: f.write("/etc/hello.conf\n")
            os.chmod(src + "/root/usr/bin/hello", 0o755)
            self.pk[n] = axpkg.build(src, self.d)
        self.b = Real(self.root, {"hello": self.pk["hello"], "hello2": self.pk["hello"]})
    def tearDown(self): shutil.rmtree(self.d, ignore_errors=True)
    def run_t(self, op, t, **kw):
        return axtxn.Txn(self.root, op, t, self.b, fsync=False, **kw).run()

    def test_install_upgrade_remove_and_rollback(self):
        f = os.path.join(self.root, "usr/bin/hello")
        r = self.run_t("install", ["hello"]); self.assertEqual((r.result, r.code), ("ok", None), r)
        self.assertEqual(rd(f), "v1")
        self.assertEqual(self.b.owner_of("usr/bin/hello"), "hello")
        self.b.pkgs["hello"] = self.pk["hello2"]
        r = self.run_t("install", ["hello"], fail_at="commit:1"); self.assertEqual(r.result, "rolled_back", r)
        self.assertEqual(rd(f), "v1"); self.assertEqual(self.b.get("hello")["version"], "1")
        r = self.run_t("install", ["hello"]); self.assertEqual(r.result, "ok", r)
        self.assertEqual(rd(f), "v2"); self.assertEqual(self.b.get("hello")["version"], "2")
        r = self.run_t("remove", ["hello"]); self.assertEqual(r.result, "ok", r)
        self.assertFalse(os.path.exists(f)); self.assertIsNone(self.b.get("hello"))
        self.assertEqual(axlog.validate_file(axtxn.paths(self.root)["log"]), [])

    def _mkpkg(self, name, files, scripts=None, ver="1"):
        src = os.path.join(self.d, "src-%s-%s" % (name, ver)); os.makedirs(src + "/root")
        for hk, body in (scripts or {}).items():
            os.makedirs(src + "/scripts", exist_ok=True)
            with open(src + "/scripts/" + hk, "w") as f: f.write("#!/bin/sh\n" + body + "\n")
            os.chmod(src + "/scripts/" + hk, 0o755)
        with open(src + "/AXINFO", "w") as f:
            f.write("Format: 1\nName: %s\nVersion: %s\nArch: any\nSummary: x\nLicense: MIT\nMaintainer: t <t@example.com>\n" % (name, ver))
        for rel, txt in files.items():
            p = os.path.join(src, "root", rel); os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "w") as f: f.write(txt)
        return axpkg.build(src, self.d)

    def test_shared_directories(self):
        self.b.pkgs["libgreet"] = self._mkpkg("libgreet", {"usr/lib/libgreet.so": "L", "usr/share/greet/a": "a"})
        self.b.pkgs["greeter"] = self._mkpkg("greeter", {"usr/bin/greeter": "G", "usr/lib/greeter.so": "G", "usr/share/greet/b": "b"})
        r = self.run_t("install", ["libgreet", "greeter"]); self.assertEqual((r.result, r.code), ("ok", None), r)
        self.assertTrue(os.path.exists(os.path.join(self.root, "usr/share/greet/a")))
        r = self.run_t("remove", ["libgreet"]); self.assertEqual(r.result, "ok", r)
        self.assertTrue(os.path.isdir(os.path.join(self.root, "usr/lib")))
        self.assertTrue(os.path.isdir(os.path.join(self.root, "usr/share/greet")))
        self.assertTrue(os.path.exists(os.path.join(self.root, "usr/share/greet/b")))
        self.assertFalse(os.path.exists(os.path.join(self.root, "usr/lib/libgreet.so")))
        r = self.run_t("remove", ["greeter"]); self.assertEqual(r.result, "ok", r)
        self.assertFalse(os.path.exists(os.path.join(self.root, "usr/share/greet")))
        self.assertEqual(self.b.db_prev("greeter"), None)

    def test_file_clash_between_new_packages_is_conflict(self):
        self.b.pkgs["p1"] = self._mkpkg("p1", {"usr/bin/x": "1"})
        self.b.pkgs["p2"] = self._mkpkg("p2", {"usr/bin/x": "2"})
        r = self.run_t("install", ["p1", "p2"]); self.assertEqual((r.result, r.code), ("failed", "E_CONFLICT"), r)

    def test_dir_vs_file_clash_is_conflict_before_commit(self):
        self.b.pkgs["pd"] = self._mkpkg("pd", {"usr/share/thing/a": "1"})
        self.b.pkgs["pf"] = self._mkpkg("pf", {"usr/share/thing": "file"})
        self.assertEqual(self.run_t("install", ["pd"]).result, "ok")
        r = self.run_t("install", ["pf"]); self.assertEqual((r.result, r.code), ("failed", "E_CONFLICT"), r)
        self.assertTrue(os.path.isdir(os.path.join(self.root, "usr/share/thing")))
        self.assertIsNone(self.b.get("pf"))
        ev = [x["event"] for x in axlog.read_log(axtxn.paths(self.root)["log"])]
        self.assertNotIn("txn.commit", ev[-6:])
        # the reverse: file installed, new package wants a directory there
        self.run_t("remove", ["pd"])
        self.assertEqual(self.run_t("install", ["pf"]).result, "ok")
        r = self.run_t("install", ["pd"]); self.assertEqual((r.result, r.code), ("failed", "E_CONFLICT"), r)
        self.assertTrue(os.path.isfile(os.path.join(self.root, "usr/share/thing")))

    def _log(self, f):
        return rd(os.path.join(self.root, f)) if os.path.exists(os.path.join(self.root, f)) else None

    def test_scripts_install_upgrade_remove(self):
        hk = lambda tag: 'echo "%s $AX_PKG $AX_VERSION old=$AX_OLD_VERSION cwd=$(pwd)" >> "$AX_ROOT/hooklog"' % tag
        names = ("pre-install", "post-install", "pre-upgrade", "post-upgrade", "pre-remove", "post-remove")
        self.b.pkgs["hk"] = self._mkpkg("hk", {"usr/bin/hk": "1"}, {n: hk(n) for n in names}, "1")
        r = self.run_t("install", ["hk"]); self.assertEqual((r.result, r.warnings), ("ok", []), r)
        self.b.pkgs["hk"] = self._mkpkg("hk", {"usr/bin/hk": "2"}, {n: hk(n) for n in names}, "2")
        self.b.vers["hk"] = "2"
        r = self.run_t("install", ["hk"]); self.assertEqual(r.result, "ok", r)
        r = self.run_t("remove", ["hk"]); self.assertEqual(r.result, "ok", r)
        lines = self._log("hooklog").splitlines()
        self.assertEqual([l.split()[0] for l in lines],
                         ["pre-install", "post-install", "pre-upgrade", "post-upgrade", "pre-remove", "post-remove"])
        self.assertIn("old=1", lines[2]); self.assertIn("old=1", lines[3]); self.assertIn(" 2 ", lines[2])
        self.assertIn("cwd=" + os.path.realpath(self.root), lines[0])
        self.assertTrue(lines[0].endswith(os.path.realpath(self.root)))
        self.assertFalse(os.path.exists(os.path.join(self.root, "var/lib/ax/scripts/hk")))

    def test_failing_pre_script_aborts_untouched(self):
        self.b.pkgs["hk"] = self._mkpkg("hk", {"usr/bin/hk": "1"}, {"pre-install": "exit 3"})
        r = self.run_t("install", ["hk"]); self.assertEqual((r.result, r.code), ("failed", "E_SCRIPT"), r)
        self.assertFalse(os.path.exists(os.path.join(self.root, "usr/bin/hk"))); self.assertIsNone(self.b.get("hk"))

    def test_failing_post_script_warns_or_rolls_back_when_strict(self):
        self.b.pkgs["hk"] = self._mkpkg("hk", {"usr/bin/hk": "1"}, {"post-install": "echo boom; exit 1"})
        r = self.run_t("install", ["hk"]); self.assertEqual(r.result, "ok", r)
        self.assertEqual(len(r.warnings), 1); self.assertTrue(os.path.exists(os.path.join(self.root, "usr/bin/hk")))
        self.run_t("remove", ["hk"])
        r = self.run_t("install", ["hk"], strict=True); self.assertEqual((r.result, r.code), ("rolled_back", "E_SCRIPT"), r)
        self.assertFalse(os.path.exists(os.path.join(self.root, "usr/bin/hk")))
        self.assertFalse(os.path.exists(os.path.join(self.root, "var/lib/ax/scripts/hk")))
        self.assertIsNone(self.b.get("hk"))
        ev = [x for x in axlog.read_log(axtxn.paths(self.root)["log"]) if x["event"] == "script.run"]
        self.assertTrue(any(x["level"] == "error" and x["exit"] == 1 for x in ev))

    def _evs(self, name=None):
        L = list(axlog.read_log(axtxn.paths(self.root)["log"]))
        return [x for x in L if x["event"] == name] if name else L

    def test_snapshot_created_and_logged(self):
        import hashlib
        self.run_t("install", ["hello"])
        with open(self._conf(), "w") as f: f.write("mine")
        self.b.pkgs["hello"] = self.pk["hello2"]
        r = self.run_t("install", ["hello"]); self.assertEqual(r.result, "ok", r)
        sd = os.path.join(self.root, "var/lib/ax/snapshots", r.txn)
        self.assertEqual(os.stat(sd).st_mode & 0o777, 0o700)
        for n in ("manifest.json", "pins.conf", "etc-ax", "undo"):
            self.assertTrue(os.path.exists(os.path.join(sd, n)), n)
        self.assertEqual(rd(os.path.join(sd, "config/hello/etc/hello.conf")), "mine")  # live version captured
        with open(os.path.join(sd, "manifest.json"), "rb") as f: h = hashlib.sha256(f.read()).hexdigest()
        end = self._evs("txn.end")[-1]
        self.assertEqual((end["snapshot"], end["snapshot_manifest_sha256"]), (r.txn, h))
        cr = [x for x in self._evs("snapshot.create") if x["txn"] == r.txn][0]
        self.assertEqual((cr["snapshot"], cr["manifest_sha256"], cr["kind"]), (r.txn, h, "auto"))
        self.assertEqual(axlog.validate_file(axtxn.paths(self.root)["log"]), [])
        import json
        with open(os.path.join(sd, "manifest.json")) as f: m = json.load(f)
        self.assertEqual([p["name"] for p in m["packages"]], ["hello"])  # state before the transaction

    def test_no_snapshot_when_verify_fails_or_disabled(self):
        self.b.verify = lambda it, p: (False, "E_VERIFY", "bad", "signed")
        r = self.run_t("install", ["hello"]); self.assertEqual(r.result, "failed")
        self.assertFalse(os.path.exists(os.path.join(self.root, "var/lib/ax/snapshots", r.txn)))
        self.assertNotIn("snapshot", self._evs("txn.end")[-1])
        del self.b.verify
        r = self.run_t("install", ["hello"], snapshots_auto=False); self.assertEqual(r.result, "ok", r)
        self.assertNotIn("snapshot", self._evs("txn.end")[-1]); self.assertTrue(r.warnings)
        self.assertFalse(os.path.exists(os.path.join(self.root, "var/lib/ax/snapshots", r.txn, "manifest.json")))

    def test_rollback_logs_snapshot_restore_and_refuses_tampered_manifest(self):
        r = self.run_t("install", ["hello"], fail_at="commit:2"); self.assertEqual(r.result, "rolled_back", r)
        rs = self._evs("snapshot.restore")[-1]; self.assertTrue(rs["manifest_ok"]); self.assertEqual(rs["snapshot"], r.txn)
        orig = self.b.stad.place
        def tamper(entry, sd, undo, suffix=""):
            with open(os.path.join(self.root, "var/lib/ax/snapshots", self.cur, "manifest.json"), "a") as f: f.write(" ")
            return orig(entry, sd, undo, suffix=suffix)
        self.b.stad.place = tamper
        self.cur = None
        t = axtxn.Txn(self.root, "install", ["hello"], self.b, fsync=False, fail_at="commit:2")
        self.cur = t.txn
        r = t.run()
        self.assertEqual((r.result, r.code, r.exit), ("failed", "E_ROLLBACK", 1), r)
        self.assertFalse(self._evs("snapshot.restore")[-1]["manifest_ok"])
        self.assertEqual(self._evs("snapshot.restore")[-1]["level"], "warn")

    def _tree(self):
        out = {}
        for dp, dn, fn in os.walk(self.root):
            for n in dn + fn:
                p = os.path.join(dp, n); rel = os.path.relpath(p, self.root)
                if rel.startswith("var/log/ax"):
                    continue
                st = os.lstat(p)
                out[rel] = (st.st_mode, st.st_size, st.st_mtime_ns)
        return out

    def test_dry_run_writes_nothing_under_root(self):
        self.run_t("install", ["hello"])
        self.b.pkgs["hello"] = self.pk["hello2"]; self.b.vers["hello"] = "2"
        before = self._tree()
        for op, tg in (("install", ["hello"]), ("remove", ["hello"])):
            r = self.run_t(op, tg, dry_run=True); self.assertEqual(r.result, "ok", r)
        self.assertEqual(self._tree(), before)
        ev = self._evs("txn.end"); self.assertEqual(ev[-1]["result"], "ok")
        self.assertTrue(self._evs("txn.begin")[-1]["dry_run"])
        self.assertEqual(rd(os.path.join(self.root, "usr/bin/hello")), "v1")
        # a held lock does not matter to a read-only dry run
        import fcntl
        fd = os.open(axtxn.paths(self.root)["lock"], os.O_RDWR); fcntl.flock(fd, fcntl.LOCK_EX)
        try:
            self.assertEqual(self.run_t("install", ["hello"], dry_run=True).result, "ok")
        finally:
            os.close(fd)

    def _conf(self): return os.path.join(self.root, "etc/hello.conf")

    def test_config_unmodified_replaced_with_axsave(self):
        self.run_t("install", ["hello"]); self.b.pkgs["hello"] = self.pk["hello2"]
        r = self.run_t("install", ["hello"]); self.assertEqual(r.result, "ok", r)
        self.assertEqual(rd(self._conf()), "conf2"); self.assertEqual(rd(self._conf() + ".axsave"), "conf1")
        self.assertFalse(os.path.exists(self._conf() + ".axnew"))

    def test_config_edited_kept_new_as_axnew(self):
        self.run_t("install", ["hello"])
        with open(self._conf(), "w") as f: f.write("mine")
        self.b.pkgs["hello"] = self.pk["hello2"]
        r = self.run_t("install", ["hello"]); self.assertEqual(r.result, "ok", r)
        self.assertEqual(rd(self._conf()), "mine"); self.assertEqual(rd(self._conf() + ".axnew"), "conf2")
        self.assertEqual(rd(os.path.join(self.root, "usr/bin/hello")), "v2")
        ev = [x["event"] for x in axlog.read_log(axtxn.paths(self.root)["log"])]
        self.assertIn("config.axnew_written", ev)

    def test_config_axnew_rolled_back(self):
        self.run_t("install", ["hello"])
        with open(self._conf(), "w") as f: f.write("mine")
        self.b.pkgs["hello"] = self.pk["hello2"]
        r = self.run_t("install", ["hello"], fail_at="commit:%d" % 3)
        self.assertEqual(r.result, "rolled_back", r)
        self.assertEqual(rd(self._conf()), "mine"); self.assertFalse(os.path.exists(self._conf() + ".axnew"))
        self.assertEqual(rd(os.path.join(self.root, "usr/bin/hello")), "v1")

    def test_remove_keeps_edited_config_only(self):
        self.run_t("install", ["hello"])
        with open(self._conf(), "w") as f: f.write("mine")
        r = self.run_t("remove", ["hello"]); self.assertEqual(r.result, "ok", r)
        self.assertEqual(rd(self._conf()), "mine")
        self.assertFalse(os.path.exists(os.path.join(self.root, "usr/bin/hello")))
        self.run_t("install", ["hello"])  # unowned edited file in the way: kept, shipped as .axnew
        self.assertEqual(rd(self._conf()), "mine"); self.assertEqual(rd(self._conf() + ".axnew"), "conf1")

    def test_remove_unmodified_config_removed(self):
        self.run_t("install", ["hello"])
        r = self.run_t("remove", ["hello"]); self.assertEqual(r.result, "ok", r)
        self.assertFalse(os.path.exists(self._conf()))


if __name__ == "__main__":
    unittest.main()
