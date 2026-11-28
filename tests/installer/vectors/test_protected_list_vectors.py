# SPDX-License-Identifier: MIT
"""Run the shared protected-list vectors against the Python parser (tools/installer/plan.py).
W08 runs the same file against wguard.c. Host-only; temp files in the scratch dir."""
import copy, json, os, shutil, sys, tempfile, unittest
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "..", "tools", "installer"))
sys.dont_write_bytecode = True
import plan

V = json.load(open(os.path.join(HERE, "protected-list.json")))


def expand(c):
    if isinstance(c, str):
        return c
    if "lines" in c:
        return "".join(c["lines"].format(i=i) + "\n" for i in range(c["count"])) + c.get("extra", "")
    return c["prefix"] + c["repeat"] * c["times"] + c["suffix"]


class Vectors(unittest.TestCase):
    def test_file_vectors(self):
        root = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")); os.makedirs(root, exist_ok=True)
        d = tempfile.mkdtemp(dir=root)
        try:
            for v in V["file_vectors"]:
                path = os.path.join(d, "list")
                with open(path, "wb") as f:
                    f.write(expand(v["content"]).encode())
                if v["accept"]:
                    got = plan.load_protected_file(path)
                    if v.get("set") == []:
                        self.assertIs(got, plan.NO_PROTECTED, v["name"]); continue
                    if "set_repeat" in v:
                        want = {v["set_repeat"]["repeat"] * v["set_repeat"]["times"]}
                    elif "set_count" in v:
                        self.assertEqual(len(got), v["set_count"], v["name"]); continue
                    else:
                        want = set(v["set"])
                    self.assertEqual(got, want, v["name"])
                else:
                    with self.assertRaises(plan.PlanError, msg=v["name"]):
                        plan.load_protected_file(path)
        finally:
            shutil.rmtree(d, ignore_errors=True)

    def test_match_vectors(self):
        for v in V["match_vectors"]:
            p = copy.deepcopy(plan._example()); p["device"]["serial"] = v["device_serial"]
            p["authorized_device_serial"] = v["device_serial"]
            p["device"]["by_id"] = "/dev/disk/by-id/FAKE-" + v["device_serial"]
            p["device"]["protected"] = bool(v["protected"])   # the plan must agree with the list (no lying flag)
            p["operations"] = [] if v["protected"] else p["operations"]
            lst = plan.NO_PROTECTED if v["list"] == "!none" else v["list"]
            plan.validate_and_apply(p, lst)                   # must not raise when flag matches the list
            if v["protected"]:
                p["device"]["protected"] = False
                with self.assertRaises(plan.PlanError, msg=v):
                    plan.validate_and_apply(p, lst)          # lying flag refused
            else:
                p["device"]["protected"] = False
                plan.validate_and_apply(p, lst)

    def test_api_type_vectors(self):
        p = plan._example(); h = plan.plan_hash(p)
        for v in V["api_type_vectors"]:
            val = plan.NO_PROTECTED if v.get("sentinel") else v["value"]
            for conv in [list] + [{"tuple": tuple, "set": set, "frozenset": frozenset}[n] for n in v.get("also_types", [])]:
                if v["accept"] is False and isinstance(val, list) and conv is not list:
                    with self.assertRaises(plan.PlanError, msg=v["kind"]):
                        plan.normalize_protected(conv(val))
            if v["accept"] is True:
                plan.normalize_protected(val)
            elif v["accept"] is False:
                with self.assertRaises(plan.PlanError, msg=v["kind"]):
                    plan.normalize_protected(val)
                with self.assertRaises(plan.PlanError, msg=v["kind"]):
                    plan.check_apply(p, h, p["before"], val)
            else:
                self.assertIsNone(plan.normalize_protected(val))
                with self.assertRaises(plan.PlanError):
                    plan.check_apply(p, h, p["before"], val)    # None: apply fails closed
                plan.validate_and_apply(p, val)                 # None: dry run only warns


if __name__ == "__main__":
    unittest.main()
