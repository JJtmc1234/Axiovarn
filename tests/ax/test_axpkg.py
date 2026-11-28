# SPDX-License-Identifier: MIT
"""Host tests for tools/ax/axpkg.py.

Written against docs/ax/FORMAT.md draft 1 (8e8a2810) and axpkg.py 0271c32f
(W10). Tamper tests rebuild archives with tarfile so no external tools are
needed. Everything runs in temp dirs; nothing touches real system paths.
"""
import hashlib
import io
import os
import shutil
import subprocess
import sys
import tarfile
import unittest

import axtest

axpkg = None

INFO = """\
Name: hello
Version: 1:2.12.1-1
Arch: x86_64
Summary: Print a friendly greeting
License: MIT
Maintainer: Package Team <packages@example.invalid>
"""


def setUpModule():
    global axpkg
    axpkg = axtest.load_tool("axpkg")


class PkgCase(unittest.TestCase):
    def setUp(self):
        self.tmp = axtest.mkdtemp("axpkg-test-")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.src = os.path.join(self.tmp, "src")
        self.out = os.path.join(self.tmp, "out")
        os.makedirs(os.path.join(self.src, "root"))

    # --- helpers
    def put(self, rel, data=b"data\n", mode=0o644, base="root"):
        p = os.path.join(self.src, base, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)
        os.chmod(p, mode)
        return p

    def info(self, text=INFO):
        with open(os.path.join(self.src, "AXINFO"), "w", encoding="utf-8") as f:
            f.write(text)

    def cli(self, *argv, env=None):
        e = dict(os.environ)
        e.pop("SOURCE_DATE_EPOCH", None)
        e.update(env or {})
        script = os.path.join(axtest.TOOLS, "axpkg.py")
        return subprocess.run([sys.executable, "-I", script, *argv], env=e,
                              capture_output=True, text=True, timeout=120)

    def build(self, env=None, out=None):
        r = self.cli("build", self.src, "-o", out or self.out, env=env)
        self.assertEqual(r.returncode, 0, r.stderr)
        path = r.stdout.strip()
        self.assertTrue(os.path.isfile(path), path)
        return path

    def basic(self):
        self.info()
        self.put("usr/bin/hello", b"#!/bin/sh\necho hi\n", 0o755)
        self.put("usr/share/doc/hello/README", b"hello readme\n")
        return self.build()

    def members(self, pkg):
        with tarfile.open(pkg, "r:xz") as tf:
            out = []
            for m in tf:
                data = tf.extractfile(m).read() if m.isreg() else None
                out.append((m, data))
            return out

    def rewrite(self, pkg, fn, name="tampered.axpkg"):
        """Rewrite pkg with fn(list of (TarInfo, data)) -> new list."""
        items = fn(self.members(pkg))
        dst = os.path.join(self.tmp, name)
        with tarfile.open(dst, "w:xz", format=tarfile.PAX_FORMAT) as tf:
            for m, data in items:
                tf.addfile(m, io.BytesIO(data) if data is not None else None)
        return dst

    def verify(self, pkg):
        r = self.cli("verify", pkg)
        fails = [l[5:] for l in r.stdout.splitlines() if l.startswith("FAIL ")]
        return r, fails


