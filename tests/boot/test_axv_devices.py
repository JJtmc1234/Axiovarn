# SPDX-License-Identifier: MIT
"""axv-test plumbing for the case `devices=` key (L08-W04)."""
import importlib.machinery
import importlib.util
import os
import types
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
_l = importlib.machinery.SourceFileLoader("axv_test_entry_dev", os.path.join(HERE, "axv-test"))
_s = importlib.util.spec_from_loader("axv_test_entry_dev", _l)
E = importlib.util.module_from_spec(_s)
_l.exec_module(E)


def _case(devices, image):
    return types.SimpleNamespace(name="c", timeout=5, expect_suites=["boot"], expect_banner=None,
                                 image=image, accel="auto", memory="256M", smp=1,
                                 firmware="uefi", devices=devices)


class Devices(unittest.TestCase):
    def setUp(self):
        self.image = os.path.abspath(__file__)  # any existing file

    def test_no_devices_no_flag(self):
        job = E.prepare_job(_case([], self.image))
        self.assertNotIn("--device", job["argv"])

    def test_device_flags_follow_run_sh(self):
        job = E.prepare_job(_case(["virtio-blk"], self.image))
        argv = job["argv"]
        i = argv.index("--device")
        self.assertEqual(argv[i:i + 2], ["--device", "virtio-blk"])
        self.assertTrue(argv[i - 1].endswith("run.sh"))
        self.assertEqual(argv.count("--device"), 1)

    def test_report_carries_devices(self):
        self.assertEqual(E._result(_case(["virtio-blk"], self.image), "pass", "ok")["devices"], ["virtio-blk"])
        self.assertEqual(E._result(_case([], self.image), "pass", "ok")["devices"], [])
        self.assertEqual(E._result(types.SimpleNamespace(name="n"), "pass", "ok")["devices"], [])


if __name__ == "__main__":
    unittest.main()
