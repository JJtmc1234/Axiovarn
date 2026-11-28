# SPDX-License-Identifier: MIT
"""API and CLI tests for tools/ax/axmeta.py.

Written against docs/ax/FORMAT.md draft 1 (8e8a2810) and axmeta.py bb0d6f0f
(W09). AXINFO field rules are in test_axinfo_spec.py; version vectors in
test_axmeta_vectors.py. This file covers Version/Atom objects, Package,
strict vs lenient, parser robustness, rendering and the CLI.
"""
import os
import shutil
import subprocess
import sys
import unittest

import axtest

m = None


def setUpModule():
    global m
    m = axtest.load_tool("axmeta")


BASE = """\
Format: 1
Name: hello
Version: 2.12.1-1
Arch: x86_64
Summary: Print a friendly greeting
License: MIT
Maintainer: Package Team <packages@example.invalid>
BuildDate: 2026-11-28T12:00:00Z
InstalledSize: 105472
"""


class VersionTests(unittest.TestCase):
    def lt(self, a, b):
        self.assertEqual(m.compare_versions(a, b), -1, "%s < %s" % (a, b))
        self.assertEqual(m.compare_versions(b, a), 1)
        self.assertTrue(m.parse_version(a) < m.parse_version(b))
        self.assertTrue(m.parse_version(b) > a)

    def test_ordering_samples(self):
        self.lt("1.9", "1.10")
        self.lt("9.9", "1:1.0")
        self.lt("1.0~rc1", "1.0")
        self.lt("1.0-2", "1.0-10")
        self.lt("1.0", "1.0+git1")

    def test_arbitrary_precision_numbers(self):
        self.lt("1." + "9" * 40, "1." + "9" * 39 + "9" + "0")
        self.assertEqual(m.compare_versions("1.0000000000000000000000001", "1.1"), 0)

    def test_equality_and_hash(self):
        for a, b in (("1.0", "1.0-0"), ("1.01", "1.1"), ("0:1", "1")):
            va, vb = m.parse_version(a), m.parse_version(b)
            self.assertEqual(va, vb)
            self.assertEqual(hash(va), hash(vb), (a, b))
        self.assertNotEqual(m.parse_version("1.0"), m.parse_version("1.1"))

    def test_sort_is_consistent(self):
        vs = ["1.0~rc1", "1.0", "1.0+git1", "1.0.1", "1.1", "1:0.1", "1.0-1", "1.0-1~bpo1"]
        s = sorted(vs, key=m.parse_version)
        for i in range(len(s)):
            for j in range(i + 1, len(s)):
                self.assertLessEqual(m.compare_versions(s[i], s[j]), 0, (s[i], s[j]))

    def test_str_preserved_and_parts(self):
        v = m.Version("1:2.3-4")
        self.assertEqual(str(v), "1:2.3-4")
        self.assertEqual((v.epoch, v.upstream, v.revision), (1, "2.3", "4"))

    def test_split_rule_epoch_first_colon_revision_last_dash(self):
        v = m.Version("3:1.0-2")
        self.assertEqual((v.epoch, v.upstream, v.revision), (3, "1.0", "2"))

    def test_invalid(self):
        for bad in ("", " ", "~1", "a1", "1:", ":1", "1:2:3", "1 0", "1.0-2-3", "1.0-", "1" * 129, "-1"):
            with self.assertRaises(m.AxMetaError, msg=repr(bad)):
                m.parse_version(bad)

    def test_length_limit_128(self):
        m.parse_version("1" * 128)

    def test_non_string(self):
        for bad in (None, 1, 1.0, b"1"):
            with self.assertRaises(m.AxMetaError):
                m.Version(bad)

    def test_error_is_valueerror(self):
        self.assertTrue(issubclass(m.AxMetaError, ValueError))


