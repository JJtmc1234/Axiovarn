# SPDX-License-Identifier: MIT
"""Real-QEMU test of run.sh `--device virtio-blk` (L08-W01).

Boots the hang.img fixture (SeaBIOS, TCG, so it runs anywhere) with the preset,
talks QMP to the live guest and checks:
  * a virtio-blk PCI device (vendor 1af4) is present (query-pci),
  * the private 8M image exists, is all zero, and stays byte-identical even after
    a write through the block layer (snapshot=on keeps the write in an overlay).
The qemu-io write is test-only host-side poking; the harness itself never issues
block commands (see guard.py limits). Skipped with a reason if qemu or the
fixture is missing. Run dirs are under ~/.cache/axiovarn, removed afterwards.
"""
import hashlib
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
RUN = os.path.join(HERE, "run.sh")
IMAGE = os.path.join(HERE, "fixtures", "out", "hang.img")


def skip_reason():
    if not shutil.which("qemu-system-x86_64"):
        return "qemu-system-x86_64 not found in PATH"
    if not os.path.exists(IMAGE):
        return f"{IMAGE} missing; build it with tests/boot/fixtures/build.sh"
    return None


class Qmp:
    def __init__(self, path, timeout=20):
        end = time.time() + timeout
        while True:
            try:
                self.s = socket.socket(socket.AF_UNIX)
                self.s.connect(path)
                break
            except OSError:
                self.s.close()
                if time.time() > end:
                    raise
                time.sleep(0.1)
        self.f = self.s.makefile("rw")
        self.f.readline()  # greeting
        self.cmd("qmp_capabilities")

    def cmd(self, name, **args):
        self.f.write(json.dumps({"execute": name, "arguments": args}) + "\n")
        self.f.flush()
        while True:
            m = json.loads(self.f.readline())
            if "return" in m or "error" in m:
                return m


def sha(p):
    with open(p, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


class VirtioBlkDevice(unittest.TestCase):
    def setUp(self):
        why = skip_reason()
        if why:
            print(f"SKIP {self.id()}: {why}", file=sys.stderr)
            self.skipTest(why)
        base = os.path.join(os.environ.get("XDG_CACHE_HOME") or os.path.expanduser("~/.cache"), "axiovarn")
        os.makedirs(base, exist_ok=True)
        self.run_dir = tempfile.mkdtemp(prefix="devtest-", dir=base)
        self.addCleanup(shutil.rmtree, self.run_dir, True)

    def boot(self, *extra):
        env = dict(os.environ, AXV_RUN_DIR=self.run_dir)
        p = subprocess.Popen(["bash", RUN, "--disk", IMAGE, "--firmware", "bios", "--accel", "tcg",
                              "--memory", "64M", *extra], env=env,
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.addCleanup(lambda: p.poll() is None and p.kill())
        return p

    def test_device_present_and_image_unchanged(self):
        p = self.boot("--device", "virtio-blk")
        qp = os.path.join(self.run_dir, "qmp.path")
        for _ in range(100):
            if os.path.exists(qp):
                break
            time.sleep(0.1)
        q = Qmp(open(qp).read().strip())
        img = os.path.join(self.run_dir, "vd0.img")
        self.assertTrue(os.path.isfile(img))
        self.assertFalse(os.path.islink(img))
        self.assertEqual(os.path.getsize(img), 8 * 1024 * 1024)
        before = sha(img)
        self.assertEqual(before, hashlib.sha256(bytes(8 * 1024 * 1024)).hexdigest(), "image must start all zero")

        buses = q.cmd("query-pci")["return"]
        devs = [d for b in buses for d in b["devices"]]
        vblk = [d for d in devs if d["id"]["vendor"] == 0x1AF4 and d["id"]["device"] in (0x1001, 0x1042)]
        self.assertEqual(len(vblk), 1, f"virtio-blk PCI device missing: {[(hex(d['id']['vendor']), hex(d['id']['device'])) for d in devs]}")

        # a real write through the block layer must land in the snapshot overlay, not the file
        r = q.cmd("human-monitor-command", **{"command-line": 'qemu-io vd0 "write -P 0xa5 0 64k"'})
        self.assertIn("return", r, r)
        q.cmd("quit")
        out, err = p.communicate(timeout=30)  # qemu-io reports on qemu's stdout
        self.assertEqual(p.returncode, 0, err)
        self.assertIn("wrote 65536/65536 bytes", out)
        self.assertEqual(sha(img), before, "snapshot=on must leave the backing image unchanged")

    def test_no_device_no_image(self):
        p = self.boot()
        qp = os.path.join(self.run_dir, "qmp.path")
        for _ in range(100):
            if os.path.exists(qp):
                break
            time.sleep(0.1)
        q = Qmp(open(qp).read().strip())
        devs = [d for b in q.cmd("query-pci")["return"] for d in b["devices"]]
        self.assertFalse([d for d in devs if d["id"]["vendor"] == 0x1AF4])
        q.cmd("quit")
        p.communicate(timeout=30)
        self.assertFalse(os.path.exists(os.path.join(self.run_dir, "vd0.img")))


if __name__ == "__main__":
    unittest.main()
