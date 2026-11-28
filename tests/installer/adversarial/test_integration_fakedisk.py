#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Integration negative tests on W02 fake disks: plan (W05) -> guard (W08) -> verify (W02).

Host-tested, image files only. The oracle is mkfakedisk's own sha256 verification
plus a whole-image hash taken by this test. Skips cleanly if a component is missing.
"""
import hashlib, importlib.machinery, importlib.util, json, os, shutil, subprocess, sys, tempfile, unittest
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_real_components as R

W02 = os.environ.get("W02_DIR", R.TOOLS)
MKF = os.path.join(W02, "mkfakedisk")
HAVE = os.path.exists(MKF) and R.plan is not None and R.auth is not None and R._WG is not None
MiB = 1 << 20

def sha(p):
    with open(p, "rb") as f: return hashlib.sha256(f.read()).hexdigest()

@R.require(HAVE, "mkfakedisk, plan.py, authparse.py or wguard not available")
class TestFakeDiskIntegration(unittest.TestCase):
    # reuse only the wguard ctypes bindings and helpers from test_real_components
    setUpClass = classmethod(R.TestWguard.setUpClass.__func__)
    open = R.TestWguard.open
    prep = R.TestWguard.prep
    def setUp(self):
        base = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
        self.d = tempfile.mkdtemp(prefix="fd-", dir=base)
        self.addCleanup(shutil.rmtree, self.d, True)
        self.logp = os.path.join(self.d, "audit.log")
        self.afd = os.open(self.logp, os.O_WRONLY | os.O_CREAT | os.O_APPEND, 0o600)
        self.addCleanup(lambda: os.close(self.afd) if self.afd >= 0 else None)
        subprocess.run([sys.executable, MKF, "create", "--preset", "win-linux-esp",
                        "--preset", "protected-other-os", "--out", self.d,
                        "--by-id-dir", os.path.join(self.d, "by-id")], check=True, capture_output=True)
        self.img = os.path.join(self.d, "win-linux-esp.img")
        self.prot = os.path.join(self.d, "protected-other-os.img")
    def mk(self, *a):
        return subprocess.run([sys.executable, MKF] + list(a), capture_output=True, text=True)
    def before(self, img):
        return json.loads(self.mk("inspect", img).stdout)["before"]
    def side(self, img):
        with open(img[:-4] + ".json") as f:
            return json.load(f)
    def plan_for(self, img):
        sd, b = self.side(img), self.before(img)
        end = max(p["start"] + p["size"] for p in b)
        start = -(-end // MiB) * MiB
        p = {"schema": R.plan.SCHEMA,
             "device": {"by_id": "/dev/disk/by-id/" + sd["by_id"], "serial": sd["serial"],
                        "size_bytes": sd["size_bytes"], "logical_sector": sd["logical_sector"], "table": "gpt"},
             "authorized_device_serial": sd["serial"], "before": b,
             "operations": [{"op": "create", "id": "n1", "start": start, "size": 16 * MiB, "label": "axiovarn-root"},
                            {"op": "format", "target": "n1", "fs": "ext4"}]}
        return p, start
    def guard_from_plan(self, img, p):
        g, e = self.open(img); self.assertTrue(g, e)
        self.prep(g, dev=self.side(img)["serial"].encode())          # INV-57: list + device id before seal
        # feed plan.write_ranges() to the guard exactly as produced (W05 now coalesces, INV-23)
        for s_, e_, why in R.plan.write_ranges(p, R.plan.NO_PROTECTED):
            self.assertEqual(self.lib.wg_allow(g, s_, e_ - s_, why.encode()), 0, (s_, e_, why))
        self.assertEqual(self.lib.wg_seal(g), 0); self.addCleanup(self.lib.wg_close, g)
        return g
    def test_plan_driven_install_leaves_every_foreign_partition_identical(self):
        p, start = self.plan_for(self.img)
        R.plan.validate_and_apply(p)
        g = self.guard_from_plan(self.img, p)
        n = len(self.before(self.img))
        self.assertEqual(self.lib.wg_pwrite(g, b"\xA5" * (1 * MiB), 1 * MiB, start), 1 * MiB)
        r = self.mk("verify", self.img, "--unchanged", ",".join(str(i) for i in range(1, n + 1)))
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
    def test_writes_at_every_foreign_partition_edge_are_denied(self):
        p, _ = self.plan_for(self.img); g = self.guard_from_plan(self.img, p)
        b0 = sha(self.img)
        for q in self.before(self.img):
            for off in (q["start"], q["start"] + q["size"] - 1):
                self.assertLess(self.lib.wg_pwrite(g, b"x", 1, off), 0, (q["id"], off))
            self.assertLess(self.lib.wg_zero(g, q["start"], q["size"]), 0)
        self.assertEqual(b0, sha(self.img), "bytes changed despite denials")
        self.assertEqual(self.mk("verify", self.img).returncode, 0)
    def test_protected_disk_zero_bytes_changed_under_unauthorized_attempts(self):
        b0 = sha(self.prot)
        g, e = self.open(self.prot); self.assertTrue(g, e)
        self.addCleanup(self.lib.wg_close, g)
        serial = self.side(self.prot)["serial"]
        for seal in (False, True):
            if seal:        # the protected list names this disk: sealing must be refused (INV-03/57)
                self.prep(g, dev=serial.encode(), prot=(serial,))
                self.assertLess(self.lib.wg_seal(g), 0, "guard sealed a protected device")
            for off in (0, 512, 1 * MiB, 100 * MiB):
                self.assertLess(self.lib.wg_pwrite(g, b"x" * 512, 512, off), 0)
            self.assertLess(self.lib.wg_zero(g, 0, 1 * MiB), 0)
        self.assertEqual(b0, sha(self.prot))
        self.assertEqual(self.mk("verify", self.prot).returncode, 0)
    def test_authorization_refused_for_protected_serial_from_sidecar(self):
        sd = self.side(self.prot); self.assertTrue(sd["protected"])
        dev = sd["by_id"]
        with self.assertRaises(R.auth.AuthError):
            R.auth.check_typed(R.auth.expected_phrase(R.OP, dev, sd["serial"]), R.OP, dev, sd["serial"], (sd["serial"],))
    def test_plan_against_protected_disk_whole_range_not_derivable(self):
        """A plan whose created partition covers an existing protected partition must be rejected."""
        sd = self.side(self.prot); b = self.before(self.prot)
        p = {"schema": R.plan.SCHEMA,
             "device": {"by_id": "/dev/disk/by-id/" + sd["by_id"], "serial": sd["serial"],
                        "size_bytes": sd["size_bytes"], "logical_sector": sd["logical_sector"], "table": "gpt"},
             "authorized_device_serial": sd["serial"], "before": b,
             "operations": [{"op": "create", "id": "n1", "start": b[0]["start"], "size": 8 * MiB, "label": "x"}]}
        with self.assertRaises(R.plan.PlanError): R.plan.validate_and_apply(p)
    def test_kernel_name_swap_by_id_resolves_by_serial(self):
        """by-id symlink names are stable; names like nvme0n1 swapping must not matter."""
        byid = os.path.join(self.d, "by-id"); names = sorted(os.listdir(byid))
        ids = {os.path.realpath(os.path.join(byid, n)) for n in names if n.startswith("nvme-")}
        self.assertEqual(ids, {self.img, self.prot})
        k = os.path.join(self.d, "k"); os.mkdir(k)
        os.symlink(self.img, k + "/nvme0n1"); os.symlink(self.prot, k + "/nvme1n1")
        os.unlink(k + "/nvme0n1"); os.unlink(k + "/nvme1n1")                       # "reboot": swapped
        os.symlink(self.prot, k + "/nvme0n1"); os.symlink(self.img, k + "/nvme1n1")
        for s in (self.side(self.img), self.side(self.prot)):
            hit = os.path.realpath(os.path.join(byid, s["by_id"]))
            self.assertEqual(self.side(hit)["serial"], s["serial"])

if __name__ == "__main__":
    import _runner; _runner.main()
