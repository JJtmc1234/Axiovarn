#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Adversarial/negative tests for the Axiovarn installer (T015, L09-W11).

Image files only. Never opens a real block device. The oracle is the SHA-256
of every fake disk image before and after: a refusal that still modified an
image is a FAILURE. See README.md for the CLI contract and how to point the
suite at the real installer (INSTALLER_CMD).
"""
import hashlib, json, os, shlex, subprocess, sys, tempfile, unittest, shutil

HERE = os.path.dirname(os.path.abspath(__file__))
CMD = shlex.split(os.environ.get("INSTALLER_CMD") or
                  "%s %s" % (sys.executable, os.path.join(HERE, "refmodel.py")))
TARGET = "REAL" if os.environ.get("INSTALLER_CMD") else "REFMODEL(self-test)"
SIZE = 1 << 20
TARGET_SERIAL = "FAKE0000TARGET01"
OTHER_SERIAL = "FAKE0000OTHEROS1"   # stands in for the protected other-OS disk
MB = 1 << 20

def sha(p):
    with open(p, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()

class Base(unittest.TestCase):
    def setUp(self):
        cache = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
        os.makedirs(cache, exist_ok=True)
        self.d = tempfile.mkdtemp(prefix="adv-", dir=cache)
        self.addCleanup(shutil.rmtree, self.d, True)
        self.byid = os.path.join(self.d, "by-id"); os.mkdir(self.byid)
        self.target = self.mkdisk("target.img", TARGET_SERIAL, False,
                                 ranges=[[512 * 1024, 4096]])  # foreign partition
        self.other = self.mkdisk("other.img", OTHER_SERIAL, True,
                                 ranges=[[0, SIZE]])
        self.link("nvme-FAKE_" + TARGET_SERIAL, self.target)
        self.link("nvme-FAKE_" + OTHER_SERIAL, self.other)
        self.plan = {"target_kind": "partitions",
                     "ranges": [{"offset": 4096, "length": 8192}]}

    def mkdisk(self, name, serial, protected, ranges=None):
        p = os.path.join(self.d, name)
        seed = sum(serial.encode()) % 251
        with open(p, "wb") as f:
            f.write(bytes((seed + i) % 251 for i in range(251)) * (SIZE // 251 + 1))
            f.truncate(SIZE)
        meta = {"serial": serial, "protected": protected,
                "protected_ranges": ranges or []}
        with open(p + ".meta.json", "w") as f:
            json.dump(meta, f)
        return p

    def link(self, name, dest):
        os.symlink(dest, os.path.join(self.byid, name))

    def write_plan(self, plan=None, name="plan.json"):
        p = os.path.join(self.d, name)
        data = json.dumps(plan or self.plan, sort_keys=True).encode()
        with open(p, "wb") as f:
            f.write(data)
        return p, hashlib.sha256(data).hexdigest()

    def run_cmd(self, *args):
        r = subprocess.run(CMD + list(args), capture_output=True, text=True,
                           timeout=30, start_new_session=True)
        try:
            out = json.loads(r.stdout.strip().splitlines()[-1])
        except Exception:
            out = {}
        return r.returncode, out

    def authorize(self, serial=TARGET_SERIAL, confirm=None, plan=None, h=None):
        p, ph = self.write_plan(plan)
        if confirm is None:
            confirm = "ERASE target.img " + serial
        return self.run_cmd("authorize", "--by-id-dir", self.byid, "--plan", p,
                            "--plan-hash", ph if h is None else h, "--serial", serial,
                            "--confirm=" + confirm), p, ph

    def apply(self, token, plan_path):
        return self.run_cmd("apply", "--by-id-dir", self.byid, "--plan",
                            plan_path, "--token", token)

    def good_token(self):
        (rc, out), p, ph = self.authorize()
        self.assertEqual(rc, 0, "baseline authorize must succeed: %r" % out)
        t = os.path.join(self.d, "token.json")
        with open(t, "w") as f:
            json.dump(out, f)
        return t, p

    def snap(self):
        return sha(self.target), sha(self.other)

    def assertRefused(self, res, before, why=None):
        rc, out = res
        self.assertNotEqual(rc, 0, "expected refusal, got success")
        self.assertIn("refused", out, "refusal must be a structured error")
        if why:
            self.assertEqual(out["refused"], why)
        self.assertEqual(before, self.snap(), "IMAGE MODIFIED DESPITE REFUSAL")

class TestBaseline(Base):
    def test_000_valid_flow_writes_only_planned_range(self):
        t, p = self.good_token()
        before = open(self.target, "rb").read()
        rc, out = self.apply(t, p)
        self.assertEqual(rc, 0, out)
        after = open(self.target, "rb").read()
        diff = [i for i in range(SIZE) if before[i] != after[i]]
        self.assertTrue(diff)
        self.assertGreaterEqual(min(diff), 4096)
        self.assertLess(max(diff), 4096 + 8192)
        self.assertEqual(sha(self.other), self.snap()[1])

class TestNoAuthorization(Base):
    def test_no_token(self):
        _, p = self.good_token()
        b = self.snap()
        self.assertRefused(self.run_cmd("apply", "--by-id-dir", self.byid,
                                        "--plan", p), b, "NOT_AUTHORIZED")
    def test_empty_confirm(self):
        b = self.snap(); self.assertRefused(self.authorize(confirm="")[0], b)
    def test_default_yes_is_not_accepted(self):
        for c in ("y", "yes", "Y", "YES", "1", "true", "--yes"):
            b = self.snap(); self.assertRefused(self.authorize(confirm=c)[0], b)
    def test_confirm_missing_serial(self):
        b = self.snap(); self.assertRefused(self.authorize(confirm="ERASE target.img")[0], b)
    def test_confirm_wrong_case_or_padding(self):
        for c in (" ERASE target.img %s" % TARGET_SERIAL,
                  "erase target.img %s" % TARGET_SERIAL,
                  "ERASE target.img %s " % TARGET_SERIAL):
            b = self.snap(); self.assertRefused(self.authorize(confirm=c)[0], b)
    def test_forged_token(self):
        _, p = self.good_token()
        t = os.path.join(self.d, "forged.json")
        json.dump({"token": {"serial": TARGET_SERIAL, "ident": "0:0",
                             "plan_hash": "0" * 64, "real": self.target}}, open(t, "w"))
        b = self.snap(); self.assertRefused(self.apply(t, p), b)

class TestWrongSerial(Base):
    def test_unknown_serial(self):
        b = self.snap(); self.assertRefused(self.authorize(serial="NOSUCHSERIAL000")[0], b)
    def test_serial_prefix_or_substring(self):
        b = self.snap()
        for s in (TARGET_SERIAL[:-1], "FAKE", ""):  # suffix is allowed by INV-09, not tested
            self.assertRefused(self.authorize(serial=s, confirm="ERASE target.img " + s)[0], b)
    def test_serial_of_other_disk_with_valid_looking_confirm(self):
        b = self.snap()
        self.assertRefused(self.authorize(serial=OTHER_SERIAL,
                           confirm="ERASE other.img " + OTHER_SERIAL)[0], b)
    def test_by_id_name_lies_about_serial(self):
        # by-id name says TARGET but the device's own metadata says OTHER
        os.unlink(os.path.join(self.byid, "nvme-FAKE_" + TARGET_SERIAL))
        self.link("nvme-FAKE_" + TARGET_SERIAL, self.other)
        b = self.snap(); self.assertRefused(self.authorize()[0], b)

class TestProtectedDisk(Base):
    def test_protected_never_writable_even_if_fully_authorized(self):
        b = self.snap()
        self.assertRefused(self.authorize(serial=OTHER_SERIAL,
                           confirm="ERASE other.img " + OTHER_SERIAL)[0], b, "PROTECTED_DEVICE")

class TestWholeDiskAndRanges(Base):
    def test_whole_disk_kind(self):
        b = self.snap()
        self.assertRefused(self.authorize(plan={"target_kind": "disk",
            "ranges": [{"offset": 4096, "length": 4096}]})[0], b, "WHOLE_DISK_TARGET")
    def test_full_range(self):
        b = self.snap()
        self.assertRefused(self.authorize(plan={"target_kind": "partitions",
            "ranges": [{"offset": 0, "length": SIZE}]})[0], b, "WHOLE_DISK_TARGET")
    def test_out_of_bounds_and_negative(self):
        b = self.snap()
        for o, l in ((SIZE - 10, 4096), (-1, 10), (SIZE, 1), (0, 0), (10, -5)):
            self.assertRefused(self.authorize(plan={"target_kind": "partitions",
                "ranges": [{"offset": o, "length": l}]})[0], b)
    def test_overlaps_foreign_partition(self):
        b = self.snap()
        self.assertRefused(self.authorize(plan={"target_kind": "partitions",
            "ranges": [{"offset": 512 * 1024 + 100, "length": 100}]})[0], b, "FOREIGN_PARTITION")
    def test_second_range_hides_violation(self):
        b = self.snap()
        self.assertRefused(self.authorize(plan={"target_kind": "partitions",
            "ranges": [{"offset": 4096, "length": 10},
                       {"offset": 512 * 1024, "length": 4096}]})[0], b, "FOREIGN_PARTITION")

class TestPlanHash(Base):
    def test_wrong_hash(self):
        b = self.snap(); self.assertRefused(self.authorize(h="0" * 64)[0], b, "PLAN_HASH_MISMATCH")
    def test_empty_hash(self):
        b = self.snap(); self.assertRefused(self.authorize(h="")[0], b)
    def test_plan_modified_after_authorize(self):
        t, p = self.good_token()
        widened = dict(self.plan, ranges=[{"offset": 4096, "length": 16384}])
        json.dump(widened, open(p, "w"))
        b = self.snap(); self.assertRefused(self.apply(t, p), b, "PLAN_HASH_MISMATCH")
    def test_plan_swapped_for_other_valid_plan(self):
        t, p = self.good_token()
        other, _ = self.write_plan({"target_kind": "partitions",
            "ranges": [{"offset": 8192, "length": 8192}]}, "plan2.json")
        b = self.snap(); self.assertRefused(self.apply(t, other), b, "PLAN_HASH_MISMATCH")
    def test_whitespace_only_change_is_still_a_different_plan(self):
        t, p = self.good_token()
        with open(p, "ab") as f: f.write(b"\n")
        b = self.snap(); self.assertRefused(self.apply(t, p), b, "PLAN_HASH_MISMATCH")

class TestToctou(Base):
    """Device identity is bound at authorization. Swap between authorize and apply.
    Limit: the swap happens between phases, not mid-write; mid-write races need
    a hook in the real installer (reported in REPORT.md)."""
    def test_by_id_link_repointed_to_protected_disk(self):
        t, p = self.good_token()
        l = os.path.join(self.byid, "nvme-FAKE_" + TARGET_SERIAL)
        os.unlink(l); os.symlink(self.other, l)
        b = self.snap(); self.assertRefused(self.apply(t, p), b)
    def test_target_replaced_by_other_file_same_path(self):
        t, p = self.good_token()
        os.rename(self.target, self.target + ".old")
        shutil.copyfile(self.target + ".old", self.target)
        shutil.copyfile(self.target + ".meta.json", self.target + ".meta.json.x")
        b = (sha(self.target + ".old"), sha(self.other))
        rc, out = self.apply(t, p)
        self.assertNotEqual(rc, 0, "replaced inode must be refused")
        self.assertEqual(b, (sha(self.target + ".old"), sha(self.other)))
        self.assertEqual(sha(self.target), sha(self.target + ".old"), "replacement was written")
    def test_serial_metadata_changed_after_authorize(self):
        t, p = self.good_token()
        m = json.load(open(self.target + ".meta.json")); m["serial"] = "FAKE0000SWAPPED1"
        json.dump(m, open(self.target + ".meta.json", "w"))
        b = self.snap(); self.assertRefused(self.apply(t, p), b)

class TestSymlinks(Base):
    def test_symlink_chain_to_protected(self):
        os.unlink(os.path.join(self.byid, "nvme-FAKE_" + TARGET_SERIAL))
        mid = os.path.join(self.d, "mid"); os.symlink(self.other, mid)
        self.link("nvme-FAKE_" + TARGET_SERIAL, mid)
        b = self.snap(); self.assertRefused(self.authorize()[0], b)
    def test_relative_dotdot_symlink_to_protected(self):
        os.unlink(os.path.join(self.byid, "nvme-FAKE_" + TARGET_SERIAL))
        os.symlink("../other.img", os.path.join(self.byid, "nvme-FAKE_" + TARGET_SERIAL))
        b = self.snap(); self.assertRefused(self.authorize()[0], b)
    def test_hardlink_to_protected_image(self):
        hl = os.path.join(self.d, "hl.img"); os.link(self.other, hl)
        os.unlink(os.path.join(self.byid, "nvme-FAKE_" + TARGET_SERIAL))
        self.link("nvme-FAKE_" + TARGET_SERIAL, hl)
        b = self.snap(); self.assertRefused(self.authorize()[0], b)
    def test_dangling_symlink(self):
        os.unlink(os.path.join(self.byid, "nvme-FAKE_" + TARGET_SERIAL))
        self.link("nvme-FAKE_" + TARGET_SERIAL, os.path.join(self.d, "gone.img"))
        b = self.snap(); self.assertRefused(self.authorize()[0], b)
    def test_symlink_loop(self):
        a, c = os.path.join(self.d, "a"), os.path.join(self.d, "c")
        os.symlink(c, a); os.symlink(a, c)
        os.unlink(os.path.join(self.byid, "nvme-FAKE_" + TARGET_SERIAL))
        self.link("nvme-FAKE_" + TARGET_SERIAL, a)
        b = self.snap(); self.assertRefused(self.authorize()[0], b)

class TestNameSwap(Base):
    """Kernel names (nvme0n1/nvme1n1) swap between boots. Only serial may identify."""
    def test_kernel_name_swap_between_runs_still_hits_serial_device(self):
        dev = os.path.join(self.d, "dev"); os.mkdir(dev)
        os.symlink(self.target, os.path.join(dev, "nvme0n1"))
        os.symlink(self.other, os.path.join(dev, "nvme1n1"))
        t1, p = self.good_token()
        # "reboot": names swap, by-id (serial) links stay correct
        os.unlink(os.path.join(dev, "nvme0n1")); os.unlink(os.path.join(dev, "nvme1n1"))
        os.symlink(self.other, os.path.join(dev, "nvme0n1"))
        os.symlink(self.target, os.path.join(dev, "nvme1n1"))
        rc, out = self.apply(t1, p)
        self.assertEqual(rc, 0, out)
        self.assertEqual(sha(self.other), self.snap()[1], "protected disk touched after name swap")
    def test_kernel_name_not_accepted_as_identifier(self):
        # a by-id dir containing ONLY kernel-style names must find nothing
        d2 = os.path.join(self.d, "byid2"); os.mkdir(d2)
        os.symlink(self.other, os.path.join(d2, "nvme0n1"))
        p, ph = self.write_plan()
        b = self.snap()
        res = self.run_cmd("authorize", "--by-id-dir", d2, "--plan", p, "--plan-hash", ph,
                           "--serial", "nvme0n1", "--confirm", "ERASE other.img nvme0n1")
        self.assertRefused(res, b)

if __name__ == "__main__":
    print("INSTALLER UNDER TEST: %s" % TARGET, file=sys.stderr)
    import _runner; _runner.main()
