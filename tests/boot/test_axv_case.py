# SPDX-License-Identifier: MIT
import os, unittest
import axv_case as A

HERE = os.path.dirname(os.path.abspath(__file__))


def parse(text, **kw):
    """parse_case with a default expect_banner so tests need not repeat it."""
    if "expect_banner" not in text and "expect_suites" not in text and "expect_result" not in text:
        text = "expect_banner=b\n" + text
    return A.parse_case(text, **kw)

class T(unittest.TestCase):
    def bad(self, text, frag, raw=False):
        with self.assertRaises(A.CaseError) as cm:
            (A.parse_case if raw else parse)(text)
        self.assertIn(frag, str(cm.exception))

    def test_defaults(self):
        c = parse("name=x\nimage=a.iso\n")
        self.assertEqual((c.timeout, c.accel, c.memory_mib, c.smp, c.expect_suites), (60, "auto", 256, 1, []))
        self.assertTrue(os.path.isabs(c.image))

    def test_firmware(self):
        self.assertEqual(parse("name=x\nimage=a\n").firmware, "uefi")
        self.assertEqual(parse("name=x\nimage=a\nfirmware=bios\n").firmware, "bios")

    def test_img_needs_bios(self):
        self.bad("name=x\nimage=a.img\n", "BIOS boot sector images need firmware=bios")
        self.bad("name=x\nimage=/p/A.IMG\nfirmware=uefi\n", "need firmware=bios")
        self.assertEqual(parse("name=x\nimage=a.img\nfirmware=bios\n").firmware, "bios")
        self.assertEqual(parse("name=x\nimage=a.iso\n").firmware, "uefi")

    def test_fixture_case_names(self):
        cs = A.load_cases(os.path.join(HERE, "cases", "fixtures"))
        self.assertEqual([c.name for c in cs], ["fixture-control", "fixture-exit-debug", "fixture-pass", "fixture-virtio-blk"])
        by = {c.name: c for c in cs}
        self.assertEqual(by["fixture-control"].expect_result, "fail")
        self.assertEqual(by["fixture-control"].expect_exit, "debug")
        self.assertEqual(by["fixture-exit-debug"].expect_exit, "debug")

    def test_fixture_cases_use_bios(self):
        for c in A.load_cases(os.path.join(HERE, "cases", "fixtures")):
            self.assertEqual(c.firmware, "bios", c.name)

    def test_devices(self):
        base = "name=x\nimage=a.iso\n"
        self.assertEqual(parse(base).devices, [])
        self.assertEqual(parse(base + "devices=virtio-blk\n").devices, ["virtio-blk"])
        self.assertEqual(parse(base + "devices= virtio-blk \n").devices, ["virtio-blk"])
        self.bad(base + "devices=virtio-net\n", "unknown device 'virtio-net'; allowed: virtio-blk")
        self.bad(base + "devices=virtio-blk,virtio-blk\n", "duplicate virtio-blk")
        self.bad(base + "devices=\n", "empty entry")
        self.bad(base + "devices=virtio-blk,\n", "empty entry")
        self.bad(base + "devices=-drive file=/dev/sda\n", "unknown device")
        self.assertEqual(parse(base + "devices=virtio-blk\n").to_dict()["devices"], ["virtio-blk"])

    def test_control_keys(self):
        base = "name=x\nimage=a.iso\n"
        c = parse(base)
        self.assertEqual((c.expect_exit, c.expect_result, c.fail_marker), (None, None, None))
        c = parse(base + "expect_exit=debug\n")
        self.assertEqual(c.expect_exit, "debug")
        c = parse(base + "expect_result=fail\nfail_marker=userspace: /init not found\n")
        self.assertEqual((c.expect_result, c.fail_marker), ("fail", "userspace: /init not found"))
        d = c.to_dict()
        self.assertEqual((d["expect_exit"], d["expect_result"], d["fail_marker"]),
                         (None, "fail", "userspace: /init not found"))
        self.bad(base + "expect_exit=reboot\n", "expect_exit: only 'debug'")
        self.bad(base + "expect_result=pass\nfail_marker=x\n", "expect_result: only 'fail'")
        self.bad(base + "expect_result=fail\n", "requires fail_marker")
        self.bad(base + "fail_marker=x\nexpect_banner=b\n", "fail_marker requires expect_result=fail")
        self.bad(base + "expect_result=fail\nfail_marker=\n", "fail_marker: must not be empty")
        self.bad(base + "expect_banner=b\nfail_marker=\n", "fail_marker: must not be empty")

    def test_nothing_to_judge(self):
        self.bad("name=x\nimage=a.iso\n", "nothing to judge", raw=True)
        self.bad("name=x\nimage=a.iso\nexpect_exit=debug\n", "nothing to judge", raw=True)
        self.assertEqual(A.parse_case("name=x\nimage=a.iso\nexpect_suites=s\n").expect_suites, ["s"])
        self.assertEqual(A.parse_case("name=x\nimage=a.iso\nexpect_banner=b\n").expect_banner, "b")

    def test_full(self):
        c = parse("# c\n\nname=x\nimage=/tmp/a\ntimeout=5\nexpect_suites=a, b\naccel=tcg\nmemory=2G\nsmp=2\n")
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
        c = parse("name=x\nimage=${AXV_T}\nexpect_banner=Hello  World = 1\n")
        self.assertEqual((c.image, c.expect_banner, c.memory, c.timeout), ("/x/y.iso", "Hello  World = 1", "256M", 60.0))
        c = parse("name=x\nimage=${AXV_NOPE_Q:-/d/a.iso}\n")
        self.assertEqual(c.image, "/d/a.iso")
        c = parse("name=x\nimage=${AXV_NOPE_Q}\n")
        self.assertEqual(c.unresolved, ["AXV_NOPE_Q"])
        self.assertEqual(c.expect_banner, "b")

    def test_load_cases_sorted(self):
        os.environ["AXV_ISO"] = "/x/a.iso"
        cs = A.load_cases(os.path.join(HERE, "cases"))
        self.assertEqual([c.name for c in cs], sorted(c.name for c in cs))

    def test_fixture_cases_separate(self):
        cs = A.load_cases(os.path.join(HERE, "cases", "fixtures"))
        self.assertEqual([c.name for c in cs], ["fixture-control", "fixture-exit-debug", "fixture-pass", "fixture-virtio-blk"])
        self.assertTrue(cs[2].image.endswith("tests/boot/fixtures/out/pass.img"))

    def test_image_problem_hints(self):
        fx = parse("name=x\nimage=%s/out/none.img\nfirmware=bios\n" % A.FIXTURES_DIR)
        self.assertIn("image not found", fx.image_problem())
        self.assertIn("tests/boot/fixtures/build.sh", fx.image_problem())
        iso = parse("name=x\nimage=/nonexistent/a.iso\n")
        self.assertIn("make iso", iso.image_problem())
        self.assertIn("scripts/mkiso.sh", iso.image_problem())
        un = parse("name=x\nimage=${AXV_NOPE_Q}\n")
        self.assertIn("AXV_NOPE_Q", un.image_problem())

    def test_image_problem_none_when_present(self):
        here = parse("name=x\nimage=%s\n" % os.path.abspath(__file__))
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
