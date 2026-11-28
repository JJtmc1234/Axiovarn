# SPDX-License-Identifier: MIT
"""expect_exit=debug and expect_result=fail/fail_marker judging in axv-test."""
import importlib.machinery
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile
import types
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
_l = importlib.machinery.SourceFileLoader("axv_test_entry_c", os.path.join(HERE, "axv-test"))
_s = importlib.util.spec_from_loader("axv_test_entry_c", _l)
E = importlib.util.module_from_spec(_s)
_l.exec_module(E)
import axv_parse  # noqa: E402

MARK = "userspace: /init not found"
PANIC = "AXIOVARN PANIC: userspace: /init not found in initramfs\r\n"
HELLO = "init: hello\r\n"
PASS = "AXV-TEST BEGIN fx\nAXV-TEST PASS fx.a\nAXV-TEST END fx pass=1 fail=0 skip=0\n"
FAIL = "AXV-TEST BEGIN fx\nAXV-TEST FAIL fx.a x\nAXV-TEST END fx pass=0 fail=1 skip=0\n"


def judge(log, rc, child_exit=None, **kw):
    attrs = dict(name="c", timeout=5, expect_suites=[], expect_banner=None)
    attrs.update(kw)
    case = types.SimpleNamespace(**attrs)
    with tempfile.TemporaryDirectory() as d:
        with open(os.path.join(d, "serial.log"), "w") as f:
            f.write(log)
        if child_exit is not None:
            with open(os.path.join(d, "supervise.json"), "w") as f:
                f.write('{"child_exit": %d}' % child_exit)
        jr = types.SimpleNamespace(returncode=rc, run_dir=d, start=0, end=1, error="")
        return E.judge_case(case, jr, axv_parse.parse)


CTRL = dict(expect_exit="debug", expect_result="fail", fail_marker=MARK)


class ExpectExitDebug(unittest.TestCase):
    D = dict(expect_exit="debug", expect_banner="init: hello")

    def test_exit_33_and_banner_passes(self):
        r = judge(HELLO, 0, child_exit=33, **self.D)
        self.assertEqual(r["outcome"], "pass", r)

    def test_exit_33_without_banner_fails(self):
        self.assertEqual(judge("nothing\n", 0, child_exit=33, **self.D)["outcome"], "fail")

    def test_banner_but_exit_35_fails(self):
        r = judge(HELLO, 126, child_exit=35, **self.D)
        self.assertEqual(r["outcome"], "fail", r)
        self.assertIn("35", r["reason"])

    def test_banner_but_no_exit_status_is_never_pass(self):
        self.assertEqual(judge(HELLO, 0, **self.D)["outcome"], "crash")
        self.assertEqual(judge(HELLO, 0, child_exit=0, **self.D)["outcome"], "fail")
        self.assertEqual(judge(HELLO, 126, **self.D)["outcome"], "crash")

    def test_timeout_even_with_banner_and_suites(self):
        self.assertEqual(judge(HELLO, 124, **self.D)["outcome"], "timeout")
        self.assertEqual(judge(PASS, 124, expect_exit="debug", expect_suites=["fx"])["outcome"],
                         "timeout")

    def test_suites_with_exit_33_pass(self):
        r = judge(PASS, 0, child_exit=33, expect_exit="debug", expect_suites=["fx"])
        self.assertEqual(r["outcome"], "pass", r)

    def test_without_key_behaviour_unchanged(self):  # banner alone passes, no exit status needed
        self.assertEqual(judge(HELLO, 0, expect_banner="init: hello")["outcome"], "pass")

    def test_job_has_no_early_stop(self):
        case = types.SimpleNamespace(name="c", image=__file__, timeout=5, expect_suites=[],
                                     expect_banner="x", unresolved=[], **{"expect_exit": "debug"})
        argv = E.prepare_job(case)["argv"]
        for flag in ("--until-contains", "--until-count", "--watch"):
            self.assertNotIn(flag, argv)
        self.assertIn("--done-grace", argv)
        plain = types.SimpleNamespace(name="c", image=__file__, timeout=5, expect_suites=[],
                                      expect_banner="x", unresolved=[])
        self.assertIn("--until-contains", E.prepare_job(plain)["argv"])


