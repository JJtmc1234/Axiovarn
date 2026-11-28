#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Real-QEMU tests for diag.py (owner L08-W13). Skips if qemu is missing.
Boot sectors are built in a temp dir; QEMU runs with -snapshot, so nothing
is ever written to any image or disk."""
import atexit, json, os, shutil, signal, subprocess, sys, tempfile, time, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
DIAG = os.path.join(HERE, "diag.py")
QEMU = shutil.which("qemu-system-x86_64")


def sector(code):
    b = bytes(code)
    return b + b"\0" * (510 - len(b)) + b"\x55\xaa"


TRIPLE = sector([0xFA, 0x0F, 0x01, 0x1E, 0x07, 0x7C, 0xCC] + [0] * 6)  # lidt 0; int3
HANG = sector([0xBA, 0xF8, 3, 0xBE, 0x10, 0x7C, 0xAC, 0x84, 0xC0, 0x74, 3, 0xEE,
               0xEB, 0xF8, 0xEB, 0xFE] + list(b"AXV-TEST BEGIN x\n\0"))


_LIVE = set()  # process-group ids of QEMUs we started and have not reaped


def _reap(pgid, proc=None):
    """SIGTERM the whole group, then SIGKILL after 3s, then wait. Never raises."""
    for sig, wait in ((signal.SIGTERM, 3.0), (signal.SIGKILL, 3.0)):
        try:
            os.killpg(pgid, sig)
        except ProcessLookupError:
            break
        end = time.time() + wait
        while time.time() < end:
            try:
                os.killpg(pgid, 0)
            except ProcessLookupError:
                break
            if proc is not None:
                proc.poll()  # reap zombie so killpg(0) sees the group gone
            time.sleep(0.05)
        else:
            continue
        break
    if proc is not None:
        try:
            proc.wait(5)
        except subprocess.TimeoutExpired:
            pass
    _LIVE.discard(pgid)


def _reap_all(*_):
    for g in list(_LIVE):
        _reap(g)


atexit.register(_reap_all)
for _s in (signal.SIGTERM, signal.SIGHUP):  # interrupted test run: still kill QEMU
    signal.signal(_s, lambda n, f: (_reap_all(), sys.exit(128 + n)))


def qemu_procs_with(marker):
    """cmdlines of live qemu-system processes whose argv contains marker."""
    out = []
    for pid in filter(str.isdigit, os.listdir("/proc")):
        try:
            with open("/proc/%s/cmdline" % pid, "rb") as f:
                cmd = f.read().replace(b"\0", b" ").decode("utf-8", "replace")
        except OSError:
            continue
        if "qemu-system" in cmd and marker in cmd and int(pid) != os.getpid():
            out.append(cmd)
    return out


@unittest.skipUnless(QEMU, "qemu-system-x86_64 not installed")
class DiagTest(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp(prefix="axv-diag-")
        self.addCleanup(shutil.rmtree, self.d, True)
        self.addCleanup(self.assert_no_leak)  # registered first, so it runs last

    def assert_no_leak(self):
        self.assertEqual(qemu_procs_with(self.d), [], "leaked QEMU")

    def launch(self, argv):
        """Own process group + hard `timeout -k` as a second line of defence."""
        p = subprocess.Popen(["timeout", "-k", "3", "120", *argv], start_new_session=True)
        _LIVE.add(p.pid)  # session leader: pgid == pid
        self.addCleanup(_reap, p.pid, p)
        return p

    def start(self, image, *extra):
        img = os.path.join(self.d, "g.bin")
        with open(img, "wb") as f:
            f.write(image)
        # the reset-loop test must NOT pass -no-reboot (it needs the reboots);
        # it is bounded by `timeout -k` and the group kill instead.
        return self.launch(
            [QEMU, "-machine", "accel=tcg", "-display", "none", "-nodefaults", "-m", "16",
             "-snapshot", "-drive", "format=raw,file=" + img,
             "-serial", "file:" + self.d + "/serial.log",
             "-qmp", "unix:" + self.d + "/qmp.sock,server=on,wait=off",
             "-D", self.d + "/qemu.log", *extra])

    def wait_serial(self, text, cap=60.0):
        """Event-based wait: poll serial.log until text appears (guest has run)."""
        end = time.time() + cap
        while time.time() < end:
            try:
                if text in open(self.d + "/serial.log", errors="replace").read():
                    return
            except OSError:
                pass
            time.sleep(0.1)
        self.fail("guest never printed %r within %ss" % (text, cap))

    def dump_until_eip(self, eip, cap=60.0):
        """Dump repeatedly until the guest sits at its jmp $ (EIP=eip), no fixed sleeps."""
        end = time.time() + cap
        while True:
            rc, info = self.diag("dump")
            regs = open(self.d + "/regs.txt").read() if rc == 0 else ""
            if eip in regs or time.time() > end:
                return rc, info, regs
            time.sleep(0.2)

    def diag(self, *a):
        r = subprocess.run([sys.executable, DIAG, *a, "--run-dir", self.d],
                           capture_output=True, text=True, timeout=90)
        return r.returncode, json.loads(r.stdout)

    def test_dump_on_hang(self):
        self.start(HANG, "-no-reboot")
        self.wait_serial("AXV-TEST BEGIN x\n")
        rc, info, regs = self.dump_until_eip("EIP=00007c0e")
        self.assertEqual((rc, info["verdict"]), (0, "ok"))
        self.assertIn("AXV-TEST BEGIN x", open(self.d + "/serial-tail.txt").read())
        self.assertIn("EIP=00007c0e", regs)  # the jmp $ in the hang fixture  # the jmp $ in the hang fixture

    def test_triple_fault(self):
        self.start(TRIPLE, "-no-reboot", "-d", "cpu_reset,guest_errors")
        rc, info = self.diag("watch", "--wait", "60")
        self.assertEqual((rc, info["verdict"]), (126, "triple-fault"))

    def test_reset_loop(self):
        p = self.start(TRIPLE, "-d", "cpu_reset")
        rc, info = self.diag("watch", "--wait", "60", "--kill")
        self.assertEqual((rc, info["verdict"]), (126, "reset-loop"))
        self.assertEqual(p.wait(10), 0)  # timeout passes QEMU's own exit status (0 after quit)

    def test_socket_path_file(self):
        # run dir path too long for a unix socket: socket lives elsewhere, qmp.path points to it
        sd = tempfile.mkdtemp(prefix="axv-s-")
        self.addCleanup(shutil.rmtree, sd, True)
        sock = os.path.join(sd, "q.sock")
        img = os.path.join(self.d, "g.bin")
        open(img, "wb").write(HANG)
        self.launch([QEMU, "-machine", "accel=tcg", "-display", "none", "-nodefaults",
                     "-m", "16", "-snapshot", "-no-reboot", "-drive", "format=raw,file=" + img,
                     "-serial", "file:" + self.d + "/serial.log",
                     "-qmp", "unix:" + sock + ",server=on,wait=off"])
        open(os.path.join(self.d, "qmp.path"), "w").write(sock + "\n")
        self.wait_serial("AXV-TEST BEGIN x\n")
        rc, info = self.diag("dump")
        self.assertEqual((rc, info["verdict"]), (0, "ok"))

    def test_no_qmp(self):
        rc, info = self.diag("dump", "--wait", "0.2")
        self.assertEqual((rc, info["verdict"]), (125, "no-qmp"))


if __name__ == "__main__":
    unittest.main()
