#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""End-to-end host test (T038 stage 1): mkimage build -> W05 verifyimage PASS. HOST-TESTED ONLY, no QEMU,
no boot. Image FILES in a private scratch dir only. Missing tools or modules FAIL, never skip.

Needs W04 imgguard.py, W02 espdeploy.py, W03 rootfs_placeholder.py + detect.py, W05 verifyimage.py,
sgdisk, mtools and limine. They are on other branches until integration, so point
AXIOVARN_TOOLS_DIR at a directory that holds all of them (default: this repo's tools/installer).
The kernel is a FAKE file with an ELF magic, so this proves the image layout and ESP contents,
not that anything boots.
"""
import json, os, shutil, subprocess, sys, tempfile, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.abspath(os.environ.get("AXIOVARN_TOOLS_DIR") or os.path.join(HERE, "..", "..", "..", "tools", "installer"))
BASE = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
MKIMAGE = os.path.join(TOOLS, "mkimage.py")
VERIFY = os.path.join(TOOLS, "verifyimage.py")
GUID = "11111111-2222-3333-4444-555555555555"
MIB = 1024 * 1024
ENV = dict(os.environ, PYTHONDONTWRITEBYTECODE="1")


class E2E(unittest.TestCase):
    def setUp(self):
        os.makedirs(BASE, exist_ok=True)
        self.d = tempfile.mkdtemp(dir=BASE, prefix="mkimage-e2e.")
        self.addCleanup(shutil.rmtree, self.d, True)
        self.kernel = os.path.join(self.d, "kernel.elf")
        with open(self.kernel, "xb") as f:
            f.write(b"\x7fELF\x02\x01\x01" + bytes(4096))
        self.conf = os.path.join(self.d, "limine.conf")
        with open(self.conf, "x") as f:
            f.write("timeout: 0\n\n/Axiovarn\n    protocol: limine\n    path: boot():/boot/kernel.elf\n")

    def run_tool(self, script, *args):
        return subprocess.run([sys.executable, script] + list(args), capture_output=True, text=True, env=ENV, timeout=300)

    def build(self, name, esp_mib):
        img = os.path.join(self.d, name)
        r = self.run_tool(MKIMAGE, "build", img, "--kernel", self.kernel, "--limine-conf", self.conf,
                          "--esp-mib", str(esp_mib), "--root-mib", "8", "--disk-guid", GUID)
        return img, r

    def test_modules_present(self):
        for m in ("imgguard.py", "espdeploy.py", "rootfs_placeholder.py", "verifyimage.py", "detect.py"):
            self.assertTrue(os.path.isfile(os.path.join(TOOLS, m)), "missing %s in %s" % (m, TOOLS))
        for t in ("sgdisk", "mformat", "mcopy", "mdir", "limine"):
            self.assertIsNotNone(shutil.which(t), "tool %s missing" % t)

    def test_build_at_esp_floor_34_passes_verify(self):
        img, r = self.build("floor.img", 34)
        self.assertEqual(r.returncode, 0, r.stderr)
        v = self.run_tool(VERIFY, img)
        self.assertEqual(v.returncode, 0, v.stdout + v.stderr)
        self.assertIn("PASS", v.stdout)

    def test_build_default_small_esp_40_passes_verify(self):
        img, r = self.build("e40.img", 40)
        self.assertEqual(r.returncode, 0, r.stderr)
        v = self.run_tool(VERIFY, img, "--json")
        self.assertEqual(v.returncode, 0, v.stdout + v.stderr)

    def test_33_mib_esp_is_refused_and_creates_nothing(self):
        img, r = self.build("e33.img", 33)
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertFalse(os.path.exists(img))

    def test_negative_control_corrupt_esp_fails_verify(self):
        img, r = self.build("bad.img", 34)
        self.assertEqual(r.returncode, 0, r.stderr)
        # ESP starts at 2 MiB (p1 BIOSBOOT 1 MiB at 1 MiB). Wipe its FAT boot sector and tables.
        with open(img, "r+b") as f:
            f.seek(2 * MIB)
            f.write(bytes(64 * 1024))
        v = self.run_tool(VERIFY, img)
        self.assertEqual(v.returncode, 1, v.stdout + v.stderr)
        self.assertNotIn("PASS", v.stdout.replace("FAIL", ""))


if __name__ == "__main__":
    unittest.main()
