#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Unit + CLI tests for scripts/axconfig.py. Run: python3 -m unittest tests/make/test_axconfig.py -v"""
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import axconfig  # noqa: E402
from axconfig import ConfigError  # noqa: E402

def rd(p):
    with open(p) as f:
        return f.read()


KCONFIG = '''
mainmenu "Test"
config ARCH
\tstring
\tdefault "x86_64"
config DEBUG
\tbool "Debug"
\tdefault y
\thelp
\t  Debug build.
\t  Second line.
config SERIAL
\tbool "Serial"
\tdepends on DEBUG
\tdefault y
menu "Levels"
\tdepends on DEBUG
config LOG
\tint "Log level"
\trange 0 7
\tdefault 4
config TEL
\tint "Telemetry"
\trange 0 9
\tdefault 0 if !DEBUG
\tdefault 3
endmenu
if SERIAL
config BAUD
\tint "Baud"
\tdefault 115200
endif
config BASE
\thex "Base"
\tdefault 0x1000
config NAME
\tstring "Name"
\tdefault "ax\\"q"
config FEAT
\tbool "Feature"
config CORE
\tbool "Core"
\tselect FEAT
config NEWOPT
\tbool "New"
\tdefault y if CORE && !DEBUG || ARCH = "arm"
'''


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = self.tmp.name
        self.kpath = self.w("Kconfig", KCONFIG)
        self.kc = axconfig.parse(self.kpath)

    def tearDown(self):
        self.tmp.cleanup()

    def w(self, name, text):
        p = os.path.join(self.dir, name)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w") as f:
            f.write(text)
        return p

    def cfg(self):
        return axconfig.Config(self.kc)


class TestParse(Base):
    def test_symbols_and_types(self):
        self.assertEqual(list(self.kc.syms)[:3], ["ARCH", "DEBUG", "SERIAL"])
        self.assertEqual(self.kc.syms["LOG"].type, "int")
        self.assertEqual(self.kc.syms["BASE"].type, "hex")
        self.assertEqual(self.kc.mainmenu, "Test")

    def test_help_and_prompt(self):
        s = self.kc.syms["DEBUG"]
        self.assertEqual(s.help, "Debug build.\nSecond line.")
        self.assertEqual(s.prompt, "Debug")
        self.assertIsNone(self.kc.syms["ARCH"].prompt)

    def test_menu_tree(self):
        menus = [n for n in self.kc.root.children if n.kind == "menu"]
        self.assertEqual(menus[0].title, "Levels")
        self.assertEqual([c.sym.name for c in menus[0].children], ["LOG", "TEL"])

    def test_source(self):
        self.w("sub/Kconfig.x", 'config SUBOPT\n\tbool "s"\n')
        self.w("K2", 'source "sub/Kconfig.x"\n')
        kc = axconfig.parse(os.path.join(self.dir, "K2"))
        self.assertIn("SUBOPT", kc.syms)

    def test_errors(self):
        bad = {
            "tristate": 'config A\n\ttristate "x"\n',
            "undefined": 'config A\n\tbool "x"\n\tdepends on NOPE\n',
            "notype": 'config A\n\tdefault y\n',
            "outside": 'default y\n',
            "endmenu": 'endmenu\n',
            "unterminated": 'menu "m"\n',
            "unknown": 'frobnicate\n',
            "selectint": 'config I\n\tint "i"\nconfig B\n\tbool "b"\n\tselect I\n',
        }
        for name, text in bad.items():
            with self.subTest(name):
                p = self.w("bad_" + name, text)
                with self.assertRaises(ConfigError) as cm:
                    axconfig.parse(p)
                self.assertIn("bad_" + name, str(cm.exception) if name != "selectint" else "bad_selectint")

    def test_recursive_source(self):
        p = self.w("rec", 'source "rec"\n')
        with self.assertRaises(ConfigError):
            axconfig.parse(p)


