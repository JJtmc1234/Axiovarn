# SPDX-License-Identifier: MIT
"""Consume the shared protected-list vectors (tests/installer/vectors/protected-list.json, from W05)
with W04's code: authparse.protected_set / check_typed and apply_driver.read_protected_list.
HOST-TESTED, temp files under ~/.cache/axiovarn/scratch/."""
import importlib.util, json, os, shutil, sys, tempfile, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.join(HERE, "..", "..", "..", "tools", "installer")
VEC = os.path.join(HERE, "..", "vectors", "protected-list.json")
sys.dont_write_bytecode = True


def load(name, fn):
    spec = importlib.util.spec_from_file_location(name, os.path.join(TOOLS, fn))
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m); return m


auth, drv = load("authparse", "authparse.py"), load("apply_driver", "apply_driver.py")
with open(VEC) as f:
    V = json.load(f)
DEV = "nvme-FAKE_Disk_X-S1"


def expand(c):
    if isinstance(c, str):
        return c
    if "lines" in c:
        return "".join(c["lines"].format(i=i) + "\n" for i in range(c["count"]))
    return c["prefix"] + c["repeat"] * c["times"] + c["suffix"]


class T(unittest.TestCase):
    def test_file_vectors_through_driver(self):
        base = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch")); os.makedirs(base, exist_ok=True)
        d = tempfile.mkdtemp(prefix="vec-", dir=base); self.addCleanup(shutil.rmtree, d, True)
        for v in V["file_vectors"]:
            path = os.path.join(d, "list")
            with open(path, "wb") as f:
                f.write(expand(v["content"]).encode())
            if not v["accept"]:
                with self.assertRaises(drv.Refused, msg=v["name"]) as cm:
                    drv.read_protected_list(path)
                self.assertEqual(cm.exception.code, "PROTECTED_LIST_INVALID", v["name"])
                continue
            got = drv.read_protected_list(path)
            if "set_repeat" in v:
                want = {v["set_repeat"]["repeat"] * v["set_repeat"]["times"]}
            elif "set_count" in v:
                self.assertEqual(len(got), v["set_count"], v["name"]); continue
            else:
                want = set(v["set"])
            if not want:
                self.assertEqual(type(got).__name__, "_NoProtected", v["name"])   # only an explicit !none is "nothing protected"
            else:
                self.assertEqual(set(got), want, v["name"])

    def test_missing_file_and_no_path(self):
        with self.assertRaises(drv.Refused) as cm:
            drv.read_protected_list(None)
        self.assertEqual(cm.exception.code, "NO_PROTECTED_LIST")
        with self.assertRaises(drv.Refused) as cm:
            drv.read_protected_list("/nonexistent/list.txt")
        self.assertEqual(cm.exception.code, "PROTECTED_LIST_INVALID")

    @staticmethod
    def val(x):
        return auth.NO_PROTECTED if x in ("NO_PROTECTED", "!none") else x

    def test_match_vectors_exact_equality(self):
        for v in V["match_vectors"]:
            lst = self.val(v["list"])
            line = auth.expected_phrase("format", DEV, v["device_serial"])
            if v["protected"]:
                with self.assertRaises(auth.AuthError, msg=v):
                    auth.check_typed(line, "format", DEV, v["device_serial"], lst)
            else:
                self.assertTrue(auth.check_typed(line, "format", DEV, v["device_serial"], lst), v)

    def test_api_type_vectors(self):
        for v in V["api_type_vectors"]:
            line = auth.expected_phrase("format", DEV, "S2")
            vals = [self.val(v["value"]) if v.get("sentinel") else v["value"]]
            for t in v.get("also_types", []):
                vals.append({"tuple": tuple, "set": set, "frozenset": frozenset}[t](v["value"]))
            for val in vals:
                if v["accept"] is True:
                    self.assertTrue(auth.check_typed(line, "format", DEV, "S2", val), v["kind"])
                else:   # False, or "none": apply side refuses
                    with self.assertRaises(auth.AuthError, msg=v["kind"]):
                        auth.check_typed(line, "format", DEV, "S2", val)
        self.assertTrue(auth.dry_run_warnings(None))      # dry run only warns


if __name__ == "__main__":
    unittest.main()