class AtomTests(unittest.TestCase):
    def test_bare(self):
        a = m.parse_atom("libc")
        self.assertEqual((a.name, a.op, a.version), ("libc", None, None))
        self.assertTrue(a.matches("0.1"))

    def test_operators_semantics(self):
        cases = [
            ("p << 2.0", "1.9", True), ("p << 2.0", "2.0", False),
            ("p <= 2.0", "2.0", True), ("p <= 2.0", "2.0-5", True), ("p <= 2.0", "2.1", False),
            ("p = 2.0", "2.0", True), ("p = 2.0", "2.1", False),
            ("p >= 2.0", "2.0", True), ("p >= 2.0", "1.9", False),
            ("p >> 2.0", "2.0", False), ("p >> 2.0", "2.0.1", True),
        ]
        for atom, ver, want in cases:
            self.assertEqual(m.parse_atom(atom).matches(ver), want, (atom, ver))

    def test_constraint_without_revision_matches_any_revision(self):
        # FORMAT.md 2.3: `libc = 1.2.0` matches `1.2.0-3`.
        self.assertTrue(m.parse_atom("libc = 1.2.0").matches("1.2.0-3"))
        self.assertTrue(m.parse_atom("libc >= 1.2.0").matches("1.2.0-3"))
        self.assertFalse(m.parse_atom("libc << 1.2.0").matches("1.2.0-3"))

    def test_constraint_with_revision_compares_revision(self):
        self.assertFalse(m.parse_atom("libc = 1.2.0-2").matches("1.2.0-3"))
        self.assertTrue(m.parse_atom("libc >= 1.2.0-2").matches("1.2.0-3"))

    def test_whitespace_optional_around_op(self):
        for s in ("p>=1", "p >= 1", "p>= 1", "  p  >=  1  "):
            a = m.parse_atom(s)
            self.assertEqual((a.name, a.op, a.version), ("p", ">=", "1"), s)

    def test_epoch_tilde(self):
        self.assertFalse(m.parse_atom("p >= 1.0").matches("1.0~rc1"))
        self.assertTrue(m.parse_atom("p >= 1.0").matches("1:0.1"))

    def test_matches_accepts_version_object(self):
        self.assertTrue(m.parse_atom("p >= 1").matches(m.parse_version("2")))

    def test_single_angle_rejected(self):
        for s in ("p < 1", "p > 1", "p<1", "p>1"):
            with self.assertRaises(m.AxMetaError, msg=s):
                m.parse_atom(s)

    def test_malformed(self):
        for bad in ("", "p >=", ">= 1", "p >= a b", "p == 1", "P", "p | q", "p >= ~1", "x" * 65):
            with self.assertRaises(m.AxMetaError, msg=repr(bad)):
                m.parse_atom(bad)

    def test_alternatives(self):
        alts = m.parse_alternatives("sh | busybox >= 1.0")
        self.assertEqual([a.name for a in alts], ["sh", "busybox"])
        self.assertEqual(alts[1].op, ">=")
        for bad in ("a |", "| a", "a | | b", ""):
            with self.assertRaises(m.AxMetaError, msg=repr(bad)):
                m.parse_alternatives(bad)

    def test_dep_groups(self):
        p = m.parse_axinfo(BASE + "Depends: libc >= 1.2.0, sh | busybox\n")
        g = p.dep_groups("depends")
        self.assertEqual([[a.name for a in grp] for grp in g], [["libc"], ["sh", "busybox"]])

    def test_aliases(self):
        self.assertIs(m.Dep, m.Atom)
        self.assertIs(m.parse_dep, m.parse_atom)


