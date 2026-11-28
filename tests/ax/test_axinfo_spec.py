# SPDX-License-Identifier: MIT
"""AXINFO tests written from docs/ax/FORMAT.md draft 1 (agent/L12-W02 8e8a2810).

These are intentionally spec-first: they are expected to FAIL against axmeta
drafts that predate the spec (lowercase keys, whitespace lists, no Format
field). Interface assumptions beyond W09's published API are isolated in the
helpers below (`parse`, `rejects`) so they are easy to adapt once W09's
reconciled axmeta lands:
  * parse_axinfo(text) returns a Package with one attribute per field
    (lowercase, '-' -> '_'; lists are list[str]) and .extra for X- keys
    (W09, axmeta bb0d6f0f).
  * "rejects" means parse_axinfo raises AxMetaError OR validate() is non-empty.
"""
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
License: GPL-3.0-or-later
Maintainer: Package Team <packages@example.invalid>
BuildDate: 2026-11-28T12:00:00Z
InstalledSize: 105472
"""


def parse(text):
    return m.parse_axinfo(text)


def problems(text):
    """Return a list of problems: parser error text and/or validate() output."""
    try:
        p = parse(text)
    except m.AxMetaError as e:
        return [str(e)]
    return list(m.validate(p))


def without(key):
    return "".join(l + "\n" for l in BASE.splitlines() if not l.startswith(key + ":"))


class Valid(unittest.TestCase):
    def test_format_md_section_2_5_example(self):
        # Verbatim from FORMAT.md 2.5: the spec's own example must validate.
        text = """\
Format: 1
Name: hello
Version: 2.12.1-1
Arch: x86_64
Summary: Print a friendly greeting
Description: GNU hello, the canonical example program.
 Second line of the description.
