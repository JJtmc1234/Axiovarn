# SPDX-License-Identifier: MIT
"""Real-QEMU check of the shipped fixture case (L08-W04).

Runs cases/fixtures/fixture-pass.case through axv-test and asserts PASS, rc 0.
Skipped (with the reason printed) only if qemu-system-x86_64 or the built
fixtures/out/pass.img is missing. Build the image with fixtures/build.sh.
Run output goes under ~/.cache/axiovarn/case-test-*, removed afterwards.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
CASE = os.path.join(HERE, "cases", "fixtures", "fixture-pass.case")
IMAGE = os.path.join(HERE, "fixtures", "out", "pass.img")


def skip_reason():
    if not shutil.which("qemu-system-x86_64"):
        return "qemu-system-x86_64 not found in PATH"
    if not os.path.exists(IMAGE):
        return f"{IMAGE} missing; build it with tests/boot/fixtures/build.sh"
    return None


class FixtureCaseRealQemu(unittest.TestCase):
    def test_fixture_pass_passes(self):
        why = skip_reason()
        if why:
            print(f"SKIP test_fixture_pass_passes: {why}", file=sys.stderr)
            self.skipTest(why)
        base = os.path.join(os.environ.get("XDG_CACHE_HOME") or os.path.expanduser("~/.cache"), "axiovarn")
        os.makedirs(base, exist_ok=True)
        run_base = tempfile.mkdtemp(prefix="case-test-", dir=base)
        try:
            p = subprocess.run(
                [os.path.join(HERE, "axv-test"), "--json", "--run-dir", run_base, CASE],
                capture_output=True, text=True, timeout=120)
            self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
            report = json.loads(p.stdout)
            self.assertTrue(report["ok"], p.stdout)
            self.assertEqual(len(report["cases"]), 1)
            self.assertEqual(report["cases"][0]["name"], "fixture-pass")
            self.assertEqual(report["cases"][0]["outcome"], "pass", p.stdout)
        finally:
            shutil.rmtree(run_base, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