class ProvidesTests(unittest.TestCase):
    """FORMAT.md 2.4 (draft 2 ruling, dpkg-like)."""

    def sat(self, dep, prov):
        return m.provide_satisfies(m.parse_atom(dep), m.parse_atom(prov))

    def test_bare_provide_satisfies_only_bare_dep(self):
        self.assertTrue(self.sat("x", "x"))
        self.assertFalse(self.sat("x >= 1", "x"))
        self.assertFalse(self.sat("x = 1", "x"))
        self.assertFalse(self.sat("x << 9", "x"))

    def test_versioned_provide_satisfies_bare_and_versioned(self):
        self.assertTrue(self.sat("x", "x = 2.0"))
        self.assertTrue(self.sat("x >= 1.5", "x = 2.0"))
        self.assertTrue(self.sat("x = 2.0", "x = 2.0"))
        self.assertFalse(self.sat("x >= 2.1", "x = 2.0"))
        self.assertFalse(self.sat("x << 2.0", "x = 2.0"))

    def test_names_must_match(self):
        self.assertFalse(self.sat("y", "x"))
        self.assertFalse(self.sat("y >= 1", "x = 2"))

    def test_provided_includes_own_name_version(self):
        p = m.parse_axinfo(BASE + "Provides: editor, awk = 1.0\n")
        got = [(a.name, a.op, a.version) for a in p.provided()]
        self.assertEqual(got[0], ("hello", "=", "2.12.1-1"))
        self.assertIn(("editor", None, None), got)
        self.assertIn(("awk", "=", "1.0"), got)
        self.assertEqual(len(got), 3)

    def test_own_provide_satisfies_versioned_dep_on_self(self):
        p = m.parse_axinfo(BASE)
        dep = m.parse_atom("hello >= 2.0")
        self.assertTrue(any(m.provide_satisfies(dep, a) for a in p.provided()))
        dep = m.parse_atom("hello >= 3.0")
        self.assertFalse(any(m.provide_satisfies(dep, a) for a in p.provided()))

    def test_bare_provide_does_not_satisfy_versioned_dep_via_package(self):
        p = m.parse_axinfo(BASE + "Provides: greeter\n")
        dep = m.parse_atom("greeter >= 1")
        self.assertFalse(any(m.provide_satisfies(dep, a) for a in p.provided()))
        self.assertTrue(any(m.provide_satisfies(m.parse_atom("greeter"), a) for a in p.provided()))


class AxconfigTests(unittest.TestCase):
    """FORMAT.md 4 (draft 2): `<abs path> [flag=value ...]`."""

    def test_defaults(self):
        (e,) = m.parse_axconfig("/etc/a.conf\n")
        self.assertEqual((e.path, e.noreplace, e.managed), ("/etc/a.conf", True, "none"))

    def test_spec_example(self):
        text = ("/etc/hello.conf\n/etc/hello/cache.db noreplace=false\n"
                "/etc/hello/session.toml managed=declarative\n")
        es = m.parse_axconfig(text)
        self.assertEqual([(e.path, e.noreplace, e.managed) for e in es], [
            ("/etc/hello.conf", True, "none"),
            ("/etc/hello/cache.db", False, "none"),
            ("/etc/hello/session.toml", True, "declarative")])

    def test_both_flags_any_order(self):
        for t in ("/a noreplace=false managed=declarative", "/a managed=declarative noreplace=false"):
            (e,) = m.parse_axconfig(t)
            self.assertEqual((e.noreplace, e.managed), (False, "declarative"))

    def test_comments_blank_lines_and_order_preserved(self):
        es = m.parse_axconfig("# c\n\n/b\n   \n# x\n/a\n")
        self.assertEqual([e.path for e in es], ["/b", "/a"])

    def test_empty(self):
        self.assertEqual(m.parse_axconfig(""), [])

    def test_errors(self):
        for bad in ("/a bogus=1", "/a noreplace=maybe", "/a managed=yes", "/a noreplace",
                    "/a =true", "relative/path", "/a\n/a", "/a\n/a noreplace=false",
                    "noreplace=false"):
            with self.assertRaises(m.AxMetaError, msg=repr(bad)):
                m.parse_axconfig(bad)

    def test_unknown_flag_cannot_weaken_protection(self):
        # A typo such as `noreplce=false` must be an error, never silently ignored.
        with self.assertRaises(m.AxMetaError):
            m.parse_axconfig("/a noreplce=false\n")

    def test_paths_must_be_in_axfiles(self):
        m.parse_axconfig("/a\n/b\n", axfiles_paths={"/a", "/b", "/c"})
        with self.assertRaises(m.AxMetaError):
            m.parse_axconfig("/a\n/z\n", axfiles_paths={"/a"})


class ServicesFieldTests(unittest.TestCase):
    def test_reload_and_restart_safe_not_fields(self):
        for key in ("Reload", "Restart-Safe"):
            with self.assertRaises(m.AxMetaError, msg=key):
                m.parse_axinfo(BASE + "%s: x\n" % key)

    def test_services_only_service_field(self):
        p = m.parse_axinfo(BASE + "Services: sshd, nginx\n")
        self.assertEqual(p.services, ["sshd", "nginx"])


