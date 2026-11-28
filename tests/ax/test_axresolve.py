# SPDX-License-Identifier: MIT
"""Tests for tools/ax/axresolve.py (W08, b5b0e529): depends, conflicts,
provides, pins, channels, repo priority, version compare, index loading, CLI.
Host-only, stdlib unittest, pure logic (no network, no disk writes).
Run: python3 -m unittest tests/ax/test_axresolve.py
"""
import os
import subprocess
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
FIX = os.path.join(HERE, "fixtures", "w14")
TOOL = os.path.join(ROOT, "tools", "ax", "axresolve.py")
sys.path.insert(0, os.path.join(ROOT, "tools", "ax"))

import axresolve as R  # noqa: E402


def pkg(name, version="1.0-1", depends=(), conflicts=(), provides=(), channel="stable",
        repo="core", **kw):
    d = dict(name=name, version=version, depends=list(depends), conflicts=list(conflicts),
             provides=list(provides), replaces=[], channel=channel, repo=repo)
    d.update(kw)
    return d


def names(lst):
    return sorted(p["name"] + "-" + p["version"] for p in lst)


class AtomTests(unittest.TestCase):
    def test_plain_and_operators(self):
        self.assertEqual(R.parse_atom("foo"), ("foo", None, None))
        self.assertEqual(R.parse_atom("foo >= 1.2"), ("foo", ">=", "1.2"))
        self.assertEqual(R.parse_atom("foo>=1.2"), ("foo", ">=", "1.2"))
        self.assertEqual(R.parse_atom("foo << 2"), ("foo", "<<", "2"))
        self.assertEqual(R.parse_atom("foo >> 2"), ("foo", ">>", "2"))
        self.assertEqual(R.parse_atom("foo = 1.0-2"), ("foo", "=", "1.0-2"))

    def test_bad_atoms(self):
        for bad in ("", "Foo", "foo >=", "foo ?? 1", "-foo", "foo bar"):
            with self.assertRaises(ValueError, msg=bad):
                R.parse_atom(bad)

    def test_alternatives(self):
        self.assertEqual(R.parse_alternatives("a | b >= 1"), [("a", None, None), ("b", ">=", "1")])


class VersionTests(unittest.TestCase):
    def test_numeric_not_lexical(self):
        self.assertGreater(R.compare_versions("1.10", "1.9"), 0)
        self.assertLess(R.compare_versions("1.2", "1.10"), 0)
        self.assertEqual(R.compare_versions("1.0", "1.0"), 0)

    def test_atom_matches_operators(self):
        m = lambda v, atom: R.parse_atom(atom).matches(v)
        self.assertTrue(m("1.2-1", "x >= 1.2"))
        self.assertTrue(m("1.2-1", "x = 1.2"))       # no revision in constraint: any revision
        self.assertFalse(m("1.2-1", "x = 1.2-2"))
        self.assertTrue(m("1.2-1", "x << 1.3"))
        self.assertFalse(m("1.3-1", "x << 1.3"))
        self.assertTrue(m("1.3-1", "x >> 1.2"))
        self.assertTrue(m("5", "x"))


