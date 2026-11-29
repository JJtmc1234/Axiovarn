# SPDX-License-Identifier: MIT
"""AXIOVARN_OWN (detect.py, T038) must never be treated as "ours, safe to erase" by plan.py / apply_driver.py.
Fact checked in code: both tools key only on the exact owner string "axiovarn" (created by this plan). detect.owner_for_class maps
AXIOVARN_OWN to "axiovarn-previous", which is foreign for them. HOST-TESTED, fake images / pure data, no device.
"""
import copy, hashlib, importlib.util, json, os, shutil, subprocess, sys, tempfile, unittest
import _paths  # noqa: F401
import detect, plan as P, authparse as auth

TOOLS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools", "installer")
MiB = 1 << 20
GiB = 1 << 30


def load(name):
    s = importlib.util.spec_from_file_location(name, os.path.join(TOOLS, name + ".py"))
    m = importlib.util.module_from_spec(s)
    s.loader.exec_module(m)
    return m


AD = load("apply_driver")


def plan_with(owner, extra):
    return {"schema": P.SCHEMA,
            "device": {"by_id": "/dev/disk/by-id/FAKE-TARGET-0001", "serial": "FAKE-TARGET-0001",
                       "size_bytes": 100 * GiB, "sector_size": 512, "table": "gpt"},
            "authorized_device_serial": "FAKE-TARGET-0001",
            "before": [{"id": "p1", "start": MiB, "size": 512 * MiB, "owner": "esp"},
                       {"id": "p2", "start": 513 * MiB, "size": 8 * MiB, "owner": owner}],
            "operations": extra}