class IndexParsing(unittest.TestCase):
    """REPOSITORY.md 5 index parsing (axmeta 400291f0)."""
    HDR = "Index-Format: 1\nRepo: core\nChannel: stable\nArch: x86_64\nGenerated: 2026-11-28T12:00:00Z\nPackages: %d\n"
    STZ = ("Name: ax\nVersion: 0.1.0-1\nArch: x86_64\nSummary: s\nLicense: MIT\n"
           "Maintainer: P <p@example.invalid>\nBuildDate: 2026-11-28T11:40:00Z\nInstalledSize: 1\n"
           "Filename: ax-0.1.0-1-x86_64.axpkg\nSize: 5\nSHA256: " + "a" * 64 + "\n")

    def test_parse_valid(self):
        idx = m.parse_index(self.HDR % 1 + "\n" + self.STZ)
        self.assertEqual(idx.header["Repo"], "core")
        (p,) = idx.packages
        self.assertEqual((p.name, p.version), ("ax", "0.1.0-1"))
        self.assertEqual(p.extra["Filename"], "ax-0.1.0-1-x86_64.axpkg")
        self.assertEqual(p.extra["Size"], "5")

    def test_empty_file_is_error(self):
        with self.assertRaises(m.AxMetaError):
            m.parse_index("")

    def test_headerless_is_error(self):
        with self.assertRaises(m.AxMetaError):
            m.parse_index(self.STZ)

    def test_higher_index_format_is_error(self):
        with self.assertRaises(m.AxMetaError):
            m.parse_index((self.HDR % 1).replace("Index-Format: 1", "Index-Format: 2") + "\n" + self.STZ)

    def test_packages_count_mismatch_is_error(self):
        with self.assertRaises(m.AxMetaError):
            m.parse_index(self.HDR % 3 + "\n" + self.STZ)

    def test_duplicate_key_in_stanza_is_error(self):
        with self.assertRaises(m.AxMetaError):
            m.parse_index(self.HDR % 1 + "\n" + self.STZ + "Size: 6\n")

    def test_unknown_keys_ignored(self):
        idx = m.parse_index(self.HDR % 1 + "\n" + self.STZ + "Frobnicate: 1\n")
        self.assertEqual(len(idx.packages), 1)

    def test_render_roundtrip(self):
        idx = m.parse_index(self.HDR % 1 + "\n" + self.STZ)
        out = m.render_index(idx.header, idx.packages)
        again = m.parse_index(out)
        self.assertEqual(again.header, idx.header)
        self.assertEqual(again.packages, idx.packages)
        self.assertEqual(m.render_index(again.header, again.packages), out)
        self.assertTrue(out.startswith("Index-Format: 1\n"))
        self.assertNotIn("Format: 1\nName", out)  # Format is not part of an index stanza


