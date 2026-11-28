# SPDX-License-Identifier: MIT
"""Unit tests for run.sh command-line building (all use --dry-run, no QEMU is started)."""
import os
import shutil
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
RUN = os.path.join(HERE, "run.sh")


class RunShDryRun(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="axv-test-runsh.", dir=os.path.expanduser("~/.cache"))
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.img = os.path.join(self.tmp, "boot.img")
        with open(self.img, "wb") as f:
            f.write(b"\0" * 510 + b"\x55\xaa")
        self.iso = os.path.join(self.tmp, "x.iso")
        with open(self.iso, "wb") as f:
            f.write(b"\0" * 2048)
        self.env = dict(os.environ, AXV_RUN_DIR=os.path.join(self.tmp, "run"))
        for k in ("AXV_IMAGE", "AXV_FIRMWARE", "AXV_CPU"):
            self.env.pop(k, None)

    def run_sh(self, *args):
        return subprocess.run(["bash", RUN, "--dry-run", *args], env=self.env,
                              capture_output=True, text=True)

    def test_device_virtio_blk_argv(self):
        r = self.run_sh("--disk", self.img, "--firmware", "bios", "--device", "virtio-blk")
        self.assertEqual(r.returncode, 0, r.stderr)
        r.stdout = r.stdout.replace("\\", "")  # printf %q escapes commas
        run = os.path.join(self.tmp, "run")
        self.assertIn(f"-drive if=none,id=vd0,file={run}/vd0.img,format=raw,snapshot=on", r.stdout)
        self.assertIn("-device virtio-blk-pci,drive=vd0", r.stdout)
        st = os.stat(os.path.join(run, "vd0.img"))
        self.assertEqual(st.st_size, 8 * 1024 * 1024)
        self.assertNotIn("/tmp/", r.stdout)

    def test_device_repeated_gets_distinct_images(self):
        r = self.run_sh("--disk", self.img, "--firmware", "bios", "--device", "virtio-blk", "--device", "virtio-blk")
        self.assertEqual(r.returncode, 0, r.stderr)
        r.stdout = r.stdout.replace("\\", "")
        for n in ("vd0", "vd1"):
            self.assertIn(f"id={n},file=", r.stdout)
            self.assertIn(f"drive={n}", r.stdout)

    def test_device_unknown_lists_allowed(self):
        r = self.run_sh("--disk", self.img, "--firmware", "bios", "--device", "nvme")
        self.assertEqual(r.returncode, 125)
        self.assertIn("unknown --device 'nvme'", r.stderr)
        self.assertIn("allowed: virtio-blk", r.stderr)

    def test_no_device_no_extra_drive(self):
        r = self.run_sh("--disk", self.img, "--firmware", "bios")
        self.assertNotIn("virtio-blk", r.stdout)
        self.assertNotIn("snapshot=on", r.stdout)

    def test_uefi_refuses_bios_boot_sector(self):
        r = self.run_sh("--disk", self.img)  # default firmware is uefi
        self.assertEqual(r.returncode, 125)
        self.assertIn("BIOS boot sector images need --firmware bios", r.stderr)
        self.assertNotIn("ide-hd", r.stdout)

    def test_uefi_refuses_img_via_env(self):
        self.env["AXV_IMAGE"] = self.img
        r = self.run_sh()
        self.assertEqual(r.returncode, 125)
        self.assertIn("--firmware bios", r.stderr)

    def test_bios_boots_img_as_readonly_floppy_without_pflash(self):
        r = self.run_sh("--disk", self.img, "--firmware", "bios")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("readonly=on", r.stdout)
        self.assertIn("if=floppy", r.stdout)
        self.assertNotIn("pflash", r.stdout)

    def test_uefi_iso_is_readonly_cdrom_with_pflash(self):
        r = self.run_sh("--iso", self.iso)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("media=cdrom", r.stdout)
        self.assertIn("pflash", r.stdout)

    def test_device_path_refused(self):
        r = self.run_sh("--iso", "/dev/null")
        self.assertEqual(r.returncode, 125)

    def test_cpu_option(self):
        r = self.run_sh("--iso", self.iso, "--cpu", "qemu64")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("-cpu qemu64", r.stdout)

    @unittest.skipUnless(os.access("/dev/kvm", os.W_OK), "needs usable /dev/kvm")
    def test_kvm_defaults_to_split_irqchip_and_says_so(self):
        r = self.run_sh("--iso", self.iso, "--accel", "kvm")  # guard.py runs inside --dry-run
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("kernel_irqchip=split", r.stdout)
        self.assertIn("WORKAROUND", r.stderr)

    @unittest.skipUnless(os.access("/dev/kvm", os.W_OK), "needs usable /dev/kvm")
    def test_irqchip_override_default(self):
        for how in (("--irqchip", "default"),):
            r = self.run_sh("--iso", self.iso, "--accel", "kvm", *how)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertNotIn("kernel_irqchip", r.stdout)
        self.env["AXV_IRQCHIP"] = "default"
        r = self.run_sh("--iso", self.iso, "--accel", "kvm")
        self.assertNotIn("kernel_irqchip", r.stdout)
        self.assertNotIn("WORKAROUND", r.stderr)

    def test_tcg_ignores_irqchip(self):
        r = self.run_sh("--iso", self.iso, "--accel", "tcg")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("kernel_irqchip", r.stdout)
        self.assertNotIn("WORKAROUND", r.stderr)

    def test_bad_irqchip_value(self):
        r = self.run_sh("--iso", self.iso, "--accel", "kvm", "--irqchip", "bogus")
        self.assertEqual(r.returncode, 125)

    def qmp_arg(self, r):
        self.assertEqual(r.returncode, 0, r.stderr)
        return [w for w in r.stdout.split() if "qmp.sock" in w][0]

    def test_qmp_dir_never_tmp_without_xdg_runtime_dir(self):
        self.env.pop("XDG_RUNTIME_DIR", None)
        self.env["TMPDIR"] = "/tmp"
        r = self.run_sh("--iso", self.iso)
        arg = self.qmp_arg(r)
        self.assertNotIn("/tmp", arg)
        self.assertIn("/axiovarn/axv.", arg)
        self.assertLess(len(arg), 120)

    def test_qmp_dir_refuses_tmp_runtime_dir(self):
        self.env["XDG_RUNTIME_DIR"] = "/tmp"
        r = self.run_sh("--iso", self.iso)
        # /tmp must not be used: falls back to the cache dir
        self.assertNotIn("/tmp/axv.", self.qmp_arg(r))

    def test_qmp_dir_uses_xdg_runtime_dir_when_usable(self):
        rd = os.path.join(self.tmp, "rt")
        os.mkdir(rd)
        self.env["XDG_RUNTIME_DIR"] = rd
        r = self.run_sh("--iso", self.iso)
        self.assertIn(rd + "/axv.", self.qmp_arg(r))


if __name__ == "__main__":
    unittest.main()
