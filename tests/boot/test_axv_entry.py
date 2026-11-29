# SPDX-License-Identifier: MIT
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


def judge(log, rc, child_exit=None, **kw):
    attrs = dict(name="c", timeout=5, expect_suites=["fx"], expect_banner=None)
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


class T(unittest.TestCase):
    def test_pass(self):
        self.assertEqual(judge(PASS, 0)["outcome"], "pass")

    def test_exit_fail_rc35_is_fail(self):  # exit-fail fixture
        self.assertEqual(judge(FAIL, 126, child_exit=35)["outcome"], "fail")

    def test_pass_log_but_debug_exit_fail_is_not_pass(self):  # L01 false-pass defect
        r = judge(PASS, 126, child_exit=35)
        self.assertEqual(r["outcome"], "fail", r)
        self.assertIn("35", r["reason"])

    def test_pass_log_rc126_without_exit_info_is_crash(self):
        self.assertEqual(judge(PASS, 126)["outcome"], "crash")

    def test_missing_end_timeout(self):
        self.assertEqual(judge(PART, 124)["outcome"], "timeout")

    def test_crash_without_end(self):
        self.assertEqual(judge(PART, 126, child_exit=1)["outcome"], "crash")

    def test_complete_but_killed_has_note(self):
        r = judge(PASS, 124)
        self.assertEqual((r["outcome"], r["note"]), ("pass", "completed_before_timeout_kill"))

    def test_banner_smoke_reason_and_bad_exit(self):
        kw = dict(expect_suites=[], expect_banner="Axiovarn kernel booted")
        r = judge("Axiovarn kernel booted\n", 0, **kw)
        self.assertEqual((r["outcome"], r["reason"]), ("pass", "banner-only smoke: banner seen"))
        self.assertEqual(judge("Axiovarn kernel booted\n", 126, child_exit=35, **kw)["outcome"], "fail")

    def test_banner_only_ignores_truncated_suite(self):  # L02-W15 race
        log = ("Axiovarn kernel booted\nAXV-TEST BEGIN boot\nAXV-TEST PASS boot.a\nAXV-TEST PA")
        kw = dict(expect_suites=[], expect_banner="Axiovarn kernel booted")
        for rc in (0, 124):
            r = judge(log, rc, **kw)
            self.assertEqual(r["outcome"], "pass", r)
        self.assertEqual(r["suites"], {})

    def test_suspected_firmware_hang_flag(self):
        esc = "\x1b[2J\x1b[001;001H\x1b[=3h" * 3      # 113-ish bytes of escapes only
        kw = dict(expect_suites=[], expect_banner="Axiovarn kernel booted", firmware="uefi")
        r = judge(esc, 124, **kw)
        self.assertEqual((r["outcome"], r["note"]), ("timeout", "suspected_firmware_hang"))
        self.assertIn("suspected_firmware_hang", E.text_report([r]))
        # Limine text present: not flagged
        self.assertIsNone(judge(esc + "limine: Loading kernel\n", 124, **kw)["note"])
        # banner seen is not a timeout at all
        self.assertEqual(judge(esc + "Axiovarn kernel booted\n", 124, **kw)["note"],
                         "completed_before_timeout_kill")
        # BIOS: not flagged
        r = judge(esc, 124, **dict(kw, firmware="bios"))
        self.assertEqual((r["outcome"], r["note"]), ("timeout", None))
        # plenty of non-Limine text (>= 200 bytes): not flagged
        self.assertIsNone(judge("x" * 300, 124, **kw)["note"])

    def test_suspected_firmware_hang_reports_rip(self):
        case = types.SimpleNamespace(firmware="uefi", expect_banner="b")
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, "regs.txt"), "w") as f:
                f.write("CPU#0\nRAX=1 RIP=000000000ef57a03 RFL=00000293\n")
            self.assertEqual(E.suspected_firmware_hang(case, "", d),
                             "suspected_firmware_hang rip=0xef57a03")

    # Shapes of the five real hangs: BdsDxe/Limine text of 330..2400 B, RIP in OVMF, HLT=0.
    BDS = "BdsDxe: loading Boot0002 \"UEFI Limine\"\nBdsDxe: starting Boot0002 \"UEFI Limine\"\n"
    LIMINE = "limine: Loading executable `boot():/boot/kernel`...\n"

    def hang(self, serial, rip_lines, rc=124, firmware="uefi", banner="Axiovarn kernel booted"):
        case = types.SimpleNamespace(name="c", timeout=5, expect_suites=[], expect_banner=banner,
                                     firmware=firmware)
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, "serial.log"), "w") as f:
                f.write(serial)
            if rip_lines is not None:
                with open(os.path.join(d, "regs.txt"), "w") as f:
                    f.write("".join("=== cpu %d ===\n\nCPU#%d\nRIP=%s RFL=00000246 [---Z-P-] "
                                    "CPL=0 II=0 A20=1 SMM=0 HLT=0\n" % (i, i, r)
                                    for i, r in enumerate(rip_lines)))
            jr = types.SimpleNamespace(returncode=rc, run_dir=d, start=0, end=1, error="")
            return E.judge_case(case, jr, axv_parse.parse)

    def test_firmware_hang_rip_rule_catches_real_shapes(self):
        for serial in (self.BDS * 2, self.BDS * 2 + self.LIMINE * 20, "x" * 2400):
            for rip in ("000000000ef57a03", "000000000ef24a03", "000000000ef2482d",
                        "000000000ef5782d"):
                r = self.hang(serial, [rip])
                self.assertEqual((r["outcome"], r["note"]),
                                 ("timeout", "suspected_firmware_hang rip=0x" + rip.lstrip("0")), r)

    def test_firmware_hang_multi_cpu_all_in_firmware(self):
        r = self.hang(self.BDS, ["000000000ef24a03", "000000000ef2482d"])
        self.assertEqual(r["note"], "suspected_firmware_hang rip=0xef24a03")

    def test_kernel_higher_half_rip_is_not_firmware_hang(self):
        for rips in (["ffffffff80101234"], ["000000000ef24a03", "ffff800000012345"]):
            r = self.hang(self.BDS + self.LIMINE, rips)
            self.assertEqual((r["outcome"], r["note"]), ("timeout", None), r)

    def test_firmware_hang_rule_negatives(self):
        fw = ["000000000ef57a03"]
        self.assertIsNone(self.hang(self.BDS, fw, firmware="bios")["note"])       # BIOS
        self.assertIsNone(self.hang(self.BDS + "AXV-TEST BEGIN boot\n", fw)["note"])  # guest ran
        self.assertEqual(self.hang(self.BDS + "Axiovarn kernel booted\n", fw)["outcome"], "pass")
        # rc 126 / 0 are never relabelled as hangs
        self.assertIsNone(self.hang(self.BDS, fw, rc=126)["note"])

    def test_firmware_hang_fallback_without_regs(self):
        self.assertEqual(self.hang("", None)["note"], "suspected_firmware_hang")
        self.assertIsNone(self.hang(self.BDS * 4 + "x" * 300, None)["note"])

    def test_no_expectations_is_harness_error(self):
        case = types.SimpleNamespace(name="c", timeout=5, expect_suites=[], expect_banner=None,
                                     image="x", accel="auto", memory="256M", smp=1)
        self.assertEqual(E.prepare_job(case)["outcome"], "harness_error")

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

    def test_banner_only_with_ansi(self):
        log = "\x1b[2J\x1b[1;1H\x1b[32mAxiovarn kernel\x1b[0m booted\r\n"
        r = judge(log, 0, expect_suites=[], expect_banner="Axiovarn kernel booted")
        self.assertEqual(r["outcome"], "pass", r)

    def test_banner_missing_is_timeout_when_killed(self):
        r = judge("hello\n", 124, expect_suites=[], expect_banner="Axiovarn kernel booted")
        self.assertEqual(r["outcome"], "timeout")

    def test_banner_found_but_killed_has_note(self):
        r = judge("Axiovarn kernel booted\n", 124, expect_suites=[],
                  expect_banner="Axiovarn kernel booted")
        self.assertEqual((r["outcome"], r["note"]), ("pass", "completed_before_timeout_kill"))