class ParserRobustness(unittest.TestCase):
    def bad(self, text, **kw):
        with self.assertRaises(m.AxMetaError):
            m.parse_axinfo(text, **kw)

    def test_cr_rejected(self):
        self.bad(BASE.replace("\n", "\r\n"))
        self.bad(BASE.replace("hello", "hel\rlo"))

    def test_bom_rejected(self):
        self.bad("﻿" + BASE)

    def test_no_trailing_newline_ok(self):
        self.assertEqual(m.validate(m.parse_axinfo(BASE.rstrip("\n"))), [])

    def test_blank_line_ends_file_even_with_garbage(self):
        p = m.parse_axinfo(BASE + "\nName: other\nbad line\n")
        self.assertEqual(p.name, "hello")

    def test_key_syntax(self):
        for text in (BASE + "bad key: v\n", BASE + ": v\n", BASE + " Name: v\n"[1:] + "x\n"):
            self.bad(text)
        self.bad("Na me: x\n")

    def test_duplicate_includes_list_keys_and_x_keys(self):
        self.bad(BASE + "Depends: a\nDepends: b\n")
        self.bad(BASE + "X-A: 1\nX-A: 2\n")

    def test_error_messages_carry_line_number(self):
        with self.assertRaises(m.AxMetaError) as cm:
            m.parse_axinfo("Format: 1\nNope\n")
        self.assertIn("line 2", str(cm.exception))

    def test_strict_vs_lenient_unknown_keys(self):
        text = BASE + "Frobnicate: yes\nX-Ok: 1\n"
        self.bad(text)
        self.bad(text, strict=True)
        p = m.parse_axinfo(text, strict=False)
        self.assertEqual(p.extra, {"Frobnicate": "yes", "X-Ok": "1"})
        self.assertEqual(m.validate(p), [])

    def test_utf8_file_roundtrip_via_load(self):
        d = axtest.mkdtemp("axmeta-test-")
        self.addCleanup(shutil.rmtree, d, True)
        path = os.path.join(d, "AXINFO")
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write(BASE + "Description: é日本\n")
        self.assertEqual(m.load_axinfo(path).description, "é日本")
        with self.assertRaises(OSError):
            m.load_axinfo(os.path.join(d, "missing"))

    def test_load_rejects_crlf_file(self):
        d = axtest.mkdtemp("axmeta-test-")
        self.addCleanup(shutil.rmtree, d, True)
        path = os.path.join(d, "AXINFO")
        with open(path, "wb") as f:
            f.write(BASE.replace("\n", "\r\n").encode())
        with self.assertRaises(m.AxMetaError):
            m.load_axinfo(path)


class ValidateMessages(unittest.TestCase):
    def probs(self, text):
        return m.validate(m.parse_axinfo(text))

    def test_messages_start_with_field_name(self):
        cases = [
            (BASE.replace("Name: hello\n", ""), "Name:"),
            (BASE.replace("x86_64", "sparc"), "Arch:"),
            (BASE.replace("2.12.1-1", "~"), "Version:"),
            (BASE + "Depends: p >=\n", "Depends:"),
            (BASE + "Provides: p >= 1\n", "Provides:"),
            (BASE + "Conflicts: a | b\n", "Conflicts:"),
            (BASE + "Channel: nightly\n", "Channel:"),
        ]
        for text, prefix in cases:
            ps = self.probs(text)
            self.assertTrue(ps and any(p.startswith(prefix) for p in ps), (prefix, ps))

    def test_self_reference(self):
        for f in ("Depends", "Conflicts", "Breaks"):
            self.assertTrue(self.probs(BASE + "%s: hello >= 1\n" % f), f)
        self.assertEqual(self.probs(BASE + "Provides: hello\n"), [])
        self.assertEqual(self.probs(BASE + "Replaces: hello-old\n"), [])

    def test_provides_only_equals(self):
        self.assertEqual(self.probs(BASE + "Provides: x = 2.0\n"), [])
        self.assertTrue(self.probs(BASE + "Provides: x >= 2.0\n"))

    def test_services_names(self):
        self.assertEqual(self.probs(BASE + "Services: sshd, nginx\n"), [])

    def test_clean_package_is_empty_list(self):
        self.assertEqual(self.probs(BASE), [])

    def test_validate_programmatic_package(self):
        p = m.Package()
        self.assertEqual(len([x for x in m.validate(p)]), 9)  # nine required fields
        p = m.parse_axinfo(BASE)
        p.arch = "mips"
        self.assertTrue(m.validate(p))

    def test_ints_stored_as_str(self):
        p = m.parse_axinfo(BASE)
        self.assertEqual((p.format, p.installed_size), ("1", "105472"))