class BuildTests(PkgCase):
    def test_output_name_epoch_colon_becomes_dot(self):
        pkg = self.basic()
        self.assertEqual(os.path.basename(pkg), "hello-1.2.12.1-1-x86_64.axpkg")

    def test_xz_magic_and_member_order(self):
        self.info()
        self.put("usr/bin/x")
        self.put("pre-install", b"#!/bin/sh\n", 0o755, base="scripts")
        with open(os.path.join(self.src, "AXCONFIG"), "w") as f:
            f.write("/usr/bin/x\n")
        pkg = self.build()
        with open(pkg, "rb") as f:
            self.assertEqual(f.read(6), b"\xfd7zXZ\x00")
        names = [m.name for m, _ in self.members(pkg)]
        self.assertEqual(names[:3], ["AXINFO", "AXFILES", "AXCONFIG"])
        tops = [n.split("/")[0] for n in names]
        self.assertEqual(tops, sorted(tops, key=["AXINFO", "AXFILES", "AXCONFIG", "scripts", "data"].index))
        self.assertIn("scripts/pre-install", names)
        self.assertIn("data/usr/bin/x", names)

    def test_reproducible_bytes(self):
        self.info()
        p = self.put("usr/bin/a", b"aaa")
        env = {"SOURCE_DATE_EPOCH": "1764331200"}
        one = self.build(env, os.path.join(self.tmp, "o1"))
        os.utime(p, (12345, 12345))  # source mtime must not leak into the archive
        two = self.build(env, os.path.join(self.tmp, "o2"))
        with open(one, "rb") as f1, open(two, "rb") as f2:
            self.assertEqual(f1.read(), f2.read())

    def test_member_metadata_normalized(self):
        self.info()
        self.put("usr/bin/a", b"aaa", 0o755)
        pkg = self.build({"SOURCE_DATE_EPOCH": "1764331200"})
        for m, _ in self.members(pkg):
            self.assertEqual((m.uid, m.gid), (0, 0), m.name)
            self.assertEqual((m.uname, m.gname), ("root", "root"), m.name)
            self.assertEqual(m.mtime, 1764331200, m.name)

    def test_build_date_from_source_date_epoch(self):
        self.info()
        pkg = self.build({"SOURCE_DATE_EPOCH": "1764331200"})
        r = self.cli("info", pkg)
        self.assertIn("BuildDate: 2025-11-28T12:00:00Z", r.stdout.splitlines())

    def test_info_fills_format_and_installed_size(self):
        self.info()
        self.put("a", b"12345")
        self.put("d/b", b"123")
        pkg = self.build()
        lines = self.cli("info", pkg).stdout.splitlines()
        self.assertEqual(lines[0], "Format: 1")
        self.assertIn("InstalledSize: 8", lines)

    def test_installed_size_mismatch_rejected(self):
        self.info(INFO + "InstalledSize: 999\n")
        self.put("a", b"12345")
        r = self.cli("build", self.src, "-o", self.out)
        self.assertEqual(r.returncode, 1)
        self.assertIn("InstalledSize", r.stderr)

    def test_missing_axinfo(self):
        r = self.cli("build", self.src, "-o", self.out)
        self.assertEqual(r.returncode, 1)
        self.assertIn("AXINFO", r.stderr)

    def test_invalid_axinfo_rejected_at_build(self):
        for bad in (INFO.replace("Name: hello", "Name: Hello"),
                    INFO.replace("Name: hello", "Name: ax-core"),
                    INFO.replace("x86_64", "sparc"),
                    INFO + "Name: dup\n",
                    INFO + "Frobnicate: 1\n",
                    INFO.replace("Maintainer:", "maintainer:"),
                    "".join(l + "\n" for l in INFO.splitlines() if not l.startswith("License"))):
            with self.subTest(bad=bad[:40]):
                self.info(bad)
                r = self.cli("build", self.src, "-o", self.out)
                self.assertEqual(r.returncode, 1, r.stdout)
                self.assertTrue(r.stderr.startswith("axpkg:"))

    def test_x_keys_and_continuation_preserved(self):
        self.info(INFO + "Description: one\n two\nX-Note: n\n")
        pkg = self.build()
        out = self.cli("info", pkg).stdout
        self.assertIn("Description: one\n two\n", out)
        self.assertIn("X-Note: n", out)

    def test_fifo_rejected(self):
        self.info()
        os.mkfifo(os.path.join(self.src, "root", "pipe"))
        r = self.cli("build", self.src, "-o", self.out)
        self.assertEqual(r.returncode, 1)

    def test_bad_hook_name_and_missing_shebang(self):
        self.info()
        self.put("evil", b"#!/bin/sh\n", base="scripts")
        self.assertEqual(self.cli("build", self.src, "-o", self.out).returncode, 1)
        os.remove(os.path.join(self.src, "scripts", "evil"))
        self.put("post-install", b"echo no shebang\n", base="scripts")
        r = self.cli("build", self.src, "-o", self.out)
        self.assertEqual(r.returncode, 1)
        self.assertIn("#!", r.stderr)

    def test_axconfig_path_must_be_in_payload(self):
        self.info()
        self.put("etc/hello.conf")
        with open(os.path.join(self.src, "AXCONFIG"), "w") as f:
            f.write("# c\n/etc/hello.conf\n/etc/missing.conf\n")
        r = self.cli("build", self.src, "-o", self.out)
        self.assertEqual(r.returncode, 1)
        self.assertIn("/etc/missing.conf", r.stderr)

    def test_empty_payload_allowed(self):
        self.info()
        pkg = self.build()
        self.assertEqual(self.verify(pkg)[1], [])
        self.assertEqual(self.cli("list", pkg).stdout.strip(), "")


