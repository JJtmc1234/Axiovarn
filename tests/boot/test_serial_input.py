# SPDX-License-Identifier: MIT
"""Serial input (L08): case keys, guard rule, and end-to-end through run.sh + serial_feed.py + axv-test with a
fake QEMU (fakeqemu_serial.py). No real QEMU, no KVM, nothing under /tmp (run dirs in the unit temp dir)."""
import json
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import axv_case  # noqa: E402
import guard  # noqa: E402
import serial_feed  # noqa: E402

BASE = "name=c\nimage=/a/k.bin\nexpect_banner=AXV-INPUT GOT hi\nexpect_exit=debug\n"
IN = "serial_input_text=hi\\nquit\ninput_after=AXV-INPUT READY\n"


class Keys(unittest.TestCase):
    def test_ok_and_defaults(self):
        c = axv_case.parse_case(BASE + IN)
        self.assertEqual((c.serial_input_text, c.input_after, c.input_delay_ms), ("hi\nquit\n", "AXV-INPUT READY", 200))

    def test_file_relative_to_case(self):
        c = axv_case.parse_case(BASE + "serial_input=in.txt\ninput_after=x\n", base_dir="/cases")
        self.assertEqual(c.serial_input, "/cases/in.txt")

    def bad(self, extra, frag, base=BASE):
        with self.assertRaises(axv_case.CaseError) as cm:
            axv_case.parse_case(base + extra)
        self.assertIn(frag, str(cm.exception))

    def test_errors(self):
        self.bad("serial_input_text=a\n", "input_after")
        self.bad("serial_input_text=a\ninput_after=x\n", "expect_exit=debug", base="name=c\nimage=/a/k.bin\nexpect_banner=b\n")
        self.bad("input_after=x\n", "needs serial_input")
        self.bad("serial_input=a\nserial_input_text=b\ninput_after=x\n", "mutually exclusive")
        self.bad(IN + "input_delay_ms=99999\n", "out of range")
        self.bad("input_delay_ms=5\n", "needs serial_input")
        self.bad("serial_input=/dev/null\ninput_after=x\n", "device")
        self.bad("serial_input_text=a\\q\ninput_after=x\n", "bad escape")
        self.bad(IN + "serial_input_key_ms=5000\n", "out of range")
        self.bad(IN + "input_control=\n", "empty")
        self.bad("input_control=x\n", "needs serial_input")
        self.bad(IN + "input_control=x\nexpect_result=fail\nfail_marker=f\n", "mutually exclusive")
        self.bad(IN + "input_control=x\n", "expect_exit=debug", base="name=c\nimage=/a/k.bin\nexpect_banner=b\n")


class Guard(unittest.TestCase):
    Q = ["qemu-system-x86_64", "-display", "none"]

    def test_private_socket_allowed(self):
        ch = "socket,id=s,path=/home/example/.cache/axiovarn/a/ser.sock,server=on,wait=off,logfile=/home/example/.cache/axiovarn/r/serial.log"
        self.assertEqual(guard.check(self.Q + ["-chardev", ch, "-serial", "chardev:s"]), [])

    def test_rejects(self):
        for bad in ("stdio,id=s", "pty,id=s", "file,id=s,path=/a/b", "serial,id=s,path=/dev/ttyS0",
                    "socket,id=s,host=127.0.0.1,port=1,server=on", "socket,id=s,path=rel,server=on",
                    "socket,id=s,path=/a/b,server=off", "socket,id=s,path=/dev/shm/x,server=on"):
            self.assertTrue(guard.check(self.Q + ["-chardev", bad]), bad)


class RunShDry(unittest.TestCase):
    def dry(self, *args):
        d = tempfile.mkdtemp(prefix="rsd.")
        self.addCleanup(subprocess.call, ["rm", "-rf", d])
        k = os.path.join(d, "k.bin")
        with open(k, "wb") as f:
            f.write(b"\0" * 16)
        return subprocess.run(["bash", os.path.join(HERE, "run.sh"), "--dry-run", "--kernel", k, "--firmware", "bios",
                               "--accel", "tcg", *args], capture_output=True, text=True,
                              env=dict(os.environ, AXV_RUN_DIR=d + "/run"))

    def test_socket_modes(self):
        self.assertIn("wait=off", self.dry("--serial-socket").stdout)
        r = self.dry("--serial-wait")
        self.assertIn("wait=on", r.stdout.replace("\\", ""))
        self.assertNotIn("file:", r.stdout.split("-serial")[1][:20])

    def test_default_is_file_serial(self):
        self.assertNotIn("chardev", self.dry().stdout)

    def test_wait_with_feeder_refused(self):
        r = self.dry("--serial-wait", "--serial-input", __file__, "--input-after", "A")
        self.assertEqual(r.returncode, 125)
        self.assertIn("cannot be combined", r.stderr)

    def test_input_needs_marker(self):
        r = self.dry("--serial-input", __file__)
        self.assertEqual(r.returncode, 125)
        self.assertIn("--input-after", r.stderr)