class ResolveTests(unittest.TestCase):
    def test_simple_dependency_chain(self):
        av = [pkg("app", depends=["lib"]), pkg("lib", depends=["libc"]), pkg("libc")]
        p = R.resolve(["app"], av)
        self.assertEqual(names(p.install), ["app-1.0-1", "lib-1.0-1", "libc-1.0-1"])
        self.assertEqual((p.remove, p.upgrade), ([], []))

    def test_missing_dependency_error_is_readable(self):
        with self.assertRaises(R.ResolveError) as cm:
            R.resolve(["app"], [pkg("app", depends=["ghost"])])
        self.assertIn("ghost", str(cm.exception))
        self.assertIn("app", str(cm.exception))

    def test_unknown_request(self):
        with self.assertRaises(R.ResolveError):
            R.resolve(["nothing"], [pkg("x")])

    def test_dependency_cycle_terminates(self):
        av = [pkg("a", depends=["b"]), pkg("b", depends=["a"])]
        self.assertEqual(names(R.resolve(["a"], av).install), ["a-1.0-1", "b-1.0-1"])

    def test_picks_newest_version(self):
        av = [pkg("lib", "1.9-1"), pkg("lib", "1.10-1"), pkg("lib", "1.2-1")]
        self.assertEqual(names(R.resolve(["lib"], av).install), ["lib-1.10-1"])

    def test_version_constraint_in_depends(self):
        av = [pkg("app", depends=["lib >= 1.5"]), pkg("lib", "1.2-1"), pkg("lib", "1.6-1")]
        self.assertIn("lib-1.6-1", names(R.resolve(["app"], av).install))
        with self.assertRaises(R.ResolveError):
            R.resolve(["app"], [pkg("app", depends=["lib >= 2"]), pkg("lib", "1.2-1")])

    def test_upper_bound_request(self):
        av = [pkg("lib", "1.2-1"), pkg("lib", "2.1-1")]
        self.assertEqual(names(R.resolve(["lib << 2"], av).install), ["lib-1.2-1"])

    def test_backtracks_to_older_version(self):
        av = [pkg("app", depends=["lib", "old << 2"]), pkg("old", "1.0-1"),
              pkg("lib", "2.0-1", depends=["old >= 2"]),
              pkg("lib", "1.0-1", depends=["old << 2"])]
        self.assertEqual(names(R.resolve(["app"], av).install), ["app-1.0-1", "lib-1.0-1", "old-1.0-1"])

    def test_alternatives_first_available_wins_order(self):
        av = [pkg("app", depends=["x | y"]), pkg("x"), pkg("y")]
        self.assertIn("x-1.0-1", names(R.resolve(["app"], av).install))
        av = [pkg("app", depends=["x | y"]), pkg("y")]
        self.assertIn("y-1.0-1", names(R.resolve(["app"], av).install))

    def test_already_satisfied_alternative_not_added(self):
        av = [pkg("app", depends=["x | y"]), pkg("x"), pkg("y")]
        p = R.resolve(["app"], av, installed=[pkg("y")])
        self.assertEqual(names(p.install), ["app-1.0-1"])

    # ---- provides ----
    def test_virtual_provides(self):
        av = [pkg("app", depends=["sh"]), pkg("busybox", provides=["sh"])]
        self.assertEqual(names(R.resolve(["app"], av).install), ["app-1.0-1", "busybox-1.0-1"])

    def test_versioned_provides_satisfies_constraint(self):
        av = [pkg("app", depends=["virt >= 2"]), pkg("impl", provides=["virt = 2.5"])]
        self.assertIn("impl-1.0-1", names(R.resolve(["app"], av).install))

    def test_versioned_provides_too_old_fails(self):
        av = [pkg("app", depends=["virt >= 3"]), pkg("impl", provides=["virt = 2.5"])]
        with self.assertRaises(R.ResolveError):
            R.resolve(["app"], av)

    def test_real_name_preferred_over_provider(self):
        av = [pkg("sh"), pkg("busybox", provides=["sh"])]
        self.assertEqual(names(R.resolve(["sh"], av).install), ["sh-1.0-1"])

    # ---- conflicts ----
    def test_conflict_in_same_request_fails(self):
        av = [pkg("a", conflicts=["b"]), pkg("b")]
        with self.assertRaises(R.ResolveError) as cm:
            R.resolve(["a", "b"], av)
        self.assertIn("conflict", str(cm.exception))

    def test_conflict_is_symmetric(self):
        av = [pkg("a"), pkg("b", conflicts=["a"])]
        with self.assertRaises(R.ResolveError):
            R.resolve(["a", "b"], av)

    def test_conflict_with_provides(self):
        av = [pkg("a", conflicts=["mta"]), pkg("postfix", provides=["mta"])]
        with self.assertRaises(R.ResolveError):
            R.resolve(["a", "postfix"], av)

    def test_installed_conflicting_package_is_removed(self):
        av = [pkg("new", conflicts=["old"]), pkg("old")]
        p = R.resolve(["new"], av, installed=[pkg("old")])
        self.assertEqual(names(p.install), ["new-1.0-1"])
        self.assertEqual(names(p.remove), ["old-1.0-1"])

    def test_conflict_steers_choice_among_alternatives(self):
        av = [pkg("app", depends=["x | y"]), pkg("x", conflicts=["keep"]), pkg("y"), pkg("keep")]
        p = R.resolve(["app", "keep"], av)
        self.assertEqual(names(p.install), ["app-1.0-1", "keep-1.0-1", "y-1.0-1"])

    # ---- upgrades ----
    def test_upgrade_listed_as_upgrade(self):
        av = [pkg("lib", "2.0-1")]
        p = R.resolve(["lib >= 2"], av, installed=[pkg("lib", "1.0-1")])
        self.assertEqual(names(p.upgrade), ["lib-2.0-1"])
        self.assertEqual((p.install, p.remove), ([], []))

    def test_nothing_to_do_when_installed(self):
        p = R.resolve(["lib"], [pkg("lib")], installed=[pkg("lib")])
        self.assertEqual((p.install, p.remove, p.upgrade), ([], [], []))

    # ---- pins (RESOLVER.md section 3) ----
    def test_exact_pin_selects_pinned_version(self):
        av = [pkg("lib", "1.0-1"), pkg("lib", "2.0-1")]
        self.assertEqual(names(R.resolve(["lib"], av, pins={"lib": "=1.0"}).install), ["lib-1.0-1"])
        self.assertEqual(names(R.resolve(["lib"], av, pins={"lib": ["=1.0"]}).install), ["lib-1.0-1"])

    def test_malformed_pins_are_config_errors(self):
        for bad in ("1.0", "<2", ">1", "bogus="):
            with self.assertRaises(R.ResolveError, msg=bad) as cm:
                R.resolve(["lib"], [pkg("lib")], pins={"lib": bad})
            self.assertEqual((cm.exception.code, cm.exception.reason), ("E_CONFIG", "syntax"), bad)

    def test_range_pin_comma_is_and(self):
        av = [pkg("lib", "1.0-1"), pkg("lib", "1.4-1"), pkg("lib", "2.0-1")]
        p = R.resolve(["lib"], av, pins={"lib": ">=1.0,<<2"})
        self.assertEqual(names(p.install), ["lib-1.4-1"])
        p = R.resolve(["lib"], av, pins={"lib": "<<2"})
        self.assertEqual(names(p.install), ["lib-1.4-1"])

    def test_multiple_pins_are_anded(self):
        av = [pkg("lib", "1.0-1"), pkg("lib", "1.4-1"), pkg("lib", "2.0-1")]
        self.assertEqual(names(R.resolve(["lib"], av, pins={"lib": [">=1.2", "<<2"]}).install), ["lib-1.4-1"])
        with self.assertRaises(R.ResolveError):
            R.resolve(["lib"], av, pins={"lib": [">=2", "<<2"]})

    def test_repo_and_channel_pins(self):
        av = [pkg("lib", "2.0-1", repo="third"), pkg("lib", "1.0-1", repo="core"),
              pkg("lib", "3.0-1", channel="dev", repo="core")]
        self.assertEqual(names(R.resolve(["lib"], av, pins={"lib": "repo=core"}).install), ["lib-1.0-1"])
        self.assertEqual(names(R.resolve(["lib"], av, pins={"lib": "repo=third"}).install), ["lib-2.0-1"])
        both = ("stable", "dev")
        self.assertEqual(names(R.resolve(["lib"], av, pins={"lib": "channel=dev"}, channels=both).install), ["lib-3.0-1"])
        self.assertEqual(names(R.resolve(["lib"], av, pins={"lib": "channel=stable"}, channels=both).install), ["lib-2.0-1"])

    def test_hold_keeps_installed_version(self):
        av = [pkg("lib", "2.0-1"), pkg("lib", "1.0-1")]
        p = R.resolve(["lib"], av, installed=[pkg("lib", "1.0-1")], pins={"lib": "hold"})
        self.assertEqual((p.install, p.upgrade, p.remove), ([], [], []))
        with self.assertRaises(R.ResolveError):
            R.resolve(["lib >= 2"], av, installed=[pkg("lib", "1.0-1")], pins={"lib": "hold"})

    def test_hold_on_uninstalled_warns_only(self):
        p = R.resolve(["lib"], [pkg("lib")], pins={"lib": "hold"})
        self.assertEqual(names(p.install), ["lib-1.0-1"])
        self.assertTrue(any("hold" in w for w in p.warnings))

    def test_pin_blocks_dependency_needing_other_version(self):
        av = [pkg("app", depends=["lib >= 2"]), pkg("lib", "1.0-1"), pkg("lib", "2.0-1")]
        with self.assertRaises(R.ResolveError) as cm:
            R.resolve(["app"], av, pins={"lib": "=1.0"})
        self.assertEqual((cm.exception.code, cm.exception.reason), ("E_PIN", "pin"))
        self.assertIn("pin", str(cm.exception))

    def test_pinned_installed_package_not_displaced_by_conflict(self):
        av = [pkg("new", conflicts=["lib"]), pkg("lib", "1.0-1")]
        with self.assertRaises(R.ResolveError) as cm:
            R.resolve(["new"], av, installed=[pkg("lib", "1.0-1")], pins={"lib": "=1.0"})
        self.assertEqual(cm.exception.code, "E_PIN")
        self.assertIn("pinned", str(cm.exception))

    def test_installed_violating_pin_warns_and_is_left_alone(self):
        p = R.resolve([], [], installed=[pkg("lib", "1.0-1")], pins={"lib": "=2.0"})
        self.assertEqual((p.install, p.upgrade, p.remove), ([], [], []))
        self.assertTrue(any("pin" in w for w in p.warnings))

    def test_ignore_pins_drops_pin_for_named_package_only(self):
        av = [pkg("lib", "1.0-1"), pkg("lib", "2.0-1"), pkg("other", "1.0-1"), pkg("other", "2.0-1")]
        pins = {"lib": "=1.0", "other": "=1.0"}
        p = R.resolve(["lib", "other"], av, pins=pins, ignore_pins=["lib"])
        self.assertEqual(names(p.install), ["lib-2.0-1", "other-1.0-1"])

    def test_pin_on_other_package_is_ignored(self):
        av = [pkg("lib", "2.0-1")]
        self.assertEqual(names(R.resolve(["lib"], av, pins={"other": "=9"}).install), ["lib-2.0-1"])

    def test_pin_applies_to_virtual_provider(self):
        av = [pkg("app", depends=["sh"]), pkg("busybox", "1.0-1", provides=["sh"]),
              pkg("busybox", "2.0-1", provides=["sh"])]
        p = R.resolve(["app"], av, pins={"busybox": "=1.0"})
        self.assertIn("busybox-1.0-1", names(p.install))

    # ---- error codes (RESOLVER.md section 6) ----
    def test_error_codes(self):
        with self.assertRaises(R.ResolveError) as cm:
            R.resolve(["ghost"], [pkg("x")])
        self.assertEqual((cm.exception.code, cm.exception.reason), ("E_RESOLVE", "unsat"))
        with self.assertRaises(R.ResolveError) as cm:
            R.resolve(["a", "b"], [pkg("a", conflicts=["b"]), pkg("b")])
        self.assertEqual((cm.exception.code, cm.exception.reason), ("E_RESOLVE", "conflict"))

    def test_error_message_for_unmatched_request(self):
        with self.assertRaises(R.ResolveError) as cm:
            R.resolve(["ghost"], [pkg("x")])
        self.assertIn("nothing provides ghost (needed by request)", str(cm.exception))

    # ---- channels ----
    def test_dev_channel_excluded_by_default(self):
        av = [pkg("lib", "2.0-1", channel="dev"), pkg("lib", "1.0-1")]
        self.assertEqual(names(R.resolve(["lib"], av).install), ["lib-1.0-1"])

    def test_dev_channel_allowed_when_enabled_and_newest_wins(self):
        av = [pkg("lib", "2.0-1", channel="dev"), pkg("lib", "1.0-1")]
        p = R.resolve(["lib"], av, channels=("stable", "dev"))
        self.assertEqual(names(p.install), ["lib-2.0-1"])

    def test_dev_only_package_error_names_channel(self):
        with self.assertRaises(R.ResolveError) as cm:
            R.resolve(["lib"], [pkg("lib", channel="dev")])
        self.assertIn("dev", str(cm.exception))

    def test_channel_applies_to_dependencies(self):
        av = [pkg("app", depends=["lib"]), pkg("lib", channel="dev")]
        with self.assertRaises(R.ResolveError):
            R.resolve(["app"], av)

    # ---- repo priority ----
    def test_higher_priority_repo_wins_over_newer_version(self):
        av = [pkg("lib", "2.0-1", repo="third", priority=50),
              pkg("lib", "1.0-1", repo="core", priority=100)]
        self.assertEqual(names(R.resolve(["lib"], av).install), ["lib-1.0-1"])

    def test_equal_priority_newest_wins(self):
        av = [pkg("lib", "2.0-1", repo="extra"), pkg("lib", "1.0-1", repo="core")]
        self.assertEqual(names(R.resolve(["lib"], av).install), ["lib-2.0-1"])

    def test_input_not_mutated(self):
        av = [pkg("app", depends=["lib"]), pkg("lib")]
        import copy
        before = copy.deepcopy(av)
        R.resolve(["app"], av)
        self.assertEqual(av, before)