class ManifestTests(PkgCase):
    def lines(self, pkg):
        return self.cli("list", pkg).stdout.splitlines()

    def test_line_format_and_hash(self):
        self.info()
        data = b"#!/bin/sh\necho hi\n"
        self.put("usr/bin/hello", data, 0o755)
        pkg = self.build()
        want = "f 0755 0:0 %d %s /usr/bin/hello" % (len(data), hashlib.sha256(data).hexdigest())
        self.assertIn(want, self.lines(pkg))

    def test_dir_line_uses_dash_hash(self):
        self.info()
        os.makedirs(os.path.join(self.src, "root", "usr", "bin"))
        pkg = self.build()
        ds = [l for l in self.lines(pkg) if l.startswith("d ")]
        self.assertEqual(len(ds), 2)
        for l in ds:
            self.assertEqual(l.split(" ")[4], "-")

    def test_sorted_bytewise_by_path(self):
        self.info()
        for n in ("b", "B", "a", "a.txt", "a-b", "z/y", "_u", "é"):
            self.put(n)
        pkg = self.build()
        paths = [l.split(" ", 5)[5] for l in self.lines(pkg)]
        self.assertEqual(paths, sorted(paths, key=lambda p: p.encode()))

    def test_symlink_and_hardlink_lines(self):
        self.info()
        a = self.put("usr/bin/a", b"same")
        os.link(a, os.path.join(self.src, "root", "usr", "bin", "b"))
        os.symlink("a", os.path.join(self.src, "root", "usr", "bin", "ln"))
        pkg = self.build()
        ls = self.lines(pkg)
        link = [l for l in ls if l.endswith(" -> a") and " l " not in l and l.startswith("l ")]
        self.assertEqual(len(link), 1, ls)
        self.assertEqual(link[0].split(" ")[4], hashlib.sha256(b"a").hexdigest())
        h = [l for l in ls if l.startswith("h ")]
        self.assertEqual(len(h), 1, ls)
        self.assertTrue(h[0].endswith(" -> /usr/bin/a"), h)
        self.assertEqual(self.verify(pkg)[1], [])

    def test_path_with_space_and_backslash_and_newline_escaping(self):
        self.info()
        self.put("a b")
        self.put("new\nline")
        pkg = self.build()
        ls = self.lines(pkg)
        self.assertEqual(len(ls), 2, ls)  # a raw newline would split a line
        self.assertTrue(any(l.endswith(" /a b") for l in ls))
        self.assertTrue(any(l.endswith("/new\\nline") for l in ls))
        self.assertEqual(self.verify(pkg)[1], [])

    def test_backslash_in_payload_path_rejected(self):
        # FORMAT.md 1.3: no backslash in payload paths.
        self.info()
        self.put("back\\slash")
        r = self.cli("build", self.src, "-o", self.out)
        self.assertEqual(r.returncode, 1)
        self.assertIn("unsafe path", r.stderr)

    def test_hooks_listed_as_at_scripts(self):
        self.info()
        self.put("post-install", b"#!/bin/sh\n", 0o755, base="scripts")
        pkg = self.build()
        self.assertTrue(any(l.endswith(" @scripts/post-install") for l in self.lines(pkg)))
        self.assertEqual(self.verify(pkg)[1], [])

    def test_setuid_preserved_in_mode(self):
        self.info()
        p = self.put("usr/bin/su", b"x", 0o755)
        os.chmod(p, 0o4755)
        pkg = self.build()
        self.assertTrue(any(l.startswith("f 4755 ") for l in self.lines(pkg)))