class ControlMatrix(unittest.TestCase):
    def test_exit_35_with_marker_passes(self):
        r = judge(PANIC, 126, child_exit=35, **CTRL)
        self.assertEqual((r["outcome"], r["control"], r["underlying_outcome"]),
                         ("pass", "ok", "fail"), r)

    def test_marker_may_be_inside_ansi_noise(self):
        r = judge("\x1b[2Jx\x1b[0m" + PANIC.replace("userspace:", "user\x1b[1mspace:"),
                  126, child_exit=35, **CTRL)
        self.assertEqual(r["outcome"], "pass", r)

    def test_exit_35_without_marker_fails_wrong_reason(self):
        r = judge("AXIOVARN PANIC: something else\n", 126, child_exit=35, **CTRL)
        self.assertEqual(r["outcome"], "fail")
        self.assertTrue(r["control"].startswith("wrong_reason"), r)

    def test_underlying_pass_is_unexpected_pass(self):
        r = judge(PANIC, 0, child_exit=33, **CTRL)
        self.assertEqual((r["outcome"], r["control"], r["underlying_outcome"]),
                         ("fail", "unexpected_pass", "pass"), r)

    def test_timeout_stays_timeout(self):
        r = judge(PANIC, 124, **CTRL)
        self.assertEqual((r["outcome"], r["underlying_outcome"]), ("timeout", "timeout"), r)
        self.assertNotEqual(r["control"], "ok")

    def test_crash_without_exit_status_never_passes(self):
        r = judge(PANIC, 126, **CTRL)
        self.assertEqual(r["outcome"], "crash", r)

    def test_harness_error_stays_harness_error(self):
        r = judge(PANIC, 125, **CTRL)
        self.assertEqual(r["outcome"], "harness_error", r)

    def test_exit_other_than_35_is_wrong_reason(self):
        r = judge(PANIC, 126, child_exit=1, **CTRL)
        self.assertEqual(r["outcome"], "fail")
        self.assertTrue(r["control"].startswith("wrong_reason"), r)

    def test_guest_axv_fail_counts_as_real_failure(self):
        r = judge(FAIL + "boom marker " + MARK + "\n", 0, child_exit=33,
                  expect_result="fail", fail_marker=MARK, expect_suites=["fx"])
        self.assertEqual(r["outcome"], "pass", r)

    def test_missing_image_never_passes(self):
        case = types.SimpleNamespace(name="c", image="/nonexistent/x.iso", timeout=5,
                                     expect_suites=[], expect_banner=None, unresolved=[], **CTRL)
        r = E.prepare_job(case)
        self.assertEqual(r["outcome"], "harness_error", r)

    def test_control_without_marker_is_harness_error(self):
        case = types.SimpleNamespace(name="c", image=__file__, timeout=5, expect_suites=[],
                                     expect_banner=None, unresolved=[],
                                     expect_exit="debug", expect_result="fail", fail_marker=None)
        self.assertEqual(E.prepare_job(case)["outcome"], "harness_error")

    def test_exit_code_mapping(self):
        mk = lambda o: {"outcome": o}  # noqa: E731
        self.assertEqual(E.exit_code([mk("fail")]), 1)
        self.assertEqual(E.exit_code([mk("timeout")]), 2)
        self.assertEqual(E.exit_code([mk("harness_error")]), 3)


class FakeRunner(unittest.TestCase):
    """Real supervise.py + axv-test, a shell script standing in for run.sh."""

    def run_guest(self, body, *flags, timeout=20):
        with tempfile.TemporaryDirectory() as d:
            sh = os.path.join(d, "guest.sh")
            with open(sh, "w") as f:
                f.write("#!/bin/sh\n" + body.replace("@LOG@", "$AXV_SERIAL_LOG"))
            os.chmod(sh, 0o755)
            img = os.path.join(d, "x.img")
            open(img, "wb").close()
            env = dict(os.environ, AXV_RUN_SH=sh, AXV_BUILD=d)
            p = subprocess.run([sys.executable, os.path.join(HERE, "axv-test"), "--json",
                                "--image", img, "--name", "g", "--timeout", str(timeout), *flags],
                               env=env, capture_output=True, text=True)
            return p.returncode, json.loads(p.stdout)["cases"][0]

    CTL = ("--expect-exit", "debug", "--expect-result", "fail", "--fail-marker", MARK)

    def test_exit_35_with_marker_is_pass(self):
        rc, c = self.run_guest("printf 'AXIOVARN PANIC: userspace: /init not found in initramfs\\n' > @LOG@\nexit 35\n", *self.CTL)
        self.assertEqual((rc, c["outcome"], c["control"], c["underlying_outcome"]),
                         (0, "pass", "ok", "fail"), c)

    def test_exit_35_without_marker_is_fail(self):
        rc, c = self.run_guest("printf 'other panic\\n' > @LOG@\nexit 35\n", *self.CTL)
        self.assertEqual((rc, c["outcome"]), (1, "fail"), c)
        self.assertTrue(c["control"].startswith("wrong_reason"), c)

    def test_exit_33_is_unexpected_pass(self):
        rc, c = self.run_guest("printf 'AXIOVARN PANIC: userspace: /init not found\\n' > @LOG@\nexit 33\n", *self.CTL)
        self.assertEqual((rc, c["outcome"], c["control"]), (1, "fail", "unexpected_pass"), c)

    def test_hang_is_timeout(self):
        rc, c = self.run_guest("printf 'AXIOVARN PANIC: userspace: /init not found\\n' > @LOG@\nsleep 60\n",
                               *self.CTL, timeout=3)
        self.assertEqual((rc, c["outcome"]), (2, "timeout"), c)

    def test_runner_harness_failure_is_rc3(self):
        rc, c = self.run_guest("echo refused >&2\nexit 125\n", *self.CTL)
        self.assertEqual((rc, c["outcome"]), (3, "harness_error"), c)

    def test_expect_exit_debug_waits_for_exit_not_banner(self):
        rc, c = self.run_guest("printf 'init: hello\\n' > @LOG@\nsleep 2\nexit 33\n",
                               "--expect-banner", "init: hello", "--expect-exit", "debug")
        self.assertEqual((rc, c["outcome"]), (0, "pass"), c)

    def test_expect_exit_debug_banner_then_hang_is_timeout(self):
        rc, c = self.run_guest("printf 'init: hello\\n' > @LOG@\nsleep 60\n",
                               "--expect-banner", "init: hello", "--expect-exit", "debug", timeout=3)
        self.assertEqual((rc, c["outcome"]), (2, "timeout"), c)