class RenderTests(unittest.TestCase):
    FULL = (BASE + "Description: a\n b\nDepends: libc >= 1.2.0, sh | busybox\n"
            "Conflicts: c\nProvides: d, e = 2\nReplaces: r\nBreaks: b << 2\n"
            "Services: foo\nRequires-Reboot: no\nChannel: dev\nSection: base\n"
            "X-Zeta: 1\nX-Alpha: 2\n")

    def test_roundtrip_equal(self):
        p = m.parse_axinfo(self.FULL)
        q = m.parse_axinfo(m.render_axinfo(p))
        self.assertEqual(p, q)

    def test_idempotent_and_canonical(self):
        p = m.parse_axinfo(self.FULL)
        out = m.render_axinfo(p)
        self.assertEqual(m.render_axinfo(m.parse_axinfo(out)), out)
        self.assertTrue(out.startswith("Format: 1\nName: hello\nVersion: 2.12.1-1\nArch: x86_64\n"))
        self.assertTrue(out.endswith("X-Alpha: 2\nX-Zeta: 1\n"))
        self.assertIn("Depends: libc >= 1.2.0, sh | busybox\n", out)

    def test_field_order_is_input_independent(self):
        lines = BASE.splitlines()
        a = m.render_axinfo(m.parse_axinfo("\n".join(lines) + "\n"))
        b = m.render_axinfo(m.parse_axinfo("\n".join(reversed(lines)) + "\n"))
        self.assertEqual(a, b)

    def test_multiline_description_roundtrip(self):
        p = m.parse_axinfo(BASE + "Description: one\n two\n three\n")
        out = m.render_axinfo(p)
        self.assertIn("Description: one\n two\n three\n", out)
        self.assertEqual(m.parse_axinfo(out).description, "one\ntwo\nthree")

    def test_omits_empty_optional_fields(self):
        out = m.render_axinfo(m.parse_axinfo(BASE))
        self.assertEqual(out, BASE.replace("License: MIT\n", "License: MIT\n"))

    def test_lenient_extras_roundtrip(self):
        p = m.parse_axinfo(BASE + "Frobnicate: y\n", strict=False)
        q = m.parse_axinfo(m.render_axinfo(p), strict=False)
        self.assertEqual(p, q)


class CliTests(unittest.TestCase):
    def setUp(self):
        self.d = axtest.mkdtemp("axmeta-test-")
        self.addCleanup(shutil.rmtree, self.d, True)

    def write(self, name, text):
        p = os.path.join(self.d, name)
        with open(p, "w", encoding="utf-8", newline="") as f:
            f.write(text)
        return p

    def cli(self, *args):
        script = os.path.join(axtest.TOOLS, "axmeta.py")
        return subprocess.run([sys.executable, "-I", script, *args],
                              capture_output=True, text=True, timeout=60)

    def test_valid_file(self):
        r = self.cli(self.write("ok", BASE))
        self.assertEqual((r.returncode, r.stdout), (0, ""))

    def test_invalid_file_reports(self):
        bad = self.write("bad", BASE.replace("Name: hello\n", ""))
        r = self.cli(bad)
        self.assertEqual(r.returncode, 1)
        self.assertIn(bad + ": Name: missing required field", r.stdout)

    def test_syntax_error_missing_file_and_cr(self):
        r = self.cli(self.write("syn", "garbage\n"), os.path.join(self.d, "nope"),
                     self.write("cr", BASE.replace("\n", "\r\n")))
        self.assertEqual(r.returncode, 1)
        self.assertEqual(len(r.stdout.splitlines()), 3)

    def test_strict_default_and_lenient_flag(self):
        f = self.write("unk", BASE + "Frobnicate: y\n")
        self.assertEqual(self.cli(f).returncode, 1)
        self.assertEqual(self.cli("--lenient", f).returncode, 0)

    def test_multiple_files_one_bad(self):
        r = self.cli(self.write("ok", BASE), self.write("bad", ""))
        self.assertEqual(r.returncode, 1)

    def test_usage_errors_exit_2(self):
        self.assertEqual(self.cli().returncode, 2)
        self.assertEqual(self.cli("--bogus", "x").returncode, 2)
        self.assertEqual(self.cli("--compare", "1").returncode, 2)

    def test_compare(self):
        for a, b, want in (("1.0", "1.1", "-1"), ("1.1", "1.0", "1"), ("1.0", "1.0-0", "0"),
                           ("1:0", "9", "1")):
            r = self.cli("--compare", a, b)
            self.assertEqual((r.returncode, r.stdout.strip()), (0, want), (a, b))

    def test_compare_invalid_version(self):
        r = self.cli("--compare", "1.0", "bad version")
        self.assertEqual(r.returncode, 1)
        self.assertIn("axmeta:", r.stderr)


if __name__ == "__main__":
    unittest.main()