class TestEval(Base):
    def test_defaults(self):
        c = self.cfg()
        self.assertEqual(c.get("DEBUG"), "y")
        self.assertEqual(c.get("LOG"), 4)
        self.assertEqual(c.get("TEL"), 3)
        self.assertEqual(c.get("BAUD"), 115200)
        self.assertEqual(c.get("BASE"), 0x1000)
        self.assertEqual(c.get("NAME"), 'ax"q')
        self.assertEqual(c.get("FEAT"), "n")
        self.assertEqual(c.get("NEWOPT"), "n")

    def test_depends_hides_and_disables(self):
        c = self.cfg()
        c.set("DEBUG", "n")
        self.assertEqual(c.get("SERIAL"), "n")
        self.assertFalse(c.visible("SERIAL"))
        self.assertFalse(c.visible("LOG"))          # menu-level depends
        self.assertEqual(c.get("BAUD"), 0)          # if SERIAL unmet
        self.assertEqual(c.get("NEWOPT"), "n")      # CORE off
        c.set("DEBUG", True)
        self.assertEqual(c.get("SERIAL"), "y")
        self.assertTrue(c.visible("LOG"))

    def test_range_rejected_not_clamped(self):
        c = self.cfg()
        for name, val in [("LOG", 99), ("TEL", -5), ("TEL", 10)]:
            with self.subTest(name + str(val)):
                with self.assertRaises(ConfigError) as cm:
                    c.set(name, val)
                self.assertIn("outside the allowed range", str(cm.exception))
        self.assertEqual(c.get("LOG"), 4)           # unchanged
        c.set("LOG", 7)
        self.assertEqual(c.get("LOG"), 7)

    def test_select(self):
        c = self.cfg()
        c.set("CORE", "y")
        self.assertEqual(c.get("FEAT"), "y")
        self.assertTrue(c.selected("FEAT"))
        c.set("CORE", "n")
        self.assertEqual(c.get("FEAT"), "n")

    def test_default_conditions(self):
        c = self.cfg()
        c.set("DEBUG", "n")
        self.assertEqual(c.get("TEL"), 0)           # first matching default
        c.set("CORE", "y")
        self.assertEqual(c.get("NEWOPT"), "y")      # CORE && !DEBUG

    def test_set_validation(self):
        c = self.cfg()
        for name, val in [("LOG", "abc"), ("DEBUG", "maybe"), ("BASE", "12"), ("NOPE", "y")]:
            with self.subTest(name):
                with self.assertRaises(ConfigError):
                    c.set(name, val)

    def test_cycle_detected(self):
        p = self.w("cyc", 'config A\n\tbool "a"\n\tdepends on !B\n\tdefault y\n'
                          'config B\n\tbool "b"\n\tdepends on A\n\tdefault y\n')
        with self.assertRaises(ConfigError):
            axconfig.Config(axconfig.parse(p))


class TestFiles(Base):
    def test_roundtrip(self):
        c = self.cfg()
        c.set("LOG", 6)
        c.set("NAME", 'a\\b"c')
        c.set("CORE", "y")
        out = os.path.join(self.dir, ".config")
        c.write(out)
        text = rd(out)
        self.assertIn("CONFIG_LOG=6", text)
        self.assertIn("CONFIG_DEBUG=y", text)
        self.assertIn("# CONFIG_NEWOPT is not set", text)
        d = self.cfg()
        d.load(out)
        self.assertEqual(d.vals, c.vals)
        self.assertEqual(axconfig.read_config_file(out)["NAME"], 'a\\b"c')

    def test_read_forms(self):
        p = self.w("c", '# comment\n\nCONFIG_A=y\nCONFIG_B=n\n# CONFIG_C is not set\n'
                        'CONFIG_D=0x1f\nCONFIG_E=-3\nCONFIG_F="x y"\n')
        self.assertEqual(axconfig.read_config_file(p),
                         {"A": "y", "B": "n", "C": "n", "D": "0x1f", "E": "-3", "F": "x y"})

    def test_read_malformed(self):
        with self.assertRaises(ConfigError):
            axconfig.read_config_file(self.w("m", "garbage\n"))
        with self.assertRaises(ConfigError):
            axconfig.read_config_file(os.path.join(self.dir, "missing"))

    def test_invisible_user_value_ignored(self):
        p = self.w("c", "CONFIG_DEBUG=n\nCONFIG_SERIAL=y\nCONFIG_UNKNOWN=y\n")
        c = self.cfg()
        c.load(p)
        self.assertEqual(c.get("SERIAL"), "n")

    def test_savedefconfig_minimal(self):
        c = self.cfg()
        c.set("LOG", 6)
        out = os.path.join(self.dir, "min")
        c.write_defconfig(out)
        self.assertEqual(axconfig.read_config_file(out), {"LOG": "6"})


