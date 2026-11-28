# SPDX-License-Identifier: MIT
"""Unit tests for tools/ax/axdb.py (W03, T039). Host-only, stdlib unittest.

If tools/ax/axsandbox.py (W01) is importable, every test runs against the real Sandbox on a
marked scratch root. Otherwise `FakeSandbox` below is used, a minimal stand-in for the SANDBOX
API listed in axdb.py that refuses `..`; passing with it does NOT prove behaviour with the
real sandbox. The test class name shows which one ran (see `setUp`: it prints nothing, check
`DbTests.sandbox_kind`).
"""
import contextlib
import os
import shutil
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import axtest  # noqa: E402

axdb = axtest.load_tool("axdb")


class FakeSandbox:
    def __init__(self, root):
        self.root = root

    def _h(self, path):
        assert not path.startswith("/") and ".." not in path.split("/"), path
        return os.path.join(self.root, path)

    def makedirs(self, path, mode=0o755):
        os.makedirs(self._h(path), mode, exist_ok=True)

    @contextlib.contextmanager
    def open_write_atomic(self, path, mode=0o644):
        h = self._h(path)
        tmp = h + ".tmp"
        try:
            with open(tmp, "wb") as f:
                yield f
                f.flush()
                os.fsync(f.fileno())
            os.rename(tmp, h)
        except BaseException:
            if os.path.exists(tmp):
                os.unlink(tmp)
            raise

    def read_text(self, path):
        with open(self._h(path), encoding="utf-8") as f:
            return f.read()

    def exists(self, path):
        return os.path.lexists(self._h(path))

    def isdir(self, path):
        return os.path.isdir(self._h(path))

    def listdir(self, path):
        return sorted(os.listdir(self._h(path)))

    def rename(self, src, dst):
        os.rename(self._h(src), self._h(dst))

    def rmtree(self, path):
        shutil.rmtree(self._h(path))

    def fsync_dir(self, path):
        fd = os.open(self._h(path), os.O_RDONLY)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)


H = "a" * 64


def make_record(name="hello", version="1.0-1", files=None, config=None, **kw):
    files = files if files is not None else [
        "f 0755 0:0 10 %s /usr/bin/%s" % (H, name),
        "d 0755 0:0 0 - /usr/share/%s" % name,
        "f 0644 0:0 5 %s /etc/%s.conf" % (H, name),
    ]
    axinfo = "Format: 1\nName: %s\nVersion: %s\nArch: x86_64\nSummary: test\n" % (name, version)
    axconfig = ("/etc/%s.conf\n" % name) if config is None else config
    return axdb.Record(name=name, version=version, arch="x86_64", axinfo=axinfo,
                       axfiles="\n".join(files) + "\n", axconfig=axconfig,
                       pristine={"/etc/%s.conf" % name: H} if axconfig else {}, **kw)