class OwnClass(unittest.TestCase):
    def test_mapping_never_axiovarn(self):
        self.assertEqual(detect.owner_for_class("AXIOVARN_OWN"), "axiovarn-previous")
        for c in list(detect.OWNER_BY_CLASS) + ["UNKNOWN", "SOMETHING_NEW", None]:
            self.assertNotEqual(detect.owner_for_class(c), "axiovarn", c)
        self.assertEqual(detect.owner_for_class("UNKNOWN"), "unknown")       # unchanged foreign/unknown handling
        self.assertEqual(detect.owner_for_class("WINDOWS_SYSTEM"), "foreign-windows")

    def test_delete_needs_confirm_destroy_owner(self):
        o = detect.owner_for_class("AXIOVARN_OWN")
        with self.assertRaises(P.PlanError):
            P.validate_and_apply(plan_with(o, [{"op": "delete", "target": "p2"}]), P.NO_PROTECTED)
        with self.assertRaises(P.PlanError):                                 # the owner "axiovarn" confirmation is not accepted
            P.validate_and_apply(plan_with(o, [{"op": "delete", "target": "p2", "confirm_destroy_owner": "axiovarn"}]), P.NO_PROTECTED)
        after, findings = P.validate_and_apply(
            plan_with(o, [{"op": "delete", "target": "p2", "confirm_destroy_owner": o}]), P.NO_PROTECTED)
        self.assertTrue(any(f[0] == "OVERRIDE" for f in findings), findings)   # shown as an owner override

    def test_other_ops_refused(self):
        o = detect.owner_for_class("AXIOVARN_OWN")
        with self.assertRaises(P.PlanError):                                  # pre-existing partition is not formattable
            P.validate_and_apply(plan_with(o, [{"op": "format", "target": "p2", "fs": "ext4"}]), P.NO_PROTECTED)
        with self.assertRaises(P.PlanError):                                  # wipe-table refused while it exists
            P.validate_and_apply(plan_with(o, [{"op": "wipe-table", "confirm_wipe_serial": "FAKE-TARGET-0001"}]), P.NO_PROTECTED)

    def test_apply_driver_counts_it_as_foreign_delete(self):
        o = detect.owner_for_class("AXIOVARN_OWN")
        pl = plan_with(o, [{"op": "delete", "target": "p2", "confirm_destroy_owner": o}])
        self.assertEqual(AD.foreign_deletes(pl), [("p2", o)])
        pl_own = plan_with("axiovarn", [{"op": "delete", "target": "p2"}])    # control: the only exempt owner string
        self.assertEqual(AD.foreign_deletes(pl_own), [])

    def test_authparse_handles_axiovarn_previous_exactly(self):
        """authparse treats the protection name as an opaque exact string: only the exact phrase for the exact owner,
        device, serial and partition authorizes; tokens do not transfer between owners or partitions; protected serials refused."""
        o = detect.owner_for_class("AXIOVARN_OWN")
        by_id, serial = "FAKE-TARGET-0001", "FAKE-TARGET-0001"      # authparse takes the bare by-id name
        line = auth.override_phrase(o, by_id, serial, "p2")
        self.assertTrue(auth.check_override_typed(line, o, by_id, serial, "p2", auth.NO_PROTECTED))
        for bad in (auth.override_phrase("axiovarn", by_id, serial, "p2"),      # the "ours" name is not accepted for it
                    auth.override_phrase(o, by_id, serial, "p3"), "", None, line + " ", "y"):
            with self.assertRaises(auth.AuthError):
                auth.check_override_typed(bad, o, by_id, serial, "p2", auth.NO_PROTECTED)
        with self.assertRaises(auth.AuthError):                                  # protected device: no override at all
            auth.check_override_typed(line, o, by_id, serial, "p2", {serial})
        reg = auth.TokenRegistry()
        tok = reg.issue_override(o, by_id, serial, "p2", "sha256:" + "0" * 64, protected_serials=auth.NO_PROTECTED)
        with self.assertRaises(auth.AuthError):                                  # wrong owner name: refused and token burned
            reg.consume_override(tok, "axiovarn", by_id, serial, "p2", "sha256:" + "0" * 64)
        with self.assertRaises(auth.AuthError):
            reg.consume_override(tok, o, by_id, serial, "p2", "sha256:" + "0" * 64)   # single use: already burned
        tok2 = reg.issue_override(o, by_id, serial, "p2", "sha256:" + "0" * 64, protected_serials=auth.NO_PROTECTED)
        with self.assertRaises(auth.AuthError):                                  # other partition: refused
            reg.consume_override(tok2, o, by_id, serial, "p3", "sha256:" + "0" * 64)
        tok3 = reg.issue_override(o, by_id, serial, "p2", "sha256:" + "0" * 64, protected_serials=auth.NO_PROTECTED)
        reg.consume_override(tok3, o, by_id, serial, "p2", "sha256:" + "0" * 64)     # control: the exact match works

    def test_cannot_relabel_existing_partition_as_ours(self):
        """End to end on a fake image: a plan whose `before` claims owner "axiovarn" (or "axiovarn-previous") for a pre-existing
        partition does not match the inspected disk state, so apply_driver refuses it as STALE and writes nothing.
        LIMIT (honest): apply_driver takes owners only from `mkfakedisk inspect`, which does not know AXIOVARN_OWN yet, so the
        "axiovarn-previous" delete path is proven only at plan/foreign_deletes level above, not through a full apply."""
        base = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
        os.makedirs(base, exist_ok=True)
        d = tempfile.mkdtemp(prefix="ownt-", dir=base)
        self.addCleanup(shutil.rmtree, d, True)
        mkf, drv = os.path.join(TOOLS, "mkfakedisk"), os.path.join(TOOLS, "apply_driver.py")
        byid = os.path.join(d, "by-id")
        subprocess.run([sys.executable, "-I", mkf, "create", "--preset", "win-linux-esp", "--out", d, "--by-id-dir", byid],
                       check=True, capture_output=True)
        img = os.path.join(d, "win-linux-esp.img")
        with open(os.path.join(d, "win-linux-esp.json")) as f:
            side = json.load(f)
        ins0 = json.loads(subprocess.run([sys.executable, "-I", mkf, "inspect", img], capture_output=True, text=True).stdout)["before"]
        none = os.path.join(d, "none.txt")
        with open(none, "w") as f:
            f.write("!none\n")

        def digest():
            with open(img, "rb") as f:
                return hashlib.sha256(f.read()).hexdigest()
        h0 = digest()
        for fake_owner in ("axiovarn", "axiovarn-previous"):
            ins = copy.deepcopy(ins0)
            ins[-1]["owner"] = fake_owner
            op = {"op": "delete", "target": ins[-1]["id"]}
            if fake_owner != "axiovarn":
                op["confirm_destroy_owner"] = fake_owner
            pl = {"schema": P.SCHEMA,
                  "device": {"by_id": "/dev/disk/by-id/" + side["by_id"], "serial": side["serial"], "size_bytes": side["size_bytes"],
                             "logical_sector": side["logical_sector"], "table": "gpt"},
                  "authorized_device_serial": side["serial"], "before": ins, "operations": [op]}
            pp = os.path.join(d, "plan.json")
            with open(pp, "w") as f:
                json.dump(pl, f)
            a = [sys.executable, "-I", drv, "apply", "--by-id-dir", byid, "--plan", pp, "--audit-log", os.path.join(d, "audit.log"),
                 "--plan-hash", P.plan_hash(pl), "--protected-serials", none, "--unattended",
                 "--authorize-device", side["by_id"], "--authorize-serial", side["serial"], "--authorize-op", "delete-partition"]
            r = subprocess.run(a, capture_output=True, text=True)
            self.assertNotEqual(r.returncode, 0, (fake_owner, r.stdout, r.stderr))
            out = json.loads(r.stdout)
            self.assertIn(out.get("refused"), ("STALE", "AUTH"), out)
            self.assertEqual(digest(), h0, fake_owner)       # nothing written


if __name__ == "__main__":
    unittest.main()