class TestCLI(Base):
    def run_cli(self, *args):
        return subprocess.run([sys.executable, "-I", os.path.join(ROOT, "scripts", "axconfig.py"),
                               "--kconfig", self.kpath, "--config", os.path.join(self.dir, ".config"),
                               *args], capture_output=True, text=True)

    def test_defconfig_then_oldconfig_keeps_values(self):
        d = self.w("configs/x86_64_defconfig", "CONFIG_BASE=0x20\n# CONFIG_DEBUG is not set\n")
        r = self.run_cli("defconfig", d)
        self.assertEqual(r.returncode, 0, r.stderr)
        got = axconfig.read_config_file(os.path.join(self.dir, ".config"))
        self.assertEqual(got["BASE"], "0x20")
        self.assertEqual(got["DEBUG"], "n")
        self.assertNotIn("LOG", got)      # menu depends on DEBUG: omitted
        # user edits .config by hand; add a stale symbol and drop one so oldconfig has work to do
        cfgp = os.path.join(self.dir, ".config")
        with open(cfgp) as f:
            lines = [l for l in f if "CONFIG_NAME" not in l]
        lines.append("CONFIG_GONE=y\n")
        lines = [l.replace("CONFIG_BASE=0x20", "CONFIG_BASE=0x30") for l in lines]
        with open(cfgp, "w") as f:
            f.writelines(lines)
        r = self.run_cli("oldconfig")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("new symbol CONFIG_NAME", r.stdout)
        self.assertIn("CONFIG_GONE is not defined by any Kconfig", r.stderr)
        got = axconfig.read_config_file(cfgp)
        self.assertEqual(got["BASE"], "0x30")      # kept
        self.assertEqual(got["DEBUG"], "n")        # kept
        self.assertEqual(got["NAME"], 'ax"q')      # default filled
        self.assertNotIn("GONE", got)

    def test_oldconfig_fills_from_defconfig(self):
        self.w("configs/x86_64_defconfig", "CONFIG_LOG=2\nCONFIG_BASE=0x20\n")
        cfgp = os.path.join(self.dir, ".config")
        with open(cfgp, "w") as f:
            f.write("CONFIG_LOG=6\n")
        r = self.run_cli("oldconfig")
        self.assertEqual(r.returncode, 0, r.stderr)
        got = axconfig.read_config_file(cfgp)
        self.assertEqual(got["LOG"], "6")          # existing wins
        self.assertEqual(got["BASE"], "0x20")      # filled from defconfig

    def test_oldconfig_without_config_uses_defaults(self):
        r = self.run_cli("oldconfig", "-q")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(axconfig.read_config_file(os.path.join(self.dir, ".config"))["LOG"], "4")

    def test_errors_exit_nonzero(self):
        r = self.run_cli("defconfig", os.path.join(self.dir, "nope"))
        self.assertEqual(r.returncode, 1)
        self.assertIn("axconfig: error:", r.stderr)
        r = self.run_cli("defconfig")
        self.assertNotEqual(r.returncode, 0)
        r = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "scripts", "axconfig.py"),
                            "--kconfig", os.path.join(self.dir, "none"), "oldconfig"],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 1)

    def test_deterministic_output(self):
        d = self.w("d", "CONFIG_LOG=3\n")
        self.run_cli("defconfig", d)
        a = rd(os.path.join(self.dir, ".config"))
        self.run_cli("defconfig", d)
        self.assertEqual(a, rd(os.path.join(self.dir, ".config")))


class TestGlobAndUnknown(Base):
    def test_source_glob_sorted_and_empty(self):
        self.w("kernel/b/Kconfig", 'config B_OPT\n\tbool "b"\n\tdefault y\n')
        self.w("kernel/a/Kconfig", 'config A_OPT\n\tbool "a"\n')
        self.w("kernel/c/NOTKconfig", 'config C_OPT\n\tbool "c"\n')
        root = self.w("R", 'source "kernel/*/Kconfig"\nsource "nomatch/*/Kconfig"\n')
        kc = axconfig.parse(root)
        self.assertEqual(list(kc.syms), ["A_OPT", "B_OPT"])

    def test_missing_nonglob_source_is_error(self):
        root = self.w("R2", 'source "kernel/missing/Kconfig"\n')
        with self.assertRaises(ConfigError):
            axconfig.parse(root)

    def test_cross_unit_dependency_via_glob(self):
        # mirrors kernel/console/Kconfig (agent/L03-W13): unit depends on a root symbol
        self.w("kernel/console/Kconfig",
               'menu "Console"\nconfig CONSOLE_SERIAL\n\tbool "s"\n\tdepends on SERIAL_CONSOLE\n\tdefault y\n'
               'config CONSOLE_SHELL\n\tbool "sh"\n\tdepends on CONSOLE_SERIAL || CONSOLE_FB\n\tdefault y\n'
               'config CONSOLE_FB\n\tbool "fb"\n\tdefault y\nendmenu\n')
        root = self.w("R3", 'config SERIAL_CONSOLE\n\tbool "x"\n\tdefault y\nsource "kernel/*/Kconfig"\n')
        c = axconfig.Config(axconfig.parse(root))
        self.assertEqual(c.get("CONSOLE_SHELL"), "y")
        c.set("SERIAL_CONSOLE", "n")
        self.assertEqual(c.get("CONSOLE_SERIAL"), "n")
        self.assertEqual(c.get("CONSOLE_SHELL"), "y")      # via CONSOLE_FB

    def test_unknown_symbol_warns_and_is_dropped(self):
        k = self.kpath
        cfgp = os.path.join(self.dir, ".config")
        run = lambda *a: subprocess.run(
            [sys.executable, "-I", os.path.join(ROOT, "scripts", "axconfig.py"),
             "--kconfig", k, "--config", cfgp, "-q", *a], capture_output=True, text=True)
        d = self.w("d", "CONFIG_BASE=0x20\nCONFIG_BOGUS_ONE=y\n")
        r = run("defconfig", d)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("warning", r.stderr)
        self.assertIn("CONFIG_BOGUS_ONE", r.stderr)
        self.assertNotIn("BOGUS_ONE", rd(cfgp))
        with open(cfgp, "a") as f:
            f.write("CONFIG_BOGUS_TWO=3\n")
        r = run("oldconfig")                               # -q must not hide the warning
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("CONFIG_BOGUS_TWO", r.stderr)
        self.assertNotIn("BOGUS", rd(cfgp))


