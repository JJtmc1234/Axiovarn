# SPDX-License-Identifier: MIT
"""Package.from_dict list-field strictness (L12 ruling after the Depends-as-characters bug)."""
import unittest

import axtest

axmeta = None


def setUpModule():
    global axmeta
    axmeta = axtest.load_tool("axmeta")


class FromDict(unittest.TestCase):
    def test_bare_string_for_a_list_field_is_an_error(self):
        for key in ("Depends", "depends", "Conflicts", "Provides", "Replaces", "Breaks",
                    "Recommends", "Suggests", "Services"):
            with self.subTest(key):
                with self.assertRaises(axmeta.AxMetaError) as cm:
                    axmeta.Package.from_dict({key: "libgreet >= 1.0"})
                self.assertIn("expected a list", str(cm.exception))

    def test_error_is_a_valueerror(self):
        with self.assertRaises(ValueError):
            axmeta.Package.from_dict({"Depends": "a, b"})

    def test_lists_and_tuples_are_accepted(self):
        p = axmeta.Package.from_dict({"Name": "x", "Depends": ["a", "b >= 1"], "provides": ("p",)})
        self.assertEqual(p.depends, ["a", "b >= 1"])
        self.assertEqual(p.provides, ["p"])

    def test_non_string_items_and_non_iterables_are_errors(self):
        for bad in ([1, 2], 5, None, [["a"]]):
            with self.subTest(repr(bad)):
                with self.assertRaises(axmeta.AxMetaError):
                    axmeta.Package.from_dict({"Depends": bad})

    def test_list_is_copied(self):
        src = ["a"]
        p = axmeta.Package.from_dict({"Depends": src})
        src.append("b")
        self.assertEqual(p.depends, ["a"])

    def test_scalars_and_extra_unchanged(self):
        p = axmeta.Package.from_dict({"Name": "x", "InstalledSize": 12, "X-Foo": "bar", "Filename": "f"})
        self.assertEqual((p.name, p.installed_size), ("x", "12"))
        self.assertEqual(p.extra, {"X-Foo": "bar", "Filename": "f"})

    def test_text_form_still_goes_through_parse_axinfo(self):
        p = axmeta.parse_axinfo("Name: x\nDepends: a, b >= 1\n", strict=True)
        self.assertEqual(p.depends, ["a", "b >= 1"])


if __name__ == "__main__":
    unittest.main()