class DbTests(unittest.TestCase):
    def setUp(self):
        self.tmp = axtest.mkdtemp("axdb-")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        try:
            import axsandbox
            axsandbox.init_root(self.tmp)
            self.sb = axsandbox.Sandbox(self.tmp)
            DbTests.sandbox_kind = "real"
        except ImportError:
            self.sb = FakeSandbox(self.tmp)
            DbTests.sandbox_kind = "fake"
        self.db = axdb.RecordDb(self.sb)
        self.db.init()

    def test_put_get_roundtrip(self):
        r = make_record(reason="dep", installed="2026-11-28T12:00:00Z", txn="T1", repo="core", channel="stable")
        self.db.put(r)
        g = self.db.get("hello")
        self.assertEqual((g.name, g.version, g.arch, g.reason), ("hello", "1.0-1", "x86_64", "dep"))
        self.assertEqual((g.repo, g.channel, g.txn), ("core", "stable", "T1"))
        self.assertEqual(g.pristine, r.pristine)
        self.assertEqual(g.config_paths, ["/etc/hello.conf"])
        self.assertEqual([e.path for e in g.files], ["/usr/bin/hello", "/usr/share/hello", "/etc/hello.conf"])
        self.assertEqual(self.db.names(), ["hello"])

    def test_missing_returns_none(self):
        self.assertIsNone(self.db.get("nope"))
        self.assertFalse(self.db.has("nope"))
        self.assertFalse(self.db.remove("nope"))

    def test_replace_keeps_one_record_and_no_temp_dirs(self):
        self.db.put(make_record(version="1.0-1"))
        self.db.put(make_record(version="2.0-1"))
        self.assertEqual(self.db.get("hello").version, "2.0-1")
        self.assertEqual(self.sb.listdir(axdb.DB_DIR), ["hello"])

    def test_remove(self):
        self.db.put(make_record())
        self.assertTrue(self.db.remove("hello"))
        self.assertEqual(self.sb.listdir(axdb.DB_DIR), [])

    def test_owner_map_and_conflicts(self):
        self.db.put(make_record("a"))
        self.db.put(make_record("b"))
        self.assertEqual(self.db.owner_of("/usr/bin/a"), "a")
        self.assertIsNone(self.db.owner_of("/usr/bin/zzz"))
        # directories may be shared, so /usr/share/a is not an owner entry
        self.assertNotIn("/usr/share/a", self.db.owners())
        new = axdb.parse_axfiles("f 0755 0:0 1 %s /usr/bin/a\nd 0755 0:0 0 - /usr\n" % H)
        self.assertEqual(self.db.find_conflicts(new), [axdb.Conflict("/usr/bin/a", "a")])
        self.assertEqual(self.db.find_conflicts(new, ignore=["a"]), [])

    def test_two_owners_is_inconsistent(self):
        self.db.put(make_record("a", files=["f 0755 0:0 1 %s /usr/bin/x" % H], config=""))
        self.db.put(make_record("b", files=["f 0755 0:0 1 %s /usr/bin/x" % H], config=""))
        with self.assertRaises(axdb.AxDbError):
            self.db.owners()

    def test_path_with_spaces_links_and_escapes(self):
        lines = ["f 0644 0:0 1 %s /opt/my dir/a b" % H,
                 "l 0777 0:0 9 %s /usr/bin/ln -> ../x -> y" % H,
                 "f 0644 0:0 1 %s /odd\\nname\\\\x" % H]
        e = axdb.parse_axfiles("\n".join(lines) + "\n")
        self.assertEqual(e[0].path, "/opt/my dir/a b")
        self.assertEqual((e[1].path, e[1].target), ("/usr/bin/ln -> ../x", "y"))
        self.assertEqual(e[2].path, "/odd\nname\\x")

    def test_bad_axfiles_rejected(self):
        for bad in ["x 0644 0:0 1 %s /a" % H, "f 644 0:0 1 %s /a" % H, "f 0644 0:0 1 zz /a",
                    "f 0644 0:0 1 %s a" % H, "f 0644 0:0 1 %s /a\nf 0644 0:0 1 %s /a" % (H, H),
                    "d 0755 0:0 0 %s /d" % H, "l 0777 0:0 1 %s /l" % H]:
            with self.assertRaises(axdb.AxDbError, msg=bad):
                axdb.parse_axfiles(bad + "\n")

    def test_validation(self):
        with self.assertRaises(axdb.AxDbError):
            self.db.put(make_record("Bad_Name"))
        with self.assertRaises(axdb.AxDbError):
            self.db.put(make_record(reason="maybe"))
        with self.assertRaises(axdb.AxDbError):
            self.db.put(make_record(config="/not/in/axfiles\n"))
        r = make_record()
        r.axinfo = r.axinfo.replace("Version: 1.0-1", "Version: 9")
        with self.assertRaises(axdb.AxDbError):
            self.db.put(r)
        for n in ("../x", ".new-x", "a/b", ""):
            with self.assertRaises(axdb.AxDbError):
                self.db.get(n)
        self.assertEqual(self.sb.listdir(axdb.DB_DIR), [])

    def test_recover_unfinished_write(self):
        self.db.put(make_record())
        self.sb.makedirs(axdb.DB_DIR + "/.new-hello")
        acts = self.db.recover()
        self.assertEqual(len(acts), 1)
        self.assertEqual(self.sb.listdir(axdb.DB_DIR), ["hello"])

    def test_recover_crash_between_renames(self):
        # simulate: old record moved aside, new one not yet in place
        self.db.put(make_record(version="1.0-1"))
        self.sb.rename(axdb.DB_DIR + "/hello", axdb.DB_DIR + "/.old-hello")
        self.assertIsNone(self.db.get("hello"))
        self.db.recover()
        self.assertEqual(self.db.get("hello").version, "1.0-1")
        self.assertEqual(self.sb.listdir(axdb.DB_DIR), ["hello"])

    def test_recover_stale_backup_after_swap(self):
        self.db.put(make_record(version="2.0-1"))
        self.sb.makedirs(axdb.DB_DIR + "/.old-hello")
        self.db.recover()
        self.assertEqual(self.db.get("hello").version, "2.0-1")
        self.assertEqual(self.sb.listdir(axdb.DB_DIR), ["hello"])

    def test_failed_write_leaves_old_record(self):
        self.db.put(make_record(version="1.0-1"))
        real = self.sb.open_write_atomic
        calls = {"n": 0}

        @contextlib.contextmanager
        def flaky(path, mode=0o644):
            calls["n"] += 1
            if calls["n"] == 2:
                raise OSError("disk full (injected)")
            with real(path, mode) as f:
                yield f
        self.sb.open_write_atomic = flaky
        with self.assertRaises(OSError):
            self.db.put(make_record(version="2.0-1"))
        self.sb.open_write_atomic = real
        self.assertEqual(self.db.get("hello").version, "1.0-1")
        self.db.recover()
        self.assertEqual(self.sb.listdir(axdb.DB_DIR), ["hello"])

    def test_incomplete_record_reports_error(self):
        self.db.put(make_record())
        os.unlink(os.path.join(self.tmp, axdb.DB_DIR, "hello", "AXFILES"))
        with self.assertRaises(axdb.AxDbError):
            self.db.get("hello")

    def test_sandbox_kind_reported(self):
        if DbTests.sandbox_kind != "real":
            self.skipTest("axsandbox.py not importable: ran with FakeSandbox only")
        self.assertEqual(DbTests.sandbox_kind, "real")