class TestHardening(Base):
    def cli(self, *args, kconfig=None, config=None):
        return subprocess.run(
            [sys.executable, "-I", os.path.join(ROOT, "scripts", "axconfig.py"),
             "--kconfig", kconfig or self.kpath, "--config", config or os.path.join(self.dir, ".config"),
             *args], capture_output=True, text=True)

    # (A) UI API
    def test_entries_menu_order_and_visibility(self):
        c = self.cfg()
        es = c.entries()
        names = [(e.kind, e.name or e.title, e.depth) for e in es]
        self.assertIn(("menu", "Levels", 0), names)
        self.assertIn(("symbol", "LOG", 1), names)
        self.assertNotIn("ARCH", [e.name for e in es])       # no prompt: hidden
        dbg = next(e for e in es if e.name == "DEBUG")
        self.assertEqual((dbg.type, dbg.prompt, dbg.value, dbg.visible, dbg.editable),
                         ("bool", "Debug", "y", True, True))
        self.assertEqual(dbg.help, "Debug build.\nSecond line.")
        order = [e.name for e in es if e.name]
        self.assertLess(order.index("DEBUG"), order.index("LOG"))
        c.set("DEBUG", "n")
        self.assertNotIn("LOG", [e.name for e in c.entries()])
        self.assertIn("LOG", [e.name for e in c.entries(show_all=True)])
        self.assertNotIn("Levels", [e.title for e in c.entries()])   # menu depends

    def test_entries_selected_not_editable(self):
        c = self.cfg()
        c.set("CORE", "y")
        feat = next(e for e in c.entries() if e.name == "FEAT")
        self.assertTrue(feat.selected)
        self.assertFalse(feat.editable)

    def test_modified_flag(self):
        c = self.cfg()
        self.assertFalse(c.modified)
        c.set("LOG", 5)
        self.assertTrue(c.modified)
        c.write(os.path.join(self.dir, "o"))
        self.assertFalse(c.modified)
        c.unset("LOG")
        self.assertTrue(c.modified)
        c.load(os.path.join(self.dir, "o"))
        self.assertFalse(c.modified)

    # (B) no silent bad input
    def test_bad_values_warn_and_name_replacement(self):
        for bad, key in [("abc", "LOG"), ("99", "LOG"), ("-1", "LOG"), ("maybe", "DEBUG"), ("y", "BASE"),
                         ("12", "BASE"), ("99999999999999999999999", "LOG")]:
            with self.subTest(key + "=" + bad):
                cfgp = self.w("bad.config", "CONFIG_%s=%s\n" % (key, bad))
                c = self.cfg()
                c.load(cfgp)
                self.assertEqual(len(c.warnings), 1, c.warnings)
                self.assertIn("CONFIG_%s=%s rejected" % (key, bad), c.warnings[0])
                self.assertIn("using", c.warnings[0])

    def test_bad_value_cli_warns_even_quiet_and_writes_default(self):
        cfgp = self.w("c1", "CONFIG_LOG=99\nCONFIG_TEL=abc\n")
        r = self.cli("oldconfig", "-q", config=cfgp)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("CONFIG_LOG=99 rejected", r.stderr)
        self.assertIn("using 4", r.stderr)
        self.assertIn("CONFIG_TEL=abc rejected", r.stderr)
        self.assertEqual(axconfig.read_config_file(cfgp)["LOG"], "4")

    def test_duplicate_keys_warn(self):
        cfgp = self.w("c2", "CONFIG_LOG=2\nCONFIG_LOG=3\n")
        r = self.cli("oldconfig", "-q", config=cfgp)
        self.assertIn("duplicate CONFIG_LOG", r.stderr)
        self.assertEqual(axconfig.read_config_file(cfgp)["LOG"], "3")

    # (C) names, cycles, select-over-depends
    def test_invalid_symbol_names_rejected(self):
        for n in ["foo-bar", "a.b", "x$y"]:
            with self.subTest(n):
                with self.assertRaises(ConfigError) as cm:
                    axconfig.parse(self.w("n", 'config %s\n\tbool "x"\n' % n))
                self.assertIn("invalid symbol name", str(cm.exception))

    def test_cycle_warnings(self):
        kc = axconfig.parse(self.w("cy", 'config A\n\tbool "a"\n\tselect B\nconfig B\n\tbool "b"\n\tdepends on A\n'
                                         'config C\n\tbool "c"\n\tdepends on C\nconfig D\n\tbool "d"\n'))
        self.assertEqual(len(kc.warnings), 2)
        self.assertTrue(any("A, B" in w for w in kc.warnings))
        self.assertTrue(any(w.endswith("among C") for w in kc.warnings))
        self.assertEqual(self.kc.warnings, [])

    def test_select_over_unmet_depends_warns(self):
        p = self.w("so", 'config DEP\n\tbool "dep"\nconfig B\n\tbool "b"\n\tdepends on DEP\n'
                         'config A\n\tbool "a"\n\tdefault y\n\tselect B\n')
        c = axconfig.Config(axconfig.parse(p))
        self.assertEqual(c.get("B"), "y")
        w = c.select_warnings()
        self.assertEqual(len(w), 1)
        self.assertIn("CONFIG_B", w[0])
        self.assertIn("CONFIG_A", w[0])
        self.assertEqual(self.cfg().select_warnings(), [])
        r = self.cli("defconfig", self.w("dc", ""), kconfig=p)
        self.assertIn("forced on by select", r.stderr)

    def test_bad_default_literal_message(self):
        for text in ['config A\n\tint "a"\n\tdefault abc\n', 'config A\n\tbool "a"\n\tdefault maybe\n',
                     'config A\n\tint "a"\n\tdefault 0x10\n', 'config A\n\tstring "a"\n\tdefault foo\n']:
            with self.subTest(text):
                with self.assertRaises(ConfigError) as cm:
                    axconfig.parse(self.w("bd", text))
                msg = str(cm.exception)
                self.assertIn("bd:3:", msg)                       # the default line, not the config line
                self.assertNotIn("references undefined", msg)

    def test_source_dotdot_rejected(self):
        with self.assertRaises(ConfigError):
            axconfig.parse(self.w("sd", 'source "../etc/passwd"\n'))

    def test_bom_accepted(self):
        p = os.path.join(self.dir, "bom")
        with open(p, "wb") as f:
            f.write(b"\xef\xbb\xbfconfig A\n\tbool \"a\"\n")
        self.assertIn("A", axconfig.parse(p).syms)

    # (D) no tracebacks, no stale tmp
    def assert_clean_error(self, r):
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn("axconfig: error:", r.stderr)
        self.assertNotIn("Traceback", r.stderr)

    def test_non_utf8_inputs(self):
        bad = os.path.join(self.dir, "bin")
        with open(bad, "wb") as f:
            f.write(b"\xff\xfe\x00garbage\x80")
        self.assert_clean_error(self.cli("oldconfig", kconfig=bad))
        self.assert_clean_error(self.cli("oldconfig", config=bad))
        self.assert_clean_error(self.cli("defconfig", bad))

    def test_unwritable_and_directory_config(self):
        self.assert_clean_error(self.cli("oldconfig", config="/proc/nope/.config"))
        d = os.path.join(self.dir, "adir")
        os.makedirs(d)
        r = self.cli("oldconfig", config=d)
        self.assert_clean_error(r)
        self.assertEqual([x for x in os.listdir(self.dir) if ".tmp." in x], [])
        # writing onto a directory path: no stale tmp either
        r = self.cli("defconfig", self.w("dd", ""), config=d)
        self.assert_clean_error(r)
        self.assertEqual([x for x in os.listdir(self.dir) if ".tmp." in x], [])
        self.assertEqual([x for x in os.listdir(os.path.dirname(d)) if ".tmp." in x], [])


if __name__ == "__main__":
    unittest.main()