class EndToEnd(unittest.TestCase):
    """Real supervise.py + axv-test with a fake guest that prints ESC + banner, then idles."""

    def run_guest(self, script, banner, timeout, suites=()):
        import json
        import subprocess
        import sys
        import time
        with tempfile.TemporaryDirectory() as d:
            sh = os.path.join(d, "guest.sh")
            with open(sh, "w") as f:
                f.write(script.replace("@LOG@", "$AXV_SERIAL_LOG"))
            img = os.path.join(d, "x.img")
            open(img, "wb").close()
            os.chmod(sh, 0o755)
            env = dict(os.environ, AXV_RUN_SH=sh, AXV_BUILD=d)
            t0 = time.monotonic()
            p = subprocess.run([sys.executable, os.path.join(HERE, "axv-test"), "--json",
                                "--image", img, "--name", "g", "--timeout", str(timeout),
                                ] + (["--expect-banner", banner] if banner else [])
                               + [a for s in suites for a in ("--expect-suite", s)], env=env,
                               capture_output=True, text=True)
            return p.returncode, json.loads(p.stdout)["cases"][0], time.monotonic() - t0

    def test_banner_stops_run_early(self):
        rc, c, dt = self.run_guest(
            "#!/bin/sh\nprintf '\\033[2J\\033[1;1HAxiovarn kernel booted\\r\\n' > @LOG@\nsleep 60\n",
            "Axiovarn kernel booted", 30)
        self.assertEqual((rc, c["outcome"]), (0, "pass"), c)
        self.assertLess(dt, 15)

    CUT_END = ("#!/bin/sh\nprintf '\\033[2J\\033[1;1HAxiovarn kernel booted\\r\\n"
               "AXV-TEST BEGIN boot\\nAXV-TEST PASS boot.a\\nAXV-TEST END boot pass=7 fa' > @LOG@\n"
               "sleep 60\n")
    CUT_BEGIN = ("#!/bin/sh\nprintf 'Axiovarn kernel booted\\nAXV-TEST BEGIN boot\\nAXV-TEST PA' > @LOG@\n"
                 "sleep 60\n")

    def test_banner_only_ignores_cut_end(self):  # deterministic L02-W15 race
        for script in (self.CUT_END, self.CUT_BEGIN):
            rc, c, _ = self.run_guest(script, "Axiovarn kernel booted", 20)
            self.assertEqual((rc, c["outcome"]), (0, "pass"), c)
            self.assertEqual(c["suites"], {})

    def test_same_cut_log_with_expect_suite_never_passes(self):
        for script in (self.CUT_END, self.CUT_BEGIN):
            rc, c, _ = self.run_guest(script, None, 3, suites=("boot",))
            self.assertEqual((rc, c["outcome"]), (2, "timeout"), c)  # END incomplete

    def test_pass_then_debug_exit_fail_is_fail(self):  # done-grace race
        rc, c, _ = self.run_guest(
            "#!/bin/sh\nprintf 'AXV-TEST BEGIN fx\\nAXV-TEST PASS fx.a\\n"
            "AXV-TEST END fx pass=1 fail=0 skip=0\\n' > @LOG@\nsleep 0.5\nexit 35\n",
            None, 20, suites=("fx",))
        self.assertEqual((rc, c["outcome"]), (1, "fail"), c)
        self.assertIn("35", c["reason"])

    def test_e2e_uefi_escape_only_guest_is_flagged_not_passed(self):
        esc = "\\033[2J\\033[001;001H\\033[=3h\\033[2J\\033[8;042;160t"
        rc, c, _ = self.run_guest("#!/bin/sh\nprintf '%s' '" + esc + "' > @LOG@\nsleep 60\n",
                                  "Axiovarn kernel booted", 3)
        self.assertEqual((rc, c["outcome"], c["note"]), (2, "timeout", "suspected_firmware_hang"), c)

    def test_no_banner_times_out(self):
        rc, c, _ = self.run_guest("#!/bin/sh\necho nothing > @LOG@\nsleep 60\n",
                                  "Axiovarn kernel booted", 2)
        self.assertEqual((rc, c["outcome"]), (2, "timeout"), c)

    def test_unusable_run_dir_is_exit_3_not_1(self):
        import subprocess
        import sys
        with tempfile.NamedTemporaryFile(suffix=".img") as img:
            p = subprocess.run([sys.executable, os.path.join(HERE, "axv-test"), "--run-dir",
                                "/proc/self", "--image", img.name, "--expect-banner", "b"],
                               capture_output=True, text=True)
        self.assertEqual(p.returncode, 3, p.stderr)
        self.assertIn("harness error", p.stderr)
        self.assertNotIn("Traceback", p.stderr)

    def test_override_warns_loudly(self):
        import subprocess
        import sys
        with tempfile.TemporaryDirectory() as d:
            img = os.path.join(d, "x.img")
            open(img, "wb").close()
            p = subprocess.run([sys.executable, os.path.join(HERE, "axv-test"), "--image", img,
                                "--expect-banner", "b", "--timeout", "1"],
                               env=dict(os.environ, AXV_RUN_SH="/bin/true", AXV_BUILD=d),
                               capture_output=True, text=True)
        self.assertIn("BYPASSES guard.py", p.stderr)
        self.assertEqual(p.returncode, 1, p.stdout)  # the /bin/true stub prints no banner: the case FAILs

    def test_missing_image_is_harness_error_with_hint(self):
        case = types.SimpleNamespace(name="c", timeout=5, expect_suites=[], expect_banner="b",
                                     image="/nonexistent/axiovarn.iso", accel="auto",
                                     memory="256M", smp=1)
        r = E.prepare_job(case)
        self.assertEqual(r["outcome"], "harness_error")
        self.assertIn("not found", r["reason"])


