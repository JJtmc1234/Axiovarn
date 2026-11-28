# SPDX-License-Identifier: MIT
"""Tests for flake_matrix.py. No QEMU: a fake AXV_RUN_SH stands in for run.sh."""
import json
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import flake_matrix as F  # noqa: E402

TOOL = os.path.join(HERE, "flake_matrix.py")

# Fake guest: UEFI + default irqchip "hangs" (escape codes only); everything else boots.
FAKE = """#!/bin/sh
echo "$AXV_FIRMWARE $AXV_ACCEL $AXV_SMP $AXV_MEMORY irq=${AXV_IRQCHIP:-unset}" >> "$FAKE_LOG"
if [ "$AXV_FIRMWARE" = uefi ] && [ "$AXV_IRQCHIP" = default ]; then
  printf '\\033[2J\\033[001;001H' > "$AXV_SERIAL_LOG"; sleep 30
fi
printf 'Axiovarn kernel booted\\n' > "$AXV_SERIAL_LOG"; sleep 30
"""


def dry(*a):
    return subprocess.run([sys.executable, TOOL, "--dry-run", "--allow-no-kvm", *a],
                          capture_output=True, text=True)


class Plan(unittest.TestCase):
    def test_full_plan_size(self):
        # per (fw, smp, ram) = 18 base: kvm default+split, tcg once => 3 runs/repeat
        plan = F.build_plan(F.ALL_FIRMWARE, F.ALL_ACCEL, F.ALL_SMP, F.ALL_RAM, F.ALL_IRQCHIP, 5)
        self.assertEqual(len(plan), 2 * 3 * 3 * 3 * 5)
        r = dry()
        self.assertEqual(r.returncode, 0)
        self.assertIn("270 runs = 54 cells", r.stdout)

    def test_subset_selection(self):
        plan = F.build_plan(["uefi"], ["kvm"], [1], ["256M"], ["default", "split"], 3)
        self.assertEqual(len(plan), 6)
        self.assertEqual({p["firmware"] for p in plan}, {"uefi"})
        plan = F.build_plan(["bios", "uefi"], ["tcg"], [2], ["1G"], ["split"], 2)
        self.assertEqual(len(plan), 4)  # tcg ignores irqchip
        self.assertEqual({p["irqchip"] for p in plan}, {"default"})
        self.assertEqual(F.build_plan(["uefi"], ["kvm"], [1], ["256M"], ["split"], 2)[0]["irqchip"], "split")

    def test_ab_interleave_and_alternation(self):
        plan = F.build_plan(["uefi"], ["kvm"], [1], ["256M"], ["default", "split"], 4)
        self.assertEqual([(p["repeat"], p["irqchip"]) for p in plan],
                         [(1, "default"), (1, "split"), (2, "split"), (2, "default"),
                          (3, "default"), (3, "split"), (4, "split"), (4, "default")])

    def test_cli_rejects_bad_values(self):
        self.assertNotEqual(dry("--smp", "3").returncode, 0)
        self.assertNotEqual(dry("--firmware", "efi").returncode, 0)
        self.assertNotEqual(dry("--repeats", "0").returncode, 0)

    def test_derive_case_overrides_keys(self):
        base = "# c\nname=x\nimage=${AXV_ISO}\ntimeout=60\nexpect_banner=B\nfirmware=uefi\nmemory=256M\nsmp=1\naccel=auto\n"
        item = {"firmware": "bios", "accel": "tcg", "smp": 4, "ram": "1G", "irqchip": "default", "repeat": 1}
        out = F.derive_case(base, item, 9, "flake")
        for line in ("name=flake", "firmware=bios", "accel=tcg", "memory=1G", "smp=4", "timeout=9",
                     "image=${AXV_ISO}", "expect_banner=B"):
            self.assertIn(line + "\n", out)
        self.assertNotIn("firmware=uefi", out)

    def test_parse_size(self):
        self.assertEqual(F.parse_size("2G"), 2 << 30)
        self.assertEqual(F.parse_size("500M"), 500 << 20)

    def test_refuses_without_iso(self):
        env = {k: v for k, v in os.environ.items() if k != "AXV_ISO"}
        r = subprocess.run([sys.executable, TOOL, "--allow-no-kvm", "--accel", "tcg"], env=env,
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 2)
        self.assertIn("AXV_ISO", r.stderr)


