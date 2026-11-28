#!/usr/bin/env python3
"""Real-QEMU tests for diag.py (owner L08-W13). Skips if qemu is missing.
Boot sectors are built in a temp dir; QEMU runs with -snapshot, so nothing
is ever written to any image or disk."""
import json, os, shutil, subprocess, sys, tempfile, time, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
DIAG = os.path.join(HERE, "diag.py")
QEMU = shutil.which("qemu-system-x86_64")


def sector(code):
    b = bytes(code)
    return b + b"\0" * (510 - len(b)) + b"\x55\xaa"


TRIPLE = sector([0xFA, 0x0F, 0x01, 0x1E, 0x07, 0x7C, 0xCC] + [0] * 6)  # lidt 0; int3
HANG = sector([0xBA, 0xF8, 3, 0xBE, 0x10, 0x7C, 0xAC, 0x84, 0xC0, 0x74, 3, 0xEE,
               0xEB, 0xF8, 0xEB, 0xFE] + list(b"AXV-TEST BEGIN x\n\0"))


@unittest.skipUnless(QEMU, "qemu-system-x86_64 not installed")
class DiagTest(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp(prefix="axv-diag-")
        self.addCleanup(shutil.rmtree, self.d, True)

    def start(self, image, *extra):
        img = os.path.join(self.d, "g.bin")
        with open(img, "wb") as f:
            f.write(image)
        p = subprocess.Popen(
            [QEMU, "-machine", "accel=tcg", "-display", "none", "-nodefaults", "-m", "16",
             "-snapshot", "-drive", "format=raw,file=" + img,
             "-serial", "file:" + self.d + "/serial.log",
             "-qmp", "unix:" + self.d + "/qmp.sock,server=on,wait=off",
             "-D", self.d + "/qemu.log", *extra])
        self.addCleanup(lambda: (p.poll() is None and p.kill(), p.wait()))
        return p

    def diag(self, *a):
        r = subprocess.run([sys.executable, DIAG, *a, "--run-dir", self.d],
                           capture_output=True, text=True, timeout=30)
        return r.returncode, json.loads(r.stdout)

    def test_dump_on_hang(self):
        self.start(HANG)
        time.sleep(1.5)
        rc, info = self.diag("dump")
        self.assertEqual((rc, info["verdict"]), (0, "ok"))
        self.assertIn("AXV-TEST BEGIN x", open(self.d + "/serial-tail.txt").read())
        regs = open(self.d + "/regs.txt").read()
        self.assertIn("EIP=00007c0e", regs)  # the jmp $ in the hang fixture

    def test_triple_fault(self):
        self.start(TRIPLE, "-no-reboot", "-d", "cpu_reset,guest_errors")
        rc, info = self.diag("watch")
        self.assertEqual((rc, info["verdict"]), (126, "triple-fault"))

    def test_reset_loop(self):
        p = self.start(TRIPLE, "-d", "cpu_reset")
        rc, info = self.diag("watch", "--kill")
        self.assertEqual((rc, info["verdict"]), (126, "reset-loop"))
        self.assertEqual(p.wait(10), 0)

    def test_socket_path_file(self):
        # run dir path too long for a unix socket: socket lives elsewhere, qmp.path points to it
        sd = tempfile.mkdtemp(prefix="axv-s-")
        self.addCleanup(shutil.rmtree, sd, True)
        sock = os.path.join(sd, "q.sock")
        img = os.path.join(self.d, "g.bin")
        open(img, "wb").write(HANG)
        p = subprocess.Popen([QEMU, "-machine", "accel=tcg", "-display", "none", "-nodefaults",
                              "-m", "16", "-snapshot", "-drive", "format=raw,file=" + img,
                              "-serial", "file:" + self.d + "/serial.log",
                              "-qmp", "unix:" + sock + ",server=on,wait=off"])
        self.addCleanup(lambda: (p.poll() is None and p.kill(), p.wait()))
        open(os.path.join(self.d, "qmp.path"), "w").write(sock + "\n")
        time.sleep(1.5)
        rc, info = self.diag("dump")
        self.assertEqual((rc, info["verdict"]), (0, "ok"))

    def test_no_qmp(self):
        rc, info = self.diag("dump", "--wait", "0.2")
        self.assertEqual((rc, info["verdict"]), (125, "no-qmp"))


if __name__ == "__main__":
    unittest.main()
