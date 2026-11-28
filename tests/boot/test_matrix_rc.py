"""matrix.sh must FAIL a cell whose QEMU status is not 124 even if the banner was printed
(a triple fault or crash after the banner exits 0 under -no-reboot). Uses a fake QEMU that
writes a banner and exits with $FAKE_RC; no real VM, no disk. Work dirs live under ~/.cache."""
import os
import stat
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
MATRIX = os.path.join(HERE, "matrix.sh")
FAKE = """#!/usr/bin/env bash
# fake qemu: find the serial file, print what a healthy kernel prints, exit with $FAKE_RC
for a in "$@"; do case $a in file:*) f=${a#file:} ;; if=pflash*) uefi=1 ;; esac; done
fw=BIOS; [ -n "${uefi:-}" ] && fw=UEFI64
{ echo "Axiovarn firmware: $fw"; echo "Axiovarn kernel booted"; } > "$f"
exit "${FAKE_RC:-124}"
"""


class MatrixRc(unittest.TestCase):
    def run_matrix(self, rc):
        base = os.path.expanduser("~/.cache/axiovarn")
        os.makedirs(base, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=base, prefix="matrix-rc-test.") as d:
            fake = os.path.join(d, "fakeqemu")
            with open(fake, "w") as f:
                f.write(FAKE)
            os.chmod(fake, os.stat(fake).st_mode | stat.S_IXUSR)
            iso = os.path.join(d, "x.iso")
            open(iso, "w").close()
            env = dict(os.environ, QEMU=fake, ISO=iso, OVMF_CODE=iso, OVMF_VARS=iso,
                       OUTDIR=os.path.join(d, "out"), TIMEOUT="5", FAKE_RC=str(rc))
            return subprocess.run(["bash", MATRIX], env=env, capture_output=True, text=True, timeout=120)

    def test_timeout_kill_is_the_only_pass(self):
        r = self.run_matrix(124)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("PASS", r.stdout)
        self.assertNotIn("FAIL", r.stdout)

    def test_banner_then_exit_0_fails(self):
        r = self.run_matrix(0)
        self.assertEqual(r.returncode, 1, r.stdout)
        self.assertIn("FAIL", r.stdout)
        self.assertIn("qemu rc=0", r.stdout)

    def test_other_statuses_fail(self):
        for rc in (1, 35, 137):
            with self.subTest(rc=rc):
                r = self.run_matrix(rc)
                self.assertEqual(r.returncode, 1, r.stdout)


if __name__ == "__main__":
    unittest.main()
