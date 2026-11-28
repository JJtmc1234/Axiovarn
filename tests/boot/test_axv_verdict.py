# SPDX-License-Identifier: MIT
"""End-to-end verdict regression tests for axv-test (T004, written by L01 for L08).

Runs the real axv-test, supervise.py and axv_parse against a fake runner
(AXV_RUN_SH), so no QEMU is started. Each test asserts that the harness
never reports a pass without a good verdict and maps failures to the right
exit code (0 pass, 1 fail/crash, 2 timeout, 3 harness error).

Scratch files go under ~/.cache/axiovarn/boot-tests (override AXV_TEST_TMP),
never /tmp, and are removed after each test.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
AXV_TEST = os.path.join(HERE, "axv-test")
CACHE = os.environ.get("AXV_TEST_TMP") or os.path.expanduser("~/.cache/axiovarn/boot-tests")

PASS_LOG = "AXV-TEST BEGIN s1\nAXV-TEST PASS s1.a\nAXV-TEST END s1 pass=1 fail=0 skip=0\n"
FAIL_LOG = "AXV-TEST BEGIN s1\nAXV-TEST FAIL s1.a boom\nAXV-TEST END s1 pass=0 fail=1 skip=0\n"
BEGIN_ONLY = "AXV-TEST BEGIN s1\nAXV-TEST PASS s1.a\n"

RUNNER = """#!/bin/sh
# fake run.sh: write $LOG_TEXT to the serial log, then exit with $RC
printf '%s' "$LOG_TEXT" > "$AXV_RUN_DIR/serial.log"
exit "${RC:-0}"
"""


class Verdict(unittest.TestCase):
    def setUp(self):
        os.makedirs(CACHE, exist_ok=True)
        self.d = tempfile.mkdtemp(prefix="verdict-", dir=CACHE)
        self.addCleanup(shutil.rmtree, self.d, True)
        self.runner = os.path.join(self.d, "run.sh")
        with open(self.runner, "w") as f:
            f.write(RUNNER)
        os.chmod(self.runner, 0o755)
        self.base = os.path.join(self.d, "runs")
        # axv-test reports a missing image as harness error 3; the fake runner ignores contents.
        self.image = os.path.join(self.d, "empty.img")
        open(self.image, "wb").close()

    def run_axv(self, log, rc, extra=None, base=None):
        """Run axv-test --json on an ad hoc image; return (exit code, report or None, stderr)."""
        env = dict(os.environ, AXV_RUN_SH=self.runner, LOG_TEXT=log, RC=str(rc))
        argv = [sys.executable, AXV_TEST, "--json", "--image", self.image, "--name", "t",
                "--timeout", "10", "--run-dir", base or self.base]
        argv += extra if extra is not None else ["--expect-suite", "s1"]
        p = subprocess.run(argv, env=env, capture_output=True, text=True, timeout=60)
        try:
            rep = json.loads(p.stdout)
        except ValueError:
            rep = None
        return p.returncode, rep, p.stderr

    def outcome(self, rep):
        return rep["cases"][0]["outcome"]

    # --- things that must hold today ---------------------------------------------------
    def test_clean_pass(self):
        rc, rep, _ = self.run_axv(PASS_LOG, 33)
        self.assertEqual((rc, self.outcome(rep)), (0, "pass"))

    def test_empty_log_fails(self):
        rc, rep, _ = self.run_axv("", 0)
        self.assertEqual((rc, self.outcome(rep)), (1, "fail"))

    def test_begin_without_end_never_passes(self):
        for code in (0, 33):
            rc, rep, _ = self.run_axv(BEGIN_ONLY, code)
            self.assertEqual(rc, 1, "exit %s with BEGIN-only log" % code)
            self.assertNotEqual(self.outcome(rep), "pass")

    def test_guest_fail_marker_fails(self):
        rc, rep, _ = self.run_axv(FAIL_LOG, 35)
        self.assertEqual((rc, self.outcome(rep)), (1, "fail"))

    def test_runner_exit_125_is_harness_error(self):
        rc, rep, _ = self.run_axv(PASS_LOG, 125)
        self.assertEqual((rc, self.outcome(rep)), (3, "harness_error"))

    def test_missing_expected_suite_fails(self):
        rc, rep, _ = self.run_axv(PASS_LOG, 33, ["--expect-suite", "s1", "--expect-suite", "s2"])
        self.assertEqual((rc, self.outcome(rep)), (1, "fail"))

    # --- EXPECTED TO FAIL until W05's fixes land (L01 review findings 1-3) --------------
    def test_failure_exit_code_35_with_passing_log_must_not_pass(self):
        # Guest printed a passing suite, then wrote the isa-debug-exit failure code.
        rc, rep, _ = self.run_axv(PASS_LOG, 35)
        self.assertNotEqual(self.outcome(rep), "pass", "reported PASS although the guest exited 35")
        self.assertEqual(rc, 1)

    def test_uncaught_exception_is_harness_error_exit_3(self):
        # /proc/self exists but cannot hold run dirs: new_run_dir raises inside run_jobs.
        rc, _rep, err = self.run_axv(PASS_LOG, 33, base="/proc/self")
        self.assertEqual(rc, 3, "expected exit 3 (harness error), got %s; stderr tail: %s"
                         % (rc, err.strip().splitlines()[-1:] or ""))

    def test_case_without_expect_suites_is_harness_error(self):
        case = os.path.join(self.d, "noexpect.case")
        with open(case, "w") as f:
            f.write("name=noexpect\nimage=%s\ntimeout=10\n" % self.image)
        env = dict(os.environ, AXV_RUN_SH=self.runner, LOG_TEXT=PASS_LOG, RC="33")
        p = subprocess.run([sys.executable, AXV_TEST, "--run-dir", self.base, case],
                           env=env, capture_output=True, text=True, timeout=60)
        self.assertEqual(p.returncode, 3, "stdout: %s stderr: %s" % (p.stdout, p.stderr))


if __name__ == "__main__":
    unittest.main()