class FacadeTests(unittest.TestCase):
    """The dict style `Db(root)` used by axtxn (W05) and axclient (W06)."""

    def setUp(self):
        axtest.load_tool("axmeta")
        self.tmp = axtest.mkdtemp("axdbf-")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        try:
            import axsandbox
            axsandbox.init_root(self.tmp)
            self.sb = axsandbox.Sandbox(self.tmp)
            FacadeTests.sandbox_kind = "real"
        except ImportError:
            self.sb = FakeSandbox(self.tmp)
            FacadeTests.sandbox_kind = "fake"
        self.db = axdb.Db(self.sb)
        self.db.init()

    INFO = {"name": "hello", "version": "1.0-1", "arch": "x86_64", "summary": "hi",
            "license": "MIT", "depends": ["libc >= 1.2.0"]}
    FILES = [
        {"rel": "usr/bin/hello", "kind": "f", "mode": 0o755, "sha256": H, "size": 10},
        {"rel": "usr/share/hello", "kind": "d", "mode": 0o755, "sha256": "-"},
        {"rel": "etc/hello.conf", "kind": "f", "mode": 0o644, "sha256": H, "config": True},
        {"rel": "usr/bin/hi", "kind": "l", "mode": 0o777, "sha256": H, "target": "hello"},
    ]

    def put(self, name="hello", info=None, files=None, **kw):
        i = dict(self.INFO, name=name)
        i.update(info or {})
        self.db.put(name, i, self.FILES if files is None else files, kw.get("reason", "explicit"),
                    kw.get("repo", "core"), kw.get("channel", "stable"))

    def test_put_get_installed(self):
        self.put(reason="dep")
        g = self.db.get("hello")
        self.assertEqual((g["name"], g["version"], g["arch"]), ("hello", "1.0-1", "x86_64"))
        self.assertEqual((g["reason"], g["repo"], g["channel"]), ("dep", "core", "stable"))
        self.assertEqual(g["depends"], ["libc >= 1.2.0"])
        self.assertEqual([r["name"] for r in self.db.installed()], ["hello"])
        self.assertEqual(self.db.names(), ["hello"])
        self.assertIsNone(self.db.get("nope"))

    def test_axinfo_keys_accepted(self):
        self.db.put("x", {"Name": "x", "Version": "2-1", "Arch": "any", "Summary": "s"}, [], "explicit", "r", "dev")
        self.assertEqual(self.db.get("x")["version"], "2-1")

    def test_list_fields_given_as_strings(self):
        # regression (W10 e2e): Depends arrived as "libgreet >= 1.0" and was split into characters
        self.put("greeter", info={"depends": "libgreet >= 1.0, libc", "Conflicts": "old << 2"})
        g = self.db.get("greeter")
        self.assertEqual(g["depends"], ["libgreet >= 1.0", "libc"])
        self.assertEqual(g["conflicts"], ["old << 2"])
        self.assertEqual([r["name"] for r in self.db.installed()], ["greeter"])
        with self.assertRaises(axdb.AxDbError):
            self.put("bad", info={"depends": "a,,b"})
        for bad in (5, None, ["ok", 3], ["a", ""], {"a": 1}):
            with self.assertRaises(axdb.AxDbError, msg=repr(bad)):
                self.put("bad", info={"depends": bad})
        self.assertFalse(self.db.has("bad"))

    def test_depends_provides_roundtrip_and_stored_axinfo_parses(self):
        axmeta = axtest.load_tool("axmeta")
        for form in ("str", "list"):
            dep = "libgreet >= 1.0, sh | busybox" if form == "str" else ["libgreet >= 1.0", "sh | busybox"]
            prov = "greeter-api, awk = 1.0" if form == "str" else ["greeter-api", "awk = 1.0"]
            self.put("greeter", info={"depends": dep, "provides": prov, "conflicts": ["old << 2"]})
            g = self.db.get("greeter")
            self.assertEqual(g["depends"], ["libgreet >= 1.0", "sh | busybox"], form)
            self.assertEqual(g["provides"], ["greeter-api", "awk = 1.0"], form)
            self.assertEqual([r["depends"] for r in self.db.installed()], [g["depends"]], form)
            stored = self.db.records.get("greeter").axinfo
            pkg = axmeta.parse_axinfo(stored, strict=True)        # a real, strict parse
            self.assertEqual((pkg.depends, pkg.provides), (g["depends"], g["provides"]), form)
            self.assertNotIn("l, i, b", stored)

    def test_files_and_entries(self):
        self.put()
        self.assertEqual(self.db.files("hello"),
                         [("usr/bin/hello", H, 0o755), ("etc/hello.conf", H, 0o644), ("usr/bin/hi", H, 0o777)])
        ents = {e["rel"]: e for e in self.db.entries("hello")}
        self.assertEqual(ents["usr/share/hello"]["kind"], "d")
        self.assertEqual(ents["usr/bin/hi"]["target"], "hello")
        self.assertTrue(ents["etc/hello.conf"]["config"])
        self.assertFalse(ents["usr/bin/hello"]["config"])
        self.assertEqual(self.db.files("nope"), [])

    def test_owner_of_accepts_rel_and_abs(self):
        self.put()
        self.assertEqual(self.db.owner_of("usr/bin/hello"), "hello")
        self.assertEqual(self.db.owner_of("/usr/bin/hello"), "hello")
        self.assertIsNone(self.db.owner_of("usr/bin/other"))

    def test_put_replaces_fully(self):
        self.put(files=self.FILES)
        self.put(info={"version": "2.0-1"}, files=[{"rel": "usr/bin/hello", "kind": "f", "mode": 0o755, "sha256": H}])
        self.assertEqual(self.db.get("hello")["version"], "2.0-1")
        self.assertEqual([f[0] for f in self.db.files("hello")], ["usr/bin/hello"])
        self.assertIsNone(self.db.owner_of("usr/bin/hi"))

    def test_rollback_reput_from_entries_is_lossless(self):
        self.put()
        before_files, before_info = self.db.entries("hello"), self.db.get("hello")
        self.put(info={"version": "2.0-1"}, files=[])
        self.db.put("hello", before_info, before_files, before_info["reason"], before_info["repo"],
                    before_info["channel"])
        self.assertEqual(self.db.entries("hello"), before_files)
        self.assertEqual(self.db.get("hello")["version"], "1.0-1")

    def test_tuple_files_become_plain_files(self):
        self.db.put("t", dict(self.INFO, name="t"), [("usr/bin/t", H, 0o755)], "explicit", "r", "stable")
        e = self.db.entries("t")[0]
        self.assertEqual((e["kind"], e["mode"]), ("f", 0o755))

    def test_octal_string_mode(self):
        self.db.put("m", dict(self.INFO, name="m"), [{"rel": "a", "kind": "f", "mode": "0644", "sha256": H}],
                    "explicit", "r", "stable")
        self.assertEqual(self.db.files("m"), [("a", H, 0o644)])

    def test_delete(self):
        self.put()
        self.assertTrue(self.db.delete("hello"))
        self.assertFalse(self.db.delete("hello"))
        self.assertEqual(self.db.installed(), [])
        self.assertIsNone(self.db.owner_of("usr/bin/hello"))

    def test_errors(self):
        for bad in ({"info": dict(self.INFO, name="other")},
                    {"files": [{"rel": "l", "kind": "l", "mode": 0o777, "sha256": H}]},   # link without target
                    {"files": [{"rel": "f", "kind": "f", "mode": "99", "sha256": H}]},
                    {"files": [{"rel": "f", "kind": "f", "mode": 0o644, "sha256": "zz"}]},
                    {"reason": "weird"}):
            with self.assertRaises(axdb.AxDbError, msg=str(bad)):
                self.put(**bad) if "reason" in bad else self.db.put(
                    "hello", bad.get("info", self.INFO), bad.get("files", self.FILES), "explicit", "r", "stable")
        self.assertEqual(self.db.names(), [])

    def test_path_string_root_needs_sandbox(self):
        if FacadeTests.sandbox_kind != "real":
            self.skipTest("axsandbox.py not importable")
        d = axdb.Db(self.tmp)
        d.init()
        self.assertEqual(d.names(), [])

    def test_recover_via_facade(self):
        self.put()
        self.sb.makedirs(axdb.DB_DIR + "/.new-zzz")
        self.assertEqual(len(self.db.recover()), 1)
        self.assertEqual(self.db.names(), ["hello"])


if __name__ == "__main__":
    unittest.main()
