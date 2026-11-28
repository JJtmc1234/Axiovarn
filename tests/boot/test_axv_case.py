# SPDX-License-Identifier: MIT
import os, unittest
import axv_case as A

HERE = os.path.dirname(os.path.abspath(__file__))

class T(unittest.TestCase):
    def bad(self, text, frag):
        with self.assertRaises(A.CaseError) as cm:
            A.parse_case(text)
        self.assertIn(frag, str(cm.exception))

    def test_defaults(self):
        c = A.parse_case("name=x\nimage=a.iso\n")
        self.assertEqual((c.timeout, c.accel, c.memory_mib, c.smp, c.expect_suites), (60, "auto", 256, 1, []))
        self.assertTrue(os.path.isabs(c.image))

    def test_firmware(self):
        self.assertEqual(A.parse_case("name=x\nimage=a\n").firmware, "uefi")
        self.assertEqual(A.parse_case("name=x\nimage=a\nfirmware=bios\n").firmware, "bios")

    def test_img_needs_bios(self):
        self.bad("name=x\nimage=a.img\n", "BIOS boot sector images need firmware=bios")
        self.bad("name=x\nimage=/p/A.IMG\nfirmware=uefi\n", "need firmware=bios")
        self.assertEqual(A.parse_case("name=x\nimage=a.img\nfirmware=bios\n").firmware, "bios")
        self.assertEqual(A.parse_case("name=x\nimage=a.iso\n").firmware, "uefi")

    def test_fixture_cases_use_bios(self):
        for c in A.load_cases(os.path.join(HERE, "cases", "fixtures")):
            self.assertEqual(c.firmware, "bios", c.name)

    def test_devices(self):
        base = "name=x\nimage=a.iso\n"
        self.assertEqual(A.parse_case(base).devices, [])
        self.assertEqual(A.parse_case(base + "devices=virtio-blk\n").devices, ["virtio-blk"])
        self.assertEqual(A.parse_case(base + "devices= virtio-blk \n").devices, ["virtio-blk"])
        self.bad(base + "devices=virtio-net\n", "unknown device 'virtio-net'; allowed: virtio-blk")
        self.bad(base + "devices=virtio-blk,virtio-blk\n", "duplicate virtio-blk")
        self.bad(base + "devices=\n", "empty entry")
        self.bad(base + "devices=virtio-blk,\n", "empty entry")
        self.bad(base + "devices=-drive file=/dev/sda\n", "unknown device")
        self.assertEqual(A.parse_case(base + "devices=virtio-blk\n").to_dict()["devices"], ["virtio-blk"])

    def test_full(self):
        c = A.parse_case("# c\n\nname=x\nimage=/tmp/a\ntimeout=5\nexpect_suites=a, b\naccel=tcg\nmemory=2G\nsmp=2\n")
        self.assertEqual((c.timeout, c.memory_mib, c.smp, c.expect_suites), (5, 2048, 2, ["a", "b"]))

    def test_errors(self):
        self.bad("image=a\n", "missing")
        self.bad("name=x\nimage=a\nfoo=1\n", "unknown key")
        self.bad("name=x\nname=y\nimage=a\n", "duplicate")
        self.bad("name=x\nimage=a\ntimeout=0\n", "out of range")
        self.bad("name=x\nimage=a\ntimeout=abc\n", "not an integer")
        self.bad("name=x\nimage=a\naccel=hvf\n", "accel")
        self.bad("name=x\nimage=a\nmemory=1T\n", "memory")
        self.bad("name=x\nimage=a\nsmp=99\n", "smp")
        self.bad("name=a b\nimage=a\n", "name")
        self.bad("name=x\nimage=a\nfirmware=coreboot\n", "firmware")
        self.bad("garbage\n", "key=value")

    def test_device_forbidden(self):
        self.bad("name=x\nimage=/dev/nvme0n1\n", "forbidden")
        self.bad("name=x\nimage=/tmp/../dev/sda\n", "forbidden")

    def test_banner_and_env(self):
        os.environ["AXV_T"] = "/x/y.iso"
        c = A.parse_case("name=x\nimage=${AXV_T}\nexpect_banner=Hello  World = 1\n")
        self.assertEqual((c.image, c.expect_banner, c.memory, c.timeout), ("/x/y.iso", "Hello  World = 1", "256M", 60.0))
        c = A.parse_case("name=x\nimage=${AXV_NOPE_Q:-/d/a.iso}\n")
        self.assertEqual(c.image, "/d/a.iso")
        c = A.parse_case("name=x\nimage=${AXV_NOPE_Q}\n")
        self.assertEqual(c.unresolved, ["AXV_NOPE_Q"])
        self.assertIsNone(c.expect_banner)

    def test_load_cases_sorted(self):
        os.environ["AXV_ISO"] = "/x/a.iso"
        cs = A.load_cases(os.path.join(HERE, "cases"))
        self.assertEqual([c.name for c in cs], sorted(c.name for c in cs))

    def test_fixture_cases_separate(self):
        cs = A.load_cases(os.path.join(HERE, "cases", "fixtures"))
        self.assertEqual([c.name for c in cs], ["fixture-pass"])
        self.assertTrue(cs[0].image.endswith("tests/boot/fixtures/out/pass.img"))

    def test_image_problem_hints(self):
        fx = A.parse_case("name=x\nimage=%s/out/none.img\nfirmware=bios\n" % A.FIXTURES_DIR)
        self.assertIn("image not found", fx.image_problem())
        self.assertIn("tests/boot/fixtures/build.sh", fx.image_problem())
        iso = A.parse_case("name=x\nimage=/nonexistent/a.iso\n")
        self.assertIn("make iso", iso.image_problem())
        self.assertIn("scripts/mkiso.sh", iso.image_problem())
        un = A.parse_case("name=x\nimage=${AXV_NOPE_Q}\n")
        self.assertIn("AXV_NOPE_Q", un.image_problem())

    def test_image_problem_none_when_present(self):
        here = A.parse_case("name=x\nimage=%s\n" % os.path.abspath(__file__))
        self.assertIsNone(here.image_problem())

    def test_name_must_match_stem(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "other.case")
            with open(p, "w") as f: f.write("name=x\nimage=a\n")
            with self.assertRaises(A.CaseError):
                A.load_case(p)

    def test_shipped_cases(self):
        os.environ["AXV_ISO"] = "/x/a.iso"
        cs = A.load_dir(os.path.join(HERE, "cases"))
        self.assertEqual(sorted(c.name for c in cs), ["boot-smoke", "kernel-smoke-bios", "kernel-smoke-uefi", "kernel-smp"])

if __name__ == "__main__":
    unittest.main()
