"""Tests for lint_runners.py: every fixture must give exactly its recorded verdict
(lint_fixtures/EXPECTED), plus edge cases through lint_text() and the CLI. Nothing here
runs QEMU or writes files; the fixtures are inert text."""
import os
import subprocess
import sys
import unittest

import lint_runners as L

HERE = os.path.dirname(os.path.abspath(__file__))
FIX = os.path.join(HERE, "lint_fixtures")
TOOL = os.path.join(HERE, "lint_runners.py")
Q = "qemu-system-axvfixture"  # does not exist: nothing can start


def verdict(sites):
    live = sorted({"%s@%d" % (f.rule, f.line) for s in sites for f in s.findings if not f.suppressed})
    sup = sorted({"%s@%d" % (f.rule, f.line) for s in sites for f in s.findings if f.suppressed})
    return live, sup


def rules(text, kind="sh"):
    live, _ = verdict(L.lint_text(text, kind))
    return sorted({x.split("@")[0] for x in live})


def parse_expected():
    out = {}
    with open(os.path.join(FIX, "EXPECTED")) as f:
        for ln in f:
            ln = ln.strip()
            if not ln or ln.startswith("#"):
                continue
            name, rest = ln.split(" ", 1)
            sup = ""
            if " suppressed:" in rest:
                rest, sup = rest.split(" suppressed:", 1)
            live = [] if rest == "clean" else rest.split(",")
            out[name] = (sorted(live), sorted(sup.split(",")) if sup else [])
    return out


