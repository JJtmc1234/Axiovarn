# SPDX-License-Identifier: MIT
"""Tests for tests/boot/include/axv_test.h (L08-W12).

The header's default output is x86 port I/O, which faults in userspace, so:
  * a hosted build without AXV_TEST_PUTC must fail to COMPILE (#error);
    this test never runs that variant's binary (there is none);
  * the hosted build with AXV_TEST_PUTC=putchar may run and is checked;
  * the freestanding build must compile (compile only, never run on the host).
"""
import os
import shutil
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.realpath(__file__))
EXAMPLE = os.path.join(HERE, "examples", "axv_test_example.c")
CC = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
PUTC = "-DAXV_TEST_PUTC(c)=putchar(c)"


def cc(args, out=None):
    cmd = [CC, "-Wall", "-Wextra", "-Werror"] + args + [EXAMPLE]
    if out:
        cmd += ["-o", out]
    return subprocess.run(cmd, capture_output=True, text=True)


@unittest.skipIf(CC is None, "no C compiler")
class AxvTestHeader(unittest.TestCase):
    def test_hosted_without_putc_is_compile_error(self):
        with tempfile.TemporaryDirectory() as d:
            out = os.path.join(d, "ex")
            r = cc(["-DAXV_EXAMPLE_HOST"], out)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("host build needs -DAXV_TEST_PUTC=putchar", r.stderr)
            self.assertFalse(os.path.exists(out), "no binary may be produced")

    def test_hosted_with_putc_runs_and_passes(self):
        with tempfile.TemporaryDirectory() as d:
            out = os.path.join(d, "ex")
            r = cc(["-DAXV_EXAMPLE_HOST", PUTC], out)
            self.assertEqual(r.returncode, 0, r.stderr)
            run = subprocess.run([out], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0)
            self.assertIn("AXV-TEST BEGIN example\n", run.stdout)
            self.assertIn("AXV-TEST END example pass=2 fail=0 skip=1\n", run.stdout)

    def test_hosted_fail_variant_exits_1(self):
        with tempfile.TemporaryDirectory() as d:
            out = os.path.join(d, "ex")
            r = cc(["-DAXV_EXAMPLE_HOST", "-DAXV_EXAMPLE_FAIL", PUTC], out)
            self.assertEqual(r.returncode, 0, r.stderr)
            run = subprocess.run([out], capture_output=True, text=True)
            self.assertEqual(run.returncode, 1)
            self.assertIn("AXV-TEST FAIL example.deliberate", run.stdout)

    def test_freestanding_compiles_compile_only(self):
        with tempfile.TemporaryDirectory() as d:
            r = cc(["-ffreestanding", "-fno-stack-protector", "-fno-pie", "-c"],
                   os.path.join(d, "ex.o"))
            self.assertEqual(r.returncode, 0, r.stderr)


if __name__ == "__main__":
    unittest.main()