class VerifyTests(PkgCase):
    def test_ok(self):
        r, fails = self.verify(self.basic())
        self.assertEqual((r.returncode, fails), (0, []))
        self.assertEqual(r.stdout.strip(), "ok")

    def test_content_tamper_same_size(self):
        pkg = self.basic()

        def fn(items):
            return [(m, b"XXXX" + d[4:] if m.name == "data/usr/share/doc/hello/README" else d)
                    for m, d in items]
        bad = self.rewrite(pkg, fn)
        r, fails = self.verify(bad)
        self.assertEqual(r.returncode, 1)
        self.assertIn("hash mismatch: /usr/share/doc/hello/README", fails)
        self.assertTrue(r.stdout.strip().endswith("problem(s)"))

    def test_size_tamper(self):
        pkg = self.basic()

        def fn(items):
            out = []
            for m, d in items:
                if m.name == "data/usr/share/doc/hello/README":
                    d = d + b"extra"
                    m.size = len(d)
                out.append((m, d))
            return out
        r, fails = self.verify(self.rewrite(pkg, fn))
        self.assertEqual(r.returncode, 1)
        self.assertTrue(any(f.startswith("size mismatch") for f in fails), fails)

    def test_mode_tamper(self):
        pkg = self.basic()

        def fn(items):
            for m, _ in items:
                if m.name == "data/usr/bin/hello":
                    m.mode = 0o4755
            return items
        r, fails = self.verify(self.rewrite(pkg, fn))
        self.assertIn("mode mismatch: /usr/bin/hello", fails)

    def test_uid_gid_tamper(self):
        # FORMAT.md 3 puts uid:gid in AXFILES; 7 lists only paths/types/modes/
        # sizes/hashes. Spec ambiguity: this test asserts the stricter reading
        # (a uid/gid differing from AXFILES is a problem).
        pkg = self.basic()

        def fn(items):
            for m, _ in items:
                if m.name == "data/usr/bin/hello":
                    m.uid = m.gid = 1000
            return items
        r, fails = self.verify(self.rewrite(pkg, fn))
        self.assertEqual(r.returncode, 1, "uid/gid mismatch was not reported")

    def test_extra_member_not_in_axfiles(self):
        pkg = self.basic()

        def fn(items):
            ti = tarfile.TarInfo("data/usr/bin/evil")
            ti.size = 1
            return items + [(ti, b"x")]
        r, fails = self.verify(self.rewrite(pkg, fn))
        self.assertIn("not in AXFILES: /usr/bin/evil", fails)

    def test_missing_member(self):
        pkg = self.basic()
        bad = self.rewrite(pkg, lambda items: [(m, d) for m, d in items
                                               if m.name != "data/usr/bin/hello"])
        r, fails = self.verify(bad)
        self.assertIn("listed but missing: /usr/bin/hello", fails)

    def test_unknown_top_level_member(self):
        pkg = self.basic()

        def fn(items):
            ti = tarfile.TarInfo("README")
            ti.size = 1
            return items + [(ti, b"x")]
        r, fails = self.verify(self.rewrite(pkg, fn))
        self.assertEqual(r.returncode, 1)
        self.assertTrue(any("unknown top-level" in f for f in fails), fails)

    def test_members_out_of_order(self):
        pkg = self.basic()
        bad = self.rewrite(pkg, lambda items: list(reversed(items)))
        r, fails = self.verify(bad)
        self.assertEqual(r.returncode, 1)
        self.assertIn("members out of order", fails)

    def test_path_traversal_member(self):
        pkg = self.basic()

        def fn(items):
            ti = tarfile.TarInfo("data/../../etc/passwd")
            ti.size = 1
            return items + [(ti, b"x")]
        r, fails = self.verify(self.rewrite(pkg, fn))
        self.assertEqual(r.returncode, 1)
        self.assertTrue(any("unsafe member" in f for f in fails), fails)

    def test_device_member_rejected(self):
        pkg = self.basic()

        def fn(items):
            ti = tarfile.TarInfo("data/dev/null")
            ti.type = tarfile.CHRTYPE
            ti.devmajor, ti.devminor = 1, 3
            return items + [(ti, None)]
        r, fails = self.verify(self.rewrite(pkg, fn))
        self.assertEqual(r.returncode, 1)

    def test_installed_size_mismatch(self):
        pkg = self.basic()

        def fn(items):
            out = []
            for m, d in items:
                if m.name == "AXINFO":
                    d = d.replace(b"InstalledSize: ", b"InstalledSize: 9")
                    m.size = len(d)
                out.append((m, d))
            return out
        r, fails = self.verify(self.rewrite(pkg, fn))
        self.assertTrue(any(f.startswith("InstalledSize") for f in fails), fails)

    def test_axconfig_path_not_in_axfiles(self):
        pkg = self.basic()

        def fn(items):
            ti = tarfile.TarInfo("AXCONFIG")
            ti.size = len(b"/etc/nope\n")
            items = list(items)
            items.insert(2, (ti, b"/etc/nope\n"))
            return items
        r, fails = self.verify(self.rewrite(pkg, fn))
        self.assertTrue(any("AXCONFIG" in f for f in fails), fails)

    def test_not_xz_rejected(self):
        p = os.path.join(self.tmp, "x.axpkg")
        with tarfile.open(p, "w:gz") as tf:
            ti = tarfile.TarInfo("AXINFO")
            tf.addfile(ti)
        r = self.cli("verify", p)
        self.assertEqual(r.returncode, 1)
        self.assertIn("compressor", r.stderr)

    def test_garbage_and_missing_file(self):
        p = os.path.join(self.tmp, "g.axpkg")
        with open(p, "wb") as f:
            f.write(b"\xfd7zXZ\x00not really xz")
        self.assertEqual(self.cli("verify", p).returncode, 1)
        self.assertEqual(self.cli("verify", os.path.join(self.tmp, "none")).returncode, 1)

    def test_format_2_rejected(self):
        pkg = self.basic()

        def fn(items):
            out = []
            for m, d in items:
                if m.name == "AXINFO":
                    d = d.replace(b"Format: 1", b"Format: 2")
                out.append((m, d))
            return out
        r, fails = self.verify(self.rewrite(pkg, fn))
        self.assertEqual(r.returncode, 1)

    def test_axfiles_unsorted_is_flagged(self):
        # FORMAT.md 3: AXFILES is sorted bytewise by path. W10 flagged this as unchecked.
        pkg = self.basic()

        def fn(items):
            out = []
            for m, d in items:
                if m.name == "AXFILES":
                    d = b"".join(reversed(d.splitlines(True)))
                out.append((m, d))
            return out
        r, fails = self.verify(self.rewrite(pkg, fn))
        self.assertEqual(r.returncode, 1, "unsorted AXFILES was accepted")


