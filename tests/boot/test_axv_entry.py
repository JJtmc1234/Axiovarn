"""Unit tests for the axv-test entry point's judging logic (no QEMU)."""
import importlib.machinery
import importlib.util
import os
import tempfile
import types
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
_l = importlib.machinery.SourceFileLoader("axv_test_entry", os.path.join(HERE, "axv-test"))
_s = importlib.util.spec_from_loader("axv_test_entry", _l)
E = importlib.util.module_from_spec(_s)
_l.exec_module(E)
import axv_parse  # noqa: E402

PASS = "AXV-TEST BEGIN fx\nAXV-TEST PASS fx.a\nAXV-TEST END fx pass=1 fail=0 skip=0\n"
FAIL = "AXV-TEST BEGIN fx\nAXV-TEST FAIL fx.a x\nAXV-TEST END fx pass=0 fail=1 skip=0\n"
PART = "AXV-TEST BEGIN fx\nAXV-TEST PASS fx.a\n"


def judge(log, rc, **kw):
    case = types.SimpleNamespace(name="c", timeout=5, expect_suites=["fx"],
                                 expect_banner=None, **kw)
    with tempfile.TemporaryDirectory() as d:
        with open(os.path.join(d, "serial.log"), "w") as f:
            f.write(log)
        jr = types.SimpleNamespace(returncode=rc, run_dir=d, start=0, end=1, error="")
        return E.judge_case(case, jr, axv_parse.parse)


class T(unittest.TestCase):
    def test_pass(self):
        self.assertEqual(judge(PASS, 0)["outcome"], "pass")

    def test_fail_rc126_complete_is_fail_not_crash(self):  # exit-fail, qemu rc 35
        self.assertEqual(judge(FAIL, 126)["outcome"], "fail")

    def test_missing_end_timeout(self):
        self.assertEqual(judge(PART, 124)["outcome"], "timeout")

    def test_crash_without_end(self):
        self.assertEqual(judge(PART, 126)["outcome"], "crash")

    def test_complete_but_killed_has_note(self):
        r = judge(PASS, 124)
        self.assertEqual((r["outcome"], r["note"]), ("pass", "completed_before_timeout_kill"))

    def test_harness_error_codes(self):
        self.assertEqual(judge(PASS, 125)["outcome"], "harness_error")
        self.assertEqual(judge(PASS, 2)["outcome"], "harness_error")

    def test_empty_log_fails(self):
        self.assertEqual(judge("", 0)["outcome"], "fail")

    def test_exit_precedence(self):
        mk = lambda o: {"outcome": o}
        self.assertEqual(E.exit_code([mk("pass"), mk("fail")]), 1)
        self.assertEqual(E.exit_code([mk("fail"), mk("timeout")]), 2)
        self.assertEqual(E.exit_code([mk("timeout"), mk("harness_error")]), 3)
        self.assertEqual(E.exit_code([mk("pass")]), 0)

    def test_latest_symlink_relative_and_replaced(self):
        with tempfile.TemporaryDirectory() as b:
            for n in ("one", "two"):
                os.mkdir(os.path.join(b, n))
            E.point_latest([{"run_dir": os.path.join(b, "one")}])
            link = os.path.join(b, "latest")
            self.assertEqual(os.readlink(link), "one")
            E.point_latest([{"run_dir": os.path.join(b, "one")},
                            {"run_dir": os.path.join(b, "two")}, {"run_dir": ""}])
            self.assertEqual(os.readlink(link), "two")
            E.point_latest([{"run_dir": ""}])  # nothing ran: leave it alone
            self.assertEqual(os.readlink(link), "two")


if __name__ == "__main__":
    unittest.main()
