# SPDX-License-Identifier: MIT
"""Pin behaviour of tools/ax/axresolve.py (docs/ax/RESOLVER.md section 3).

Regression for: a range pin on an installed package blocked any upgrade, even to
a version that satisfies the pin. Pins filter candidates; they are not a
separate "never displace" rule for the same package. Host-only.
"""
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import axtest  # noqa: E402


def rec(name, version, **kw):
    r = {"name": name, "version": version, "channel": "stable", "repo": "core"}
    r.update(kw)
    return r


AVAIL = [rec("hello", v) for v in ("1.0-1", "1.1-1", "1.2-1", "1.4-1")]
INST = [rec("hello", "1.0-1")]


class PinUpgradeTests(unittest.TestCase):
    def setUp(self):
        self.r = axtest.load_tool("axresolve")

    def names(self, plan):
        f = lambda l: sorted("%s-%s" % (p["name"], p["version"]) for p in l)
        return f(plan.install), f(plan.upgrade), f(plan.remove)

    def test_range_pin_upgrades_to_newest_satisfying(self):
        plan = self.r.resolve(["hello >> 1.0-1"], AVAIL, installed=INST, pins={"hello": ["<< 1.3"]})
        self.assertEqual(self.names(plan), ([], ["hello-1.2-1"], []))

    def test_range_pin_without_request_constraint_keeps_installed(self):
        plan = self.r.resolve(["hello"], AVAIL, installed=INST, pins={"hello": ["<< 1.3"]})
        self.assertEqual(self.names(plan), ([], [], []))

    def test_exact_pin_moves_to_that_version(self):
        plan = self.r.resolve(["hello >> 1.0-1"], AVAIL, installed=INST, pins={"hello": "=1.1-1"})
        self.assertEqual(self.names(plan), ([], ["hello-1.1-1"], []))

    def test_pin_list_is_anded(self):
        plan = self.r.resolve(["hello >> 1.0-1"], AVAIL, installed=INST,
                              pins={"hello": [">= 1.1", "<< 1.2"]})
        self.assertEqual(self.names(plan), ([], ["hello-1.1-1"], []))

    def test_hold_stays_installed(self):
        plan = self.r.resolve(["hello"], AVAIL, installed=INST, pins={"hello": "hold"})
        self.assertEqual(self.names(plan), ([], [], []))

    def test_hold_refuses_upgrade_with_E_PIN(self):
        with self.assertRaises(self.r.ResolveError) as cm:
            self.r.resolve(["hello >> 1.0-1"], AVAIL, installed=INST, pins={"hello": "hold"})
        self.assertEqual((cm.exception.code, cm.exception.reason), ("E_PIN", "pin"))

    def test_unsatisfiable_pin_is_E_PIN(self):
        with self.assertRaises(self.r.ResolveError) as cm:
            self.r.resolve(["hello >> 1.0-1"], AVAIL, installed=INST, pins={"hello": ">> 9"})
        self.assertEqual((cm.exception.code, cm.exception.reason), ("E_PIN", "pin"))
        self.assertIn("hello  >> 9", str(cm.exception))

    def test_dependency_cannot_force_a_pinned_package_to_move(self):  # RESOLVER.md / CONFIG-SNAPSHOTS 2.3
        avail = AVAIL + [rec("app", "1", depends=["hello >= 1.4"])]
        with self.assertRaises(self.r.ResolveError) as cm:
            self.r.resolve(["app"], avail, installed=INST, pins={"hello": "<< 1.3"})
        self.assertEqual((cm.exception.code, cm.exception.reason), ("E_PIN", "pin"))
        self.assertIn("hello", str(cm.exception))

    def test_dependency_satisfied_by_a_pin_allowed_upgrade(self):
        avail = AVAIL + [rec("app", "1", depends=["hello >= 1.1"])]
        plan = self.r.resolve(["app"], avail, installed=INST, pins={"hello": "<< 1.3"})
        self.assertEqual(self.names(plan), (["app-1"], ["hello-1.2-1"], []))

    def test_other_pinned_package_is_never_displaced_by_conflict(self):
        avail = [rec("mta", "1"), rec("other", "1", conflicts=["mta"])]
        with self.assertRaises(self.r.ResolveError) as cm:
            self.r.resolve(["other"], avail, installed=[rec("mta", "1")], pins={"mta": ">= 1"})
        self.assertEqual((cm.exception.code, cm.exception.reason), ("E_PIN", "pin"))

    def test_unpinned_installed_package_is_displaced_by_conflict(self):
        avail = [rec("mta", "1"), rec("other", "1", conflicts=["mta"])]
        plan = self.r.resolve(["other"], avail, installed=[rec("mta", "1")])
        self.assertEqual(self.names(plan), (["other-1"], [], ["mta-1"]))

    def test_ignore_pins_allows_the_move(self):
        plan = self.r.resolve(["hello >> 1.0-1"], AVAIL, installed=INST,
                              pins={"hello": "hold"}, ignore_pins=["hello"])
        self.assertEqual(self.names(plan), ([], ["hello-1.4-1"], []))

    def test_two_requests_cannot_pick_two_versions_of_one_package(self):
        with self.assertRaises(self.r.ResolveError) as cm:
            self.r.resolve(["hello = 1.1-1", "hello = 1.2-1"], AVAIL)
        self.assertEqual(cm.exception.code, "E_RESOLVE")


if __name__ == "__main__":
    unittest.main()