class Feeder(unittest.TestCase):
    def test_split_lines(self):
        self.assertEqual(serial_feed.split_lines(b"a\nb"), [b"a\n", b"b\n"])
        self.assertEqual(serial_feed.split_lines(b"a\r\n"), [b"a\r\n"])
        self.assertEqual(serial_feed.split_lines(b""), [])

    def test_missing_socket_is_error(self):
        with tempfile.TemporaryDirectory() as d:
            inp = os.path.join(d, "i")
            open(inp, "w").write("x\n")
            rc = serial_feed.main(["--sock", d + "/none", "--log", d + "/l", "--after", "A", "--input", inp,
                                   "--status", d + "/st", "--connect-timeout", "0.3"])
            self.assertEqual(rc, 3)
            self.assertEqual(json.load(open(d + "/st"))["state"], "error")


class E2E(unittest.TestCase):
    def run_case(self, mode, case_text, timeout=15):
        d = tempfile.mkdtemp(prefix="serin.")
        self.addCleanup(subprocess.call, ["rm", "-rf", d])
        open(os.path.join(d, "k.bin"), "wb").write(b"\0" * 16)
        cf = os.path.join(d, "c.case")
        open(cf, "w").write(case_text.replace("/a/k.bin", os.path.join(d, "k.bin")).replace("name=c", "name=c"))
        env = dict(os.environ, AXV_QEMU=os.path.join(HERE, "fakeqemu_serial.py"), FAKE_MODE=mode,
                   AXV_FIRMWARE="bios", AXV_ACCEL="tcg", AXV_BUILD=d, AXV_INPUT_CONNECT_TIMEOUT="1")
        p = subprocess.run([sys.executable, os.path.join(HERE, "axv-test"), "--json", "--run-dir", d + "/runs", cf],
                           env=env, capture_output=True, text=True, timeout=60)
        out = json.loads(p.stdout)
        res = out[0] if isinstance(out, list) else (out.get("results") or out.get("cases"))[0]
        return p.returncode, res

    def case(self, banner="AXV-INPUT GOT hi", extra="", timeout=8):
        return ("name=c\nimage=/a/k.bin\nfirmware=bios\ntimeout=%d\nexpect_banner=%s\nexpect_exit=debug\n"
                "serial_input_text=hi\\nquit\ninput_after=AXV-INPUT READY\ninput_delay_ms=50\n%s" % (timeout, banner, extra))

    def test_per_key_typing_passes(self):
        rc, r = self.run_case("echo", self.case(extra="serial_input_key_ms=20\n"))
        self.assertEqual((rc, r["outcome"]), (0, "pass"), r)

    def test_echo_passes(self):
        rc, r = self.run_case("echo", self.case())
        self.assertEqual((rc, r["outcome"]), (0, "pass"), r)
        self.assertEqual(r["input"]["state"], "sent")
        self.assertEqual(r["child_exit"], 33)   # run.sh must keep QEMU's status even if the feeder already exited

    def test_marker_never_appears_fails_closed(self):
        rc, r = self.run_case("silent", self.case(timeout=3))
        self.assertNotEqual(rc, 0)
        self.assertEqual(r["outcome"], "fail", r)
        self.assertIn("input never sent", r["reason"])

    def test_no_echo_fails(self):
        rc, r = self.run_case("deaf", self.case())
        self.assertEqual(r["outcome"], "fail", r)
        self.assertNotEqual(rc, 0)

    def test_control_passes_when_echo_absent(self):
        rc, r = self.run_case("deaf", self.case(extra="input_control=AXV-INPUT DONE\n"))
        self.assertEqual((rc, r["outcome"], r["control"]), (0, "pass", "ok"), r)

    def test_control_fails_if_echo_present(self):
        rc, r = self.run_case("echo", self.case(extra="input_control=AXV-INPUT DONE\n"))
        self.assertEqual(r["outcome"], "fail", r)
        self.assertEqual(r["control"], "unexpected_pass")

    def test_missing_socket_is_harness_error(self):
        rc, r = self.run_case("nosock", self.case(timeout=8, extra=""))
        self.assertEqual(r["outcome"], "harness_error", r)


if __name__ == "__main__":
    unittest.main()