class IndexAndCliTests(unittest.TestCase):
    def test_load_stanza_index(self):
        recs = R.load_index(os.path.join(FIX, "index_small.stanza"))
        self.assertEqual([r["name"] for r in recs], ["app", "libfoo", "busybox"])
        app = recs[0]
        self.assertEqual((app["version"], app["release"]), ("2.0", "1"))
        self.assertEqual(app["depends"], ["libfoo >= 1.0", "sh | busybox"])
        self.assertEqual((app["repo"], app["channel"]), ("core", "stable"))
        self.assertEqual(recs[2]["provides"], ["sh"])

    def test_stanza_index_resolves(self):
        recs = R.load_index(os.path.join(FIX, "index_small.stanza"), priority=100)
        p = R.resolve(["app"], recs)
        self.assertEqual(sorted(x["name"] for x in p.install), ["app", "busybox", "libfoo"])

    def test_header_validation(self):
        # REPOSITORY.md: first stanza is the header with Index-Format. These should be rejected.
        for name in ("index_nohdr.stanza", "index_badfmt.stanza"):
            with self.assertRaises(Exception, msg=name):
                R.load_index(os.path.join(FIX, name))

    def run_cli(self, *args):
        return subprocess.run([sys.executable, "-I", TOOL] + list(args),
                              capture_output=True, text=True, timeout=30)

    def test_cli_ok(self):
        r = self.run_cli(os.path.join(FIX, "index_small.stanza"), "app")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("app", r.stdout)

    def test_cli_unresolvable_exit_1(self):
        r = self.run_cli(os.path.join(FIX, "index_small.stanza"), "ghost")
        self.assertEqual(r.returncode, 1)
        self.assertIn("error: E_RESOLVE:", r.stderr)

    def test_cli_usage_and_bad_index_exit_2(self):
        self.assertEqual(self.run_cli().returncode, 2)
        self.assertEqual(self.run_cli(os.path.join(FIX, "nope"), "x").returncode, 2)
        self.assertEqual(self.run_cli(os.path.join(FIX, "log_good.jsonl"), "x").returncode, 2)


if __name__ == "__main__":
    unittest.main()