class Draft2Tests(PkgCase):
    """FORMAT.md draft 2 (f1611fc8): reserved suffixes and AXCONFIG flags."""

    def cfg(self, text):
        with open(os.path.join(self.src, "AXCONFIG"), "w") as f:
            f.write(text)

    def test_reserved_suffixes_rejected_at_build(self):
        for suf in (".axnew", ".axsave", ".axorig"):
            with self.subTest(suffix=suf):
                shutil.rmtree(os.path.join(self.src, "root"), True)
                os.makedirs(os.path.join(self.src, "root"))
                self.info()
                self.put("etc/hello.conf" + suf)
                r = self.cli("build", self.src, "-o", self.out)
                self.assertEqual(r.returncode, 1, r.stdout)

    def test_similar_suffixes_allowed(self):
        self.info()
        for n in ("a.axnewer", "b.new", "c.axpkg.sig", "axnew", "d.AXNEW"):
            self.put("etc/" + n)
        pkg = self.build()
        self.assertEqual(self.verify(pkg)[1], [])

    def test_reserved_suffix_member_flagged_by_verify(self):
        pkg = self.basic()
        # Build a manifest-consistent archive holding a reserved name.
        for suf in (".axnew", ".axsave", ".axorig"):
            with self.subTest(suffix=suf):
                def fn(items):
                    import hashlib as h
                    out = []
                    for m, d in items:
                        if m.name == "AXFILES":
                            line = "f 0644 0:0 1 %s /etc/x%s\n" % (h.sha256(b"x").hexdigest(), suf)
                            d = d + line.encode()
                            m.size = len(d)
                        if m.name == "AXINFO":
                            d = d.replace(b"InstalledSize: ", b"InstalledSize: 0")
                            d = d.replace(b"InstalledSize: 0", b"InstalledSize: ", 1)
                        out.append((m, d))
                    ti = tarfile.TarInfo("data/etc/x" + suf)
                    ti.size = 1
                    out.append((ti, b"x"))
                    return out
                r, fails = self.verify(self.rewrite(pkg, fn))
                self.assertEqual(r.returncode, 1)
                self.assertTrue(any(suf in f or "reserved" in f for f in fails), fails)

    def test_axconfig_flags_accepted(self):
        self.info()
        self.put("etc/a.conf")
        self.put("etc/cache.db")
        self.put("etc/session.toml")
        self.cfg("# c\n\n/etc/a.conf\n/etc/cache.db noreplace=false\n"
                 "/etc/session.toml managed=declarative\n")
        pkg = self.build()
        self.assertEqual(self.verify(pkg)[1], [])

    def test_axconfig_bad_flags_rejected_at_build(self):
        self.info()
        self.put("etc/a.conf")
        for line in ("/etc/a.conf noreplace=maybe", "/etc/a.conf managed=yes",
                     "/etc/a.conf bogus=1", "/etc/a.conf noreplace", "/etc/a.conf =true"):
            with self.subTest(line=line):
                self.cfg(line + "\n")
                r = self.cli("build", self.src, "-o", self.out)
                self.assertEqual(r.returncode, 1, r.stdout)

    def test_axconfig_duplicate_path_rejected(self):
        self.info()
        self.put("etc/a.conf")
        self.cfg("/etc/a.conf\n/etc/a.conf noreplace=false\n")
        self.assertEqual(self.cli("build", self.src, "-o", self.out).returncode, 1)

    def test_axconfig_relative_path_rejected(self):
        self.info()
        self.put("etc/a.conf")
        self.cfg("etc/a.conf\n")
        self.assertEqual(self.cli("build", self.src, "-o", self.out).returncode, 1)

    def test_axconfig_must_be_regular_file_entry(self):
        self.info()
        os.makedirs(os.path.join(self.src, "root", "etc", "d"))
        self.cfg("/etc/d\n")
        self.assertEqual(self.cli("build", self.src, "-o", self.out).returncode, 1)

    def test_axconfig_flags_survive_in_archive(self):
        self.info()
        self.put("etc/cache.db")
        self.cfg("/etc/cache.db noreplace=false\n")
        pkg = self.build()
        with tarfile.open(pkg, "r:xz") as tf:
            self.assertIn(b"/etc/cache.db noreplace=false", tf.extractfile("AXCONFIG").read())


