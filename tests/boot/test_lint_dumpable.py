"""Tests for lint_dumpable.py. Fixtures are inert text/C under lint_fixtures/dumpable/ and
are never built or run. The trigger words below are assembled at run time so that this
file itself contains no crash trigger."""
import os
import subprocess
import sys
import unittest

import lint_dumpable as D

HERE = os.path.dirname(os.path.abspath(__file__))
FIX = os.path.join(HERE, "lint_fixtures", "dumpable")
TOOL = os.path.join(HERE, "lint_dumpable.py")
SEGV = "SEG" + "V"
ABRT = "AB" + "RT"


def check(path):
    kind = D.classify(path)
    with open(path) as f:
        text = f.read()
    findings, _ = D.lint_text(text, kind, path, D.repo_root_of(os.path.dirname(path)), {})
    return sorted("%s@%d" % (f.rule, f.line) for f in findings)


def parse_expected():
    out = {}
    with open(os.path.join(HERE, "lint_fixtures", "EXPECTED_DUMPABLE")) as f:
        for ln in f:
            ln = ln.strip()
            if ln and not ln.startswith("#"):
                name, rest = ln.split(" ", 1)
                out[name] = [] if rest == "clean" else sorted(rest.split(","))
    return out


class Fixtures(unittest.TestCase):
    def test_every_fixture_has_exactly_its_expected_verdict(self):
        exp = parse_expected()
        on_disk = []
        for dp, _, fns in os.walk(FIX):
            on_disk += [os.path.relpath(os.path.join(dp, f), os.path.dirname(FIX)) for f in fns]
        self.assertEqual(sorted(exp), sorted(on_disk))
        for name, want in sorted(exp.items()):
            with self.subTest(fixture=name):
                self.assertEqual(check(os.path.join(os.path.dirname(FIX), name)), want)

    def test_directory_walk_skips_fixtures(self):
        r = subprocess.run([sys.executable, TOOL, FIX], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout)

    def test_fixture_c_files_are_not_executable_and_marked_inert(self):
        for dp, _, fns in os.walk(FIX):
            for fn in fns:
                p = os.path.join(dp, fn)
                self.assertEqual(os.stat(p).st_mode & 0o111, 0, p)
                with open(p) as f:
                    self.assertIn("INERT", f.read())


class Rules(unittest.TestCase):
    def lint(self, text, kind):
        f, i = D.lint_text(text, kind, "<t>", ".", {})
        return sorted({x.rule for x in f}), i

    def test_kill_forms_in_shell(self):
        for sig in ("-" + SEGV, "-s " + ABRT, "-11", "-6", "-SIG" + SEGV, "-BUS", "-FPE", "-ILL"):
            with self.subTest(sig=sig):
                self.assertEqual(self.lint("kill %s $$\n" % sig, "sh")[0], ["DUMP_TRIGGER"])
        for sig in ("-USR1", "-TERM", "-KILL", "-9", "-HUP", "-INT", "-s TERM", "-0"):
            with self.subTest(sig=sig):
                self.assertEqual(self.lint("kill %s $$\n" % sig, "sh")[0], [])

    def test_comments_strings_and_heredocs_are_not_triggers(self):
        t = "# kill -%s $$\necho 'kill -%s'\ncat <<EOF\nkill -%s $$\nEOF\n" % (SEGV, SEGV, SEGV)
        self.assertEqual(self.lint(t, "sh")[0], [])

    def test_shell_command_string_passed_to_sh_c_is_a_trigger(self):
        self.assertEqual(self.lint("sh -c 'kill -%s $$'\n" % SEGV, "sh")[0], ["DUMP_TRIGGER"])

    def test_python_triggers(self):
        self.assertEqual(self.lint("import os\nos.abort()\n", "py")[0], ["DUMP_TRIGGER"])
        self.assertEqual(self.lint("import os, signal\nos.kill(1, signal.SIG%s)\n" % SEGV, "py")[0],
                         ["DUMP_TRIGGER"])
        self.assertEqual(self.lint("import os, signal\nos.kill(1, signal.SIGUSR1)\n", "py")[0], [])
        self.assertEqual(self.lint("def f():\n    '''os.abort() kill -%s'''\n" % SEGV, "py")[0], [])

    def test_c_triggers_need_a_dumpable_source_to_be_accepted(self):
        bad = "#include <stdlib.h>\nint main(void){ abort(); }\n"
        self.assertEqual(self.lint(bad, "c")[0], ["DUMP_TRIGGER"])
        good = "#include <sys/prctl.h>\nstatic void c(void){ prctl(PR_SET_DUMPABLE, 0); }\nint main(void){ abort(); }\n"
        self.assertEqual(self.lint(good, "c")[0], [])
        self.assertEqual(self.lint("/* abort() */ // raise(SIG%s)\nconst char *s = \"abort()\";\n" % SEGV, "c")[0], [])

    def test_suppression_needs_reason(self):
        t = "kill -%s $$ # axv-lint: allow\n" % SEGV
        self.assertEqual(self.lint(t, "sh")[0], ["DUMP_TRIGGER", "SUPPRESS_REASON"])
        t = "kill -%s $$ # axv-lint: allow sacrificial victim\n" % SEGV
        self.assertEqual(self.lint(t, "sh")[0], [])

    def test_info_for_hosted_programs_without_constructor(self):
        t = "#include <stdio.h>\nint main(void)\n{\n\treturn 0;\n}\n"
        f, info = D.lint_text(t, "c", "<t>", ".", {})
        self.assertEqual(f, [])
        self.assertEqual([i.rule for i in info], ["INFO"])


class Cli(unittest.TestCase):
    def test_exit_codes_and_info_flag(self):
        bad = os.path.join(FIX, "bad_kill_segv.sh.fixture")
        r = subprocess.run([sys.executable, TOOL, bad], capture_output=True, text=True)
        self.assertEqual(r.returncode, 1)
        self.assertRegex(r.stdout, r"bad_kill_segv\.sh\.fixture:3: DUMP_TRIGGER")
        ok = os.path.join(FIX, "good_py_usr1.py.fixture")
        self.assertEqual(subprocess.run([sys.executable, TOOL, ok], capture_output=True).returncode, 0)
        self.assertEqual(subprocess.run([sys.executable, TOOL, "/nonexistent"], capture_output=True).returncode, 2)
        prog = os.path.join(FIX, "san_bad", "prog.c")
        r = subprocess.run([sys.executable, TOOL, "--info", prog], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        self.assertIn("INFO", r.stdout)

    def test_own_sources_are_clean(self):
        r = subprocess.run([sys.executable, TOOL, os.path.join(HERE, "lint_dumpable.py"),
                            os.path.join(HERE, "lint_runners.py"), os.path.join(HERE, "test_lint_dumpable.py"),
                            os.path.join(HERE, "test_lint_runners.py")], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout)


if __name__ == "__main__":
    unittest.main()