class NoLeak(unittest.TestCase):
    """After a TIMEOUT verdict no qemu may still reference the run dir (real QEMU, hang fixture)."""

    def test_hang_fixture_leaves_no_qemu(self):
        import json
        import shutil
        import subprocess
        import sys
        if not (shutil.which("qemu-system-x86_64") and shutil.which("as")
                and shutil.which("ld") and shutil.which("objcopy")):
            self.skipTest("needs qemu-system-x86_64 and binutils")
        with tempfile.TemporaryDirectory() as d:
            subprocess.run([os.path.join(HERE, "fixtures", "build.sh"), d], check=True,
                           capture_output=True)
            env = dict(os.environ, AXV_BUILD=d, AXV_FIRMWARE="bios")
            p = subprocess.run([sys.executable, os.path.join(HERE, "axv-test"), "--json",
                                "--image", os.path.join(d, "hang.img"), "--accel", "tcg",
                                "--expect-suite", "fx", "--timeout", "3"],
                               env=env, capture_output=True, text=True)
            c = json.loads(p.stdout)["cases"][0]
            self.assertEqual((p.returncode, c["outcome"]), (2, "timeout"), p.stderr)
            ps = subprocess.run(["pgrep", "-af", "qemu"], capture_output=True, text=True).stdout
            left = [ln for ln in ps.splitlines() if c["run_dir"] in ln or d in ln]
            self.assertEqual(left, [], "leaked qemu: %s" % left)


if __name__ == "__main__":
    unittest.main()
