# SPDX-License-Identifier: MIT
"""apply_driver loads the guard .so into its own process: it must be non-dumpable first. HOST-TESTED.
No fault is ever raised here. Scratch: private mkdtemp under $AXIOVARN_SCRATCH."""
import ctypes, importlib.util, os, resource, shutil, sys, tempfile, unittest

TOOLS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools", "installer")
BASE = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))


def load(name):
    spec = importlib.util.spec_from_file_location(name, os.path.join(TOOLS, name + ".py"))
    m = importlib.util.module_from_spec(spec); sys.modules[name] = m; spec.loader.exec_module(m); return m


def get_dumpable():
    libc = ctypes.CDLL(None)
    libc.prctl.argtypes = [ctypes.c_int, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong]
    return libc.prctl(3, 0, 0, 0, 0)


class T(unittest.TestCase):
    def setUp(self):
        os.makedirs(BASE, exist_ok=True)
        self.d = tempfile.mkdtemp(dir=BASE); self.addCleanup(shutil.rmtree, self.d, True)
        self.drv = load("apply_driver")

    def test_dumpable_zero_after_building_guard(self):
        old = os.environ.pop("APPLY_DRIVER_GUARD_CACHE", None)
        try:
            self.drv.build_guard(self.d)
        finally:
            if old is not None: os.environ["APPLY_DRIVER_GUARD_CACHE"] = old
        self.assertEqual(get_dumpable(), 0)
        self.assertEqual(resource.getrlimit(resource.RLIMIT_CORE), (0, 0))

    def test_refuses_when_readback_is_not_zero(self):
        calls = []
        def prctl(opt, *a): calls.append(opt); return 1 if opt == 3 else 0
        class Fake: pass
        f = Fake(); f.prctl = prctl
        with self.assertRaises(self.drv.Refused): self.drv.make_nondumpable(f)
        self.assertEqual(calls, [self.drv.PR_SET_DUMPABLE, self.drv.PR_GET_DUMPABLE])


if __name__ == "__main__":
    unittest.main()