class EndToEnd(unittest.TestCase):
    def run_matrix(self, *extra, tmpd):
        iso = os.path.join(tmpd, "t.iso")
        with open(iso, "wb") as f:
            f.write(b"x")
        sh = os.path.join(tmpd, "fake.sh")
        with open(sh, "w") as f:
            f.write(FAKE)
        os.chmod(sh, 0o755)
        out = os.path.join(tmpd, "out")
        env = dict(os.environ, AXV_RUN_SH=sh, AXV_ISO=iso, AXV_BUILD=tmpd,
                   FAKE_LOG=os.path.join(tmpd, "calls.log"))
        r = subprocess.run([sys.executable, TOOL, "--allow-no-kvm", "--out", out, "--timeout", "3",
                            *extra], env=env, capture_output=True, text=True, timeout=120)
        with open(os.path.join(out, "results.jsonl")) as f:
            lines = [json.loads(x) for x in f]
        return r, out, lines, env

    def test_e2e_ab_with_fake_runner(self):
        with tempfile.TemporaryDirectory(dir=os.path.expanduser("~/.cache")) as d:
            r, out, lines, env = self.run_matrix("--firmware", "uefi", "--accel", "kvm", "--smp", "1",
                                                 "--ram", "256M", "--repeats", "2", tmpd=d)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual([x["type"] for x in lines], ["meta"] + ["run"] * 4 + ["end"])
            self.assertEqual(lines[0]["schema"], 1)
            self.assertEqual(lines[0]["iso_sha256"], __import__("hashlib").sha256(b"x").hexdigest())
            self.assertEqual(lines[-1], {"schema": 1, "type": "end", "runs": 4, "stopped": "done"})
            runs = lines[1:-1]
            for x in runs:
                self.assertEqual(x["schema"], 1)
                self.assertEqual(set(x["cell"]), {"firmware", "accel", "smp", "ram", "irqchip"})
                self.assertIn(x["outcome"], ("pass", "fail", "timeout", "crash", "harness_error"))
                self.assertIsInstance(x["rc"], int)
                self.assertIsInstance(x["elapsed_s"], float)
                self.assertIsInstance(x["suspected_firmware_hang"], bool)
            by = {(x["repeat"], x["cell"]["irqchip"]): x for x in runs}
            for rep in (1, 2):
                good, bad = by[(rep, "split")], by[(rep, "default")]
                self.assertEqual((good["outcome"], good["rc"], good["run_dir"]), ("pass", 0, None))
                self.assertEqual((bad["outcome"], bad["rc"], bad["suspected_firmware_hang"]),
                                 ("timeout", 2, True))
                self.assertTrue(os.path.isdir(bad["run_dir"]))      # failing runs kept
            self.assertEqual([x["seq"] for x in runs], [1, 2, 3, 4])
            # sequential + env wiring: the fake saw the irqchip variants in A/B order
            with open(os.path.join(d, "calls.log")) as f:
                calls = f.read().splitlines()
            self.assertEqual([c.split("irq=")[1] for c in calls], ["default", "split", "split", "default"])
            # passing run dirs are deleted
            self.assertFalse(any(os.path.isdir(x["run_dir"] or "/nonexistent") and x["outcome"] == "pass"
                                 for x in runs))

    def test_max_runs_cap(self):
        with tempfile.TemporaryDirectory(dir=os.path.expanduser("~/.cache")) as d:
            r, out, lines, _ = self.run_matrix("--firmware", "bios", "--accel", "tcg", "--smp", "1",
                                               "--ram", "256M", "--repeats", "5", "--max-runs", "2", tmpd=d)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(lines[-1], {"schema": 1, "type": "end", "runs": 2, "stopped": "max_runs"})
            self.assertEqual(sum(1 for x in lines if x["type"] == "run"), 2)

    def test_max_disk_cap(self):
        with tempfile.TemporaryDirectory(dir=os.path.expanduser("~/.cache")) as d:
            r, out, lines, _ = self.run_matrix("--firmware", "uefi", "--accel", "kvm", "--smp", "1",
                                               "--ram", "256M", "--irqchip", "default", "--repeats", "5",
                                               "--max-disk", "1", tmpd=d)
            self.assertEqual(lines[-1]["stopped"], "max_disk", lines[-1])
            self.assertEqual(lines[-1]["runs"], 1)  # the first kept (failing) run exceeds 1 byte


if __name__ == "__main__":
    unittest.main()