@unittest.skipUnless(all(shutil.which(t) for t in ("qemu-system-x86_64", "as", "ld", "objcopy")),
                     "needs qemu-system-x86_64 and binutils")
class RealQemuFixtures(unittest.TestCase):
    """Boot-sector fixtures panic-exit (rc 35) and hello-exit (rc 33) on SeaBIOS/tcg."""

    @classmethod
    def setUpClass(cls):
        cls.d = tempfile.mkdtemp()
        subprocess.run([os.path.join(HERE, "fixtures", "build.sh"), cls.d], check=True,
                       capture_output=True)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.d, ignore_errors=True)

    def run_axv(self, image, *flags):
        env = dict(os.environ, AXV_BUILD=self.d, AXV_FIRMWARE="bios")
        p = subprocess.run([sys.executable, os.path.join(HERE, "axv-test"), "--json",
                            "--image", os.path.join(self.d, image), "--accel", "tcg",
                            "--timeout", "30", *flags], env=env, capture_output=True, text=True)
        return p.returncode, json.loads(p.stdout)["cases"][0]

    def test_negative_control_passes(self):
        rc, c = self.run_axv("panic-exit.img", "--expect-exit", "debug", "--expect-result",
                             "fail", "--fail-marker", MARK)
        self.assertEqual((rc, c["outcome"], c["control"], c["underlying_outcome"],
                          c["child_exit"]), (0, "pass", "ok", "fail", 35), c)

    def test_wrong_marker_fails(self):
        rc, c = self.run_axv("panic-exit.img", "--expect-exit", "debug", "--expect-result",
                             "fail", "--fail-marker", "no such text")
        self.assertEqual((rc, c["outcome"]), (1, "fail"), c)

    def test_hello_exit_33_passes(self):
        rc, c = self.run_axv("hello-exit.img", "--expect-exit", "debug",
                             "--expect-banner", "init: hello")
        self.assertEqual((rc, c["outcome"], c["child_exit"]), (0, "pass", 33), c)

    def test_hello_as_control_is_unexpected_pass(self):
        rc, c = self.run_axv("hello-exit.img", "--expect-exit", "debug", "--expect-result",
                             "fail", "--fail-marker", "init: hello")
        self.assertEqual((rc, c["outcome"], c["control"]), (1, "fail", "unexpected_pass"), c)


def _loader_has_keys():
    import axv_case
    return {"expect_exit", "expect_result", "fail_marker"} <= set(getattr(axv_case, "KEYS", ()))


@unittest.skipUnless(all(shutil.which(t) for t in ("qemu-system-x86_64", "as", "ld", "objcopy")),
                     "needs qemu-system-x86_64 and binutils")
@unittest.skipUnless(_loader_has_keys(), "axv_case.py does not know the control keys yet")
class FixtureCaseFiles(unittest.TestCase):
    """cases/fixtures/fixture-exit-debug.case and fixture-control.case, real QEMU."""

    def test_case_files_pass(self):
        out = os.path.join(HERE, "fixtures", "out")
        subprocess.run([os.path.join(HERE, "fixtures", "build.sh"), out], check=True,
                       capture_output=True)
        with tempfile.TemporaryDirectory() as d:
            cdir = os.path.join(HERE, "cases", "fixtures")
            p = subprocess.run([sys.executable, os.path.join(HERE, "axv-test"), "--json",
                                "--run-dir", d,
                                os.path.join(cdir, "fixture-exit-debug.case"),
                                os.path.join(cdir, "fixture-control.case")],
                               capture_output=True, text=True)
        cs = {c["name"]: c for c in json.loads(p.stdout)["cases"]}
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertEqual(cs["fixture-exit-debug"]["outcome"], "pass")
        self.assertEqual(cs["fixture-control"]["control"], "ok")
        self.assertEqual(cs["fixture-control"]["child_exit"], 35)


if __name__ == "__main__":
    unittest.main()