class ExtractTests(PkgCase):
    def test_extract_contents_and_modes(self):
        self.info()
        self.put("usr/bin/hello", b"#!/bin/sh\n", 0o755)
        self.put("etc/hello.conf", b"k=v\n", 0o600)
        os.symlink("hello", os.path.join(self.src, "root", "usr", "bin", "hi"))
        pkg = self.build()
        dest = os.path.join(self.tmp, "dest")
        r = self.cli("extract", pkg, dest)
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(os.path.join(dest, "usr/bin/hello"), "rb") as f:
            self.assertEqual(f.read(), b"#!/bin/sh\n")
        self.assertEqual(os.stat(os.path.join(dest, "usr/bin/hello")).st_mode & 0o777, 0o755)
        self.assertEqual(os.stat(os.path.join(dest, "etc/hello.conf")).st_mode & 0o777, 0o600)
        self.assertEqual(os.readlink(os.path.join(dest, "usr/bin/hi")), "hello")
        self.assertFalse(os.path.exists(os.path.join(dest, "AXINFO")))

    def test_extract_hardlink(self):
        self.info()
        a = self.put("usr/bin/a", b"same")
        os.link(a, os.path.join(self.src, "root", "usr", "bin", "b"))
        pkg = self.build()
        dest = os.path.join(self.tmp, "dest")
        self.assertEqual(self.cli("extract", pkg, dest).returncode, 0)
        sa = os.stat(os.path.join(dest, "usr/bin/a"))
        sb = os.stat(os.path.join(dest, "usr/bin/b"))
        self.assertEqual(sa.st_ino, sb.st_ino)

    def test_extract_refuses_tampered_and_writes_nothing(self):
        pkg = self.basic()
        bad = self.rewrite(pkg, lambda items: [(m, b"XXXXXXXXXXXXXXXXXX" if m.name == "data/usr/bin/hello" and d else d)
                                               for m, d in items])
        dest = os.path.join(self.tmp, "dest")
        r = self.cli("extract", bad, dest)
        self.assertEqual(r.returncode, 1)
        self.assertIn("refusing to extract", r.stderr)
        self.assertEqual([], [f for _, _, fs in os.walk(dest) for f in fs])

    def test_extract_does_not_follow_traversal(self):
        pkg = self.basic()
        marker = os.path.join(self.tmp, "escaped")

        def fn(items):
            ti = tarfile.TarInfo("data/../escaped")
            ti.size = 1
            return items + [(ti, b"x")]
        r = self.cli("extract", self.rewrite(pkg, fn), os.path.join(self.tmp, "dest"))
        self.assertEqual(r.returncode, 1)
        self.assertFalse(os.path.exists(marker))


class CliTests(PkgCase):
    def test_usage_errors_exit_2(self):
        self.assertEqual(self.cli().returncode, 2)
        self.assertEqual(self.cli("bogus").returncode, 2)
        self.assertEqual(self.cli("verify").returncode, 2)
        self.assertEqual(self.cli("extract", "only-one").returncode, 2)

    def test_info_roundtrips_axinfo_fields(self):
        pkg = self.basic()
        out = self.cli("info", pkg).stdout
        self.assertTrue(out.startswith("Format: 1\nName: hello\n"))
        self.assertTrue(out.endswith("\n"))

    def test_bad_source_date_epoch(self):
        self.info()
        r = self.cli("build", self.src, "-o", self.out, env={"SOURCE_DATE_EPOCH": "soon"})
        self.assertEqual(r.returncode, 1)

    def test_build_no_partial_output_on_failure(self):
        self.info(INFO.replace("x86_64", "sparc"))
        self.cli("build", self.src, "-o", self.out)
        leftovers = os.listdir(self.out) if os.path.isdir(self.out) else []
        self.assertEqual(leftovers, [])


if __name__ == "__main__":
    unittest.main()