License: GPL-3.0-or-later
Maintainer: Package Team <packages@example.invalid>
BuildDate: 2026-11-28T12:00:00Z
InstalledSize: 105472
Depends: libc >= 1.2.0
Provides: greeter
"""
        self.assertEqual(problems(text), [])
        p = parse(text)
        self.assertEqual(p.description,
                         "GNU hello, the canonical example program.\nSecond line of the description.")
        self.assertEqual((p.depends, p.provides), (["libc >= 1.2.0"], ["greeter"]))

    def test_spec_example_is_valid(self):
        text = BASE + "Description: GNU hello.\n Second line.\nDepends: libc >= 1.2.0\nProvides: greeter\n"
        self.assertEqual(problems(text), [])

    def test_base_fields(self):
        p = parse(BASE)
        self.assertEqual((p.name, p.version, p.arch), ("hello", "2.12.1-1", "x86_64"))

    def test_all_arches(self):
        for arch in ("x86_64", "aarch64", "i686", "any"):
            self.assertEqual(problems(BASE.replace("x86_64", arch)), [], arch)

    def test_unknown_arch_rejected(self):
        self.assertTrue(problems(BASE.replace("x86_64", "sparc")))


class Required(unittest.TestCase):
    def test_each_required_field(self):
        for k in ("Format", "Name", "Version", "Arch", "Summary", "License",
                  "Maintainer", "BuildDate", "InstalledSize"):
            with self.subTest(field=k):
                ps = problems(without(k))
                self.assertTrue(ps, "missing %s must be rejected" % k)

    def test_format_must_be_1(self):
        self.assertEqual(problems(BASE), [])
        self.assertTrue(problems(BASE.replace("Format: 1", "Format: 2")))
        self.assertTrue(problems(BASE.replace("Format: 1", "Format: x")))

    def test_summary_max_120(self):
        ok = BASE.replace("Print a friendly greeting", "s" * 120)
        bad = BASE.replace("Print a friendly greeting", "s" * 121)
        self.assertEqual(problems(ok), [])
        self.assertTrue(problems(bad))

    def test_buildate_format(self):
        self.assertTrue(problems(BASE.replace("2026-11-28T12:00:00Z", "2026-11-28 12:00")))
        self.assertTrue(problems(BASE.replace("2026-11-28T12:00:00Z", "yesterday")))

    def test_installedsize_integer_rules(self):
        for bad in ("-1", "+5", "007", "1.5", "ten", ""):
            with self.subTest(v=bad):
                self.assertTrue(problems(BASE.replace("105472", bad)))
        self.assertEqual(problems(BASE.replace("105472", "0")), [])


class Names(unittest.TestCase):
    def test_valid_names(self):
        for n in ("a", "0ad", "lib-foo+bar_1.2", "x" * 64):
            self.assertEqual(problems(BASE.replace("Name: hello", "Name: " + n)), [], n)

    def test_invalid_names(self):
        for n in ("Hello", "-x", ".x", "x y", "x" * 65, "a/b"):
            self.assertTrue(problems(BASE.replace("Name: hello", "Name: " + n)), n)

    # The reserved ax- prefix (FORMAT.md 2.2) is not axmeta's job (L12 ruling); axpkg/axrepo policy.


class Syntax(unittest.TestCase):
    def test_keys_are_case_sensitive(self):
        self.assertTrue(problems(BASE.replace("Name:", "name:")))
        self.assertTrue(problems(BASE.replace("Name:", "NAME:")))

    def test_continuation_lines_joined_with_lf(self):
        p = parse(BASE + "Description: line one\n line two\n line three\n")
        self.assertEqual(p.description, "line one\nline two\nline three")

    def test_continuation_without_field_is_error(self):
        self.assertTrue(problems(" orphan\n" + BASE))

    def test_blank_line_ends_file(self):
        p = parse(BASE + "\nthis is ignored: really\nnot even key value\n")
        self.assertEqual(p.name, "hello")
        self.assertEqual(problems(BASE + "\ngarbage\n"), [])

    def test_comments_ignored(self):
        self.assertEqual(problems("# comment\n" + BASE + "# another\n"), [])

    def test_duplicate_keys_error(self):
        self.assertTrue(problems(BASE + "Name: other\n"))
        self.assertTrue(problems(BASE + "Depends: a\nDepends: b\n"))

    def test_x_keys_preserved_and_ignored(self):
        p = parse(BASE + "X-Vendor-Note: hi\n")
        self.assertEqual(p.extra.get("X-Vendor-Note"), "hi")
        self.assertEqual(problems(BASE + "X-Vendor-Note: hi\n"), [])

    def test_unknown_non_x_key_rejected_in_strict_default(self):
        self.assertTrue(problems(BASE + "Frobnicate: yes\n"))

    def test_value_may_contain_colon(self):
        p = parse(BASE + "Homepage: https://example.org/x\n")
        self.assertEqual(p.homepage, "https://example.org/x")

    def test_line_without_colon_error(self):
        self.assertTrue(problems(BASE + "garbage\n"))

    def test_utf8(self):
        p = parse(BASE + "Description: Grüße — 日本語\n")
        self.assertEqual(p.description, "Grüße — 日本語")

    def test_bool_field(self):
        self.assertEqual(problems(BASE + "Requires-Reboot: no\n"), [])
        self.assertEqual(problems(BASE + "Requires-Reboot: yes\n"), [])
        self.assertTrue(problems(BASE + "Requires-Reboot: maybe\n"))

    def test_channel_field(self):
        self.assertEqual(problems(BASE + "Channel: dev\n"), [])
        self.assertTrue(problems(BASE + "Channel: nightly-ish!\n"))


class Lists(unittest.TestCase):
    def test_comma_separated_with_whitespace(self):
        p = parse(BASE + "Depends: libc >= 1.2.0 ,zlib>=1.3,   sh | busybox\n")
        self.assertEqual(len(p.depends), 3)
        self.assertEqual(problems(BASE + "Depends: libc >= 1.2.0, zlib >= 1.3, sh | busybox\n"), [])

    def test_spec_operators_accepted(self):
        for op in ("<<", "<=", "=", ">=", ">>"):
            for sp in ("", " "):
                t = BASE + "Conflicts: oldtool%s%s%s2.0\n" % (sp, op, sp)
                self.assertEqual(problems(t), [], t)

    def test_single_angle_operators_rejected(self):
        # '<' and '>' must never silently mean '<=' (FORMAT.md 2.3).
        self.assertTrue(problems(BASE + "Depends: libc > 1.0\n"))
        self.assertTrue(problems(BASE + "Depends: libc < 1.0\n"))

    def test_malformed_constraints(self):
        for bad in ("libc >=", ">= 1.0", "libc >= a b", "libc ==1", "Libc"):
            self.assertTrue(problems(BASE + "Depends: %s\n" % bad), bad)

    def test_empty_list_items(self):
        # L12 ruling: `a,,b` must be an error (W09 fixing).
        self.assertTrue(problems(BASE + "Depends: a,,b\n"))
        self.assertTrue(problems(BASE + "Depends: a,\n"))

    def test_alternatives_only_in_depends(self):
        self.assertEqual(problems(BASE + "Depends: a | b\n"), [])
        self.assertTrue(problems(BASE + "Conflicts: a | b\n"))
        self.assertTrue(problems(BASE + "Provides: a | b\n"))

    def test_provides_versions(self):
        self.assertEqual(problems(BASE + "Provides: editor, awk = 1.0\n"), [])

    def test_all_list_fields_parse(self):
        for k in ("Depends", "Recommends", "Suggests", "Conflicts", "Provides",
                  "Replaces", "Breaks", "Services"):
            with self.subTest(field=k):
                self.assertEqual(problems(BASE + "%s: a, b\n" % k), [])

    def test_constraint_uses_epoch_and_tilde_versions(self):
        self.assertEqual(problems(BASE + "Depends: libc >= 1:2.0~rc1-1\n"), [])


class Versions(unittest.TestCase):
    def ver(self, v):
        return problems(BASE.replace("2.12.1-1", v))

    def test_valid(self):
        for v in ("1", "1.0", "1:2.0-1", "1.0~rc1-1", "1.0+git20261128-2", "0:1", "1" * 100):
            self.assertEqual(self.ver(v), [], v)

    def test_invalid(self):
        for v in ("a1", "~1", "1:", ":1", "1:2:3", "1 0", "1_2-", "", "1" * 129):
            self.assertTrue(self.ver(v), repr(v))

    def test_dash_in_upstream_rejected(self):
        # 6.1: revision is after the LAST '-', and upstream cannot contain '-',
        # so '1.0-2-3' (upstream '1.0-2') must be rejected.
        with self.assertRaises(m.AxMetaError):
            m.parse_version("1.0-2-3")


class RoundTrip(unittest.TestCase):
    def test_render_reparses_equal(self):
        text = (BASE + "Description: a\n b\nDepends: libc >= 1.2.0, sh | busybox\n"
                "Provides: x, y = 2\nX-Note: n\nServices: foo\n")
        p = parse(text)
        q = parse(m.render_axinfo(p))
        self.assertEqual(p, q)
        self.assertEqual(m.render_axinfo(q), m.render_axinfo(p))

    def test_render_has_format_first_and_ends_with_newline(self):
        out = m.render_axinfo(parse(BASE))
        self.assertTrue(out.startswith("Format: 1\n"))
        self.assertTrue(out.endswith("\n"))


if __name__ == "__main__":
    unittest.main()