class Fixtures(unittest.TestCase):
    def test_every_fixture_has_exactly_its_expected_verdict(self):
        exp = parse_expected()
        on_disk = sorted(f for f in os.listdir(FIX) if f.endswith(".fixture"))
        self.assertEqual(sorted(exp), on_disk, "EXPECTED and the fixture files differ")
        for name, (live, sup) in sorted(exp.items()):
            with self.subTest(fixture=name):
                self.assertEqual(verdict(L.lint_file(os.path.join(FIX, name))), (live, sup))

    def test_bad_fixtures_all_fail_good_all_pass(self):
        for name in sorted(os.listdir(FIX)):
            if not name.endswith(".fixture"):
                continue
            rc = subprocess.run([sys.executable, TOOL, os.path.join(FIX, name)],
                                capture_output=True, text=True).returncode
            with self.subTest(fixture=name):
                self.assertEqual(rc, 1 if name.startswith("bad_") else 0, name)

    def test_fixtures_are_inert(self):
        for name in os.listdir(FIX):
            path = os.path.join(FIX, name)
            if not os.path.isfile(path):
                continue
            with self.subTest(fixture=name):
                self.assertEqual(os.stat(path).st_mode & 0o111, 0, "executable bit set")
                if name.endswith(".fixture"):
                    with open(path) as f:
                        body = f.read()
                    self.assertIn("never executed", body)
                    self.assertNotIn("qemu-system-x86_64", body)
                    self.assertNotIn("qemu-system-aarch64", body)

    def test_directory_walk_never_picks_up_fixtures(self):
        r = subprocess.run([sys.executable, TOOL, FIX], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertIn("0 files", r.stderr)

    def test_explicit_fixtures_flag_walks_them(self):
        r = subprocess.run([sys.executable, TOOL, "--fixtures", FIX], capture_output=True, text=True)
        self.assertEqual(r.returncode, 1)
        self.assertIn("bad_or_true.sh.fixture:4: MASKED", r.stdout)


class ShellEdgeCases(unittest.TestCase):
    def test_continuation_lines_report_the_first_line(self):
        t = "set -u\n%s -display none \\\n  -serial file:x \\\n  || true\n" % Q
        live, _ = verdict(L.lint_text(t, "sh"))
        self.assertEqual(live, ["MASKED@2"])

    def test_heredoc_body_and_quotes_are_not_launches(self):
        t = ("cat <<'EOF'\n%s -display none || true\nEOF\n"
             "echo '%s -display none || true'\nprintf '%%s\\n' \"%s\"\n" % (Q, Q, Q))
        self.assertEqual(L.lint_text(t, "sh"), [])

    def test_multiline_quoted_string_stays_one_command(self):
        t = ("set -u\n%s -display none -serial file:l\nrc=$?\n"
             "printf 'rc=%%s\n' \"$rc\"\n" % Q)
        self.assertEqual(rules(t), ["RC_NOT_COMPARED"])

    def test_timeout_env_nice_prefixes_still_count(self):
        for pre in ("timeout -k 3 60", "env A=1", "nice -n 5", "exec", "setsid", "A=1"):
            with self.subTest(prefix=pre):
                self.assertEqual(rules("set -u\n%s %s -display none || true\n" % (pre, Q)), ["MASKED"])

    def test_variable_and_array_launchers(self):
        self.assertEqual(rules("set -u\nQEMU=${QEMU:-%s}\n\"$QEMU\" -display none || true\n" % Q), ["MASKED"])
        self.assertEqual(rules("set -u\na=(%s -m 1)\n\"${a[@]}\" || true\n" % Q), ["MASKED"])
        self.assertEqual(rules("set -u\nq=%s\ncmd=(\"$q\" -m 1)\n\"${cmd[@]}\" || true\n" % Q), ["MASKED"])

    def test_errexit_makes_a_plain_launch_checked_but_set_plus_e_does_not(self):
        self.assertEqual(rules("set -e\n%s -display none\necho x\n" % Q), [])
        self.assertEqual(rules("set -e\nset +e\n%s -display none\necho x\n" % Q), ["UNCHECKED"])

    def test_pipefail_forms(self):
        for setline in ("set -o pipefail", "set -euo pipefail", "set -eo pipefail"):
            with self.subTest(setline=setline):
                self.assertEqual(rules("%s\n%s -display none | tee l\n" % (setline, Q)), [])
        self.assertEqual(rules("set -e\n%s -display none | tee l\n" % Q), ["PIPE"])

    def test_pipestatus_counts(self):
        t = "%s -display none | tee l\nrc=${PIPESTATUS[0]}\n[ \"$rc\" = 33 ]\n" % Q
        self.assertEqual(rules(t), [])

    def test_or_branches(self):
        self.assertEqual(rules("set -u\n%s -x || exit 0\n" % Q), ["MASKED"])
        self.assertEqual(rules("set -u\n%s -x || echo failed\n" % Q), ["MASKED"])
        self.assertEqual(rules("set -u\n%s -x || { echo failed; exit 1; }\n" % Q), [])
        self.assertEqual(rules("set -u\n%s -x || die\n" % Q), [])

    def test_rc_used_only_in_echo_is_flagged_but_comparison_is_not(self):
        base = "set -u\n%s -x\nrc=$?\n" % Q
        self.assertEqual(rules(base + "echo \"rc=$rc\"\n"), ["RC_NOT_COMPARED"])
        self.assertEqual(rules(base + "[ \"$rc\" = 33 ]\n"), [])
        self.assertEqual(rules(base + "case $rc in 33) ;; *) exit 1;; esac\n"), [])
        self.assertEqual(rules(base + "exit \"$rc\"\n"), [])
        self.assertEqual(rules(base + "(( rc == 33 ))\n"), [])

    def test_background_with_wait_inside_if(self):
        t = "set -u\n%s -x &\npid=$!\nif ! kill -0 \"$pid\"; then wait \"$pid\"; r=$?; fi\n[ \"$r\" = 33 ]\n" % Q
        self.assertEqual(rules(t), [])

    def test_branch_ending_launch_captured_after_fi(self):
        t = ("set +e\nif [ \"$b\" = 1 ]; then\n  %s -x\nelse\n  %s -y\nfi\nrc=$?\nset -e\n"
             "[ \"$rc\" = 33 ]\n" % (Q, Q))
        self.assertEqual(rules(t), [])

    def test_wrapper_script_calls_are_launchers_and_labelled(self):
        sites = L.lint_text("set -u\nscripts/run-qemu.sh --iso x || true\n", "sh")
        self.assertEqual(len(sites), 1)
        self.assertEqual(sites[0].kind, "wrapper")
        self.assertTrue(sites[0].findings[0].via_wrapper)

    def test_wrapper_name_as_data_is_not_a_launch(self):
        t = "set -u\nstub scripts/run-qemu.sh run-qemu\nassert_contains x \"$OUT\" run-qemu.sh\n"
        self.assertEqual(L.lint_text(t, "sh"), [])

    def test_passthrough_function_launch(self):
        t = ("set -u\nrun_guarded() {\n  local t=$1; shift\n  \"$@\" &\n  wait $!; return $?\n}\n"
             "QEMU=%s\nrun_guarded 30 \"$QEMU\" -x\nrc=$?\n[ \"$rc\" = 33 ]\n" % Q)
        self.assertEqual(rules(t), [])
        self.assertEqual(len(L.lint_text(t, "sh")), 1)

    def test_probes_are_not_launches(self):
        for line in ("command -v %s", "which %s", "type %s", "%s --version", "%s -version | head -1",
                     "shutil=%s", "[ -x %s ]"):
            with self.subTest(line=line):
                self.assertEqual(L.lint_text("set -u\n" + (line % Q) + "\n", "sh"), [])

    def test_suppression_needs_a_reason_and_line_or_line_above(self):
        base = "set -u\n"
        above = base + "# axv-lint: allow warm-up, not a verdict\n%s -x || true\n" % Q
        same = base + "%s -x || true   # axv-lint: allow warm-up, not a verdict\n" % Q
        none = base + "%s -x || true   # axv-lint: allow\n" % Q
        far = base + "# axv-lint: allow reason\n\n%s -x || true\n" % Q
        self.assertEqual(rules(above), [])
        self.assertEqual(rules(same), [])
        self.assertEqual(rules(none), ["MASKED", "SUPPRESS_REASON"])
        self.assertEqual(rules(far), ["MASKED"])

    def test_noreboot_only_rule_needs_no_log_verdict_and_no_debug_exit(self):
        self.assertEqual(rules("set -u\n%s -no-reboot -x\nrc=$?\n[ \"$rc\" = 0 ]\n" % Q), ["NOREBOOT_ONLY"])
        self.assertEqual(rules("set -u\n%s -no-reboot -x\nrc=$?\n[ \"$rc\" = 0 ] && grep -q 'AXV-TEST END' l\n" % Q), [])
        self.assertEqual(rules("set -u\n%s -no-reboot -device isa-debug-exit -x\nrc=$?\n[ \"$rc\" = 33 ]\n" % Q), [])

    def test_log_only_rule(self):
        base = "set -u\n%s -device isa-debug-exit,iobase=0xf4 -x\nrc=$?\n" % Q
        self.assertEqual(rules(base + "grep -q 'AXV-TEST PASS' l && echo ok\n"), ["LOG_ONLY", "RC_NOT_COMPARED"])
        self.assertEqual(rules(base + "[ \"$rc\" = 33 ] && grep -q 'AXV-TEST PASS' l\n"), [])


class MakeAndPython(unittest.TestCase):
    def test_make_prefixes_and_pipes(self):
        self.assertEqual(rules("run:\n\t-%s -x\n" % Q, "make"), ["MASKED"])
        self.assertEqual(rules("run:\n\t@-%s -x\n" % Q, "make"), ["MASKED"])
        self.assertEqual(rules("run:\n\t%s -x | tee l\n" % Q, "make"), ["PIPE"])
        self.assertEqual(rules("SHELL=/bin/bash\n.SHELLFLAGS=-o pipefail -c\nrun:\n\t%s -x | tee l\n" % Q, "make"), [])
        self.assertEqual(rules("Q=%s\nrun:\n\t$(Q) -x\n" % Q, "make"), [])
        self.assertEqual(rules("run:\n\t@echo '%s -x || true'\n" % Q, "make"), [])

    def test_python_forms(self):
        def py(body):
            return rules("import subprocess, os, shutil\n" + body, "py")
        self.assertEqual(py("subprocess.run(['%s', '-x'])\n" % Q), ["PY_UNCHECKED"])
        self.assertEqual(py("subprocess.run(['%s', '-x'], check=True)\n" % Q), [])
        self.assertEqual(py("r = subprocess.run(['%s'])\nassert r.returncode == 33\n" % Q), [])
        self.assertEqual(py("def f():\n    r = subprocess.run(['%s'])\n    return r\n" % Q), [])
        self.assertEqual(py("os.system('%s -x')\n" % Q), ["PY_UNCHECKED"])
        self.assertEqual(py("rc = os.system('%s -x')\nif rc:\n    raise SystemExit(1)\n" % Q), [])
        self.assertEqual(py("try:\n    subprocess.check_call(['%s'])\nexcept Exception:\n    pass\n" % Q), ["PY_MASKED"])
        self.assertEqual(py("p = subprocess.Popen(['%s'])\np.wait()\n" % Q), ["PY_UNCHECKED"])
        self.assertEqual(py("p = subprocess.Popen(['%s'])\nrc = p.wait()\nassert rc == 33\n" % Q), [])
        self.assertEqual(py("subprocess.run(['%s', '--version'])\n" % Q), [])
        self.assertEqual(py("subprocess.run(['ls'])\n"), [])
        self.assertEqual(py("QEMU = shutil.which('%s')\nsubprocess.run([QEMU, '-x'])\n" % Q), ["PY_UNCHECKED"])
        self.assertEqual(py("def mk():\n    cmd = [args.qemu, '-x']\n    return cmd\ncmd = mk()\nsubprocess.run(cmd)\n"),
                         ["PY_UNCHECKED"])

    def test_python_suppression(self):
        t = "import subprocess\n# axv-lint: allow warm-up\nsubprocess.run(['%s'])\n" % Q
        live, sup = verdict(L.lint_text(t, "py"))
        self.assertEqual((live, sup), ([], ["PY_UNCHECKED@3"]))


class Cli(unittest.TestCase):
    def run_tool(self, *args):
        return subprocess.run([sys.executable, TOOL, *args], capture_output=True, text=True)

    def test_clean_file_exit_0_and_finding_exit_1_with_file_line(self):
        ok = self.run_tool(os.path.join(FIX, "good_rc_compare.sh.fixture"))
        self.assertEqual(ok.returncode, 0)
        bad = self.run_tool(os.path.join(FIX, "bad_or_true.sh.fixture"))
        self.assertEqual(bad.returncode, 1)
        self.assertRegex(bad.stdout, r"bad_or_true\.sh\.fixture:4: MASKED: ")

    def test_missing_path_is_usage_error(self):
        self.assertEqual(self.run_tool("/nonexistent/path").returncode, 2)

    def test_list_shows_every_site_and_json_parses(self):
        r = self.run_tool("--list", os.path.join(FIX, "good_rc_compare.sh.fixture"))
        self.assertIn("launch(qemu) -> ok", r.stdout)
        import json
        j = json.loads(self.run_tool("--json", os.path.join(FIX, "bad_or_true.sh.fixture")).stdout)
        self.assertEqual(j["launch_sites"], 1)
        self.assertEqual(j["findings"][0]["rule"], "MASKED")

    def test_own_sources_have_no_launch_findings(self):
        r = self.run_tool(os.path.join(HERE, "lint_runners.py"), os.path.join(HERE, "lint_dumpable.py"),
                          os.path.join(HERE, "test_lint_runners.py"))
        self.assertEqual(r.returncode, 0, r.stdout)


if __name__ == "__main__":
    unittest.main()
