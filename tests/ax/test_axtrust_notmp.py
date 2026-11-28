# SPDX-License-Identifier: MIT
"""No ax tool may write under /tmp (L12 rule, T039).

Runs a sign/verify/revoked-list round trip in a child interpreter with TMPDIR
pointing at a directory that does not exist: any use of tempfile's default dir
fails, and an audit hook also reports any file or directory created under /tmp
outside the test's own scratch tree. Host-run only.
Run: python3 -m unittest tests/ax/test_axtrust_notmp.py  (from tests/ax)
"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.join(os.path.dirname(os.path.dirname(HERE)), "tools", "ax")


def scratch_base():
    base = os.path.expanduser(os.environ.get("AX_TEST_TMP", "~/.cache/axiovarn/ax-tests"))
    os.makedirs(base, exist_ok=True)
    return base


CHILD = r'''
import os, sys
sys.dont_write_bytecode = True
sys.path.insert(0, %(tools)r)
allowed = os.path.realpath(%(allowed)r)
bad = []
def hook(ev, args):
    p = None
    if ev == "open":
        path, mode, flags = args
        if isinstance(path, int):
            return
        if isinstance(flags, int) and flags & (os.O_WRONLY | os.O_RDWR | os.O_CREAT):
            p = os.fsdecode(path)
    elif ev in ("os.mkdir", "tempfile.mkdtemp", "tempfile.mkstemp"):
        p = os.fsdecode(args[0])
    if p is None:
        return
    rp = os.path.realpath(p) if os.path.isabs(p) else p
    if (rp == "/tmp" or rp.startswith("/tmp/")) and not rp.startswith(allowed + os.sep):
        bad.append(p)
sys.addaudithook(hook)
import axtrust as t
w = os.environ["WORK"]
key = os.path.join(w, "k.pem"); pub = os.path.join(w, "k.pub")
kid = t.generate_key(key); t.export_public(key, pub)
ring = t.Keyring(os.path.join(w, "keys"))
ring.add_trusted(pub, "k", "root")
f = os.path.join(w, "INDEX"); open(f, "w").write("x\n")
assert t.sign_file(f, key) == kid
assert t.verify_file(f, keyring=ring) == kid
rv = os.path.join(w, "REVOKED")
open(rv, "w").write("axrevoked 1\nSerial: 1\nDate: 2026-11-28T12:00:00Z\n\n" + "0" * 64 + " 2026-11-28 test\n")
t.sign_file(rv, key)
assert t.load_revoked(rv, ring).serial == 1
print("BAD", bad)
sys.exit(1 if bad else 0)
'''


class NoTmp(unittest.TestCase):
    def setUp(self):
        self.T = tempfile.mkdtemp(prefix="axnotmp-", dir=scratch_base())
        self.addCleanup(shutil.rmtree, self.T, True)
        os.makedirs(os.path.join(self.T, "work"))
        os.makedirs(os.path.join(self.T, "home"))

    def run_child(self, extra_env):
        env = {k: v for k, v in os.environ.items() if k not in ("AX_TMPDIR", "TMPDIR", "TEMP", "TMP")}
        env.update(HOME=os.path.join(self.T, "home"), WORK=os.path.join(self.T, "work"),
                   TMPDIR=os.path.join(self.T, "does-not-exist"), PYTHONDONTWRITEBYTECODE="1")
        env.update(extra_env)
        code = CHILD % {"tools": TOOLS, "allowed": self.T}
        return subprocess.run([sys.executable, "-I", "-c", code], env=env, capture_output=True, text=True)

    def test_default_scratch_is_not_tmp(self):
        p = self.run_child({})
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertTrue(os.path.isdir(os.path.join(self.T, "home", ".cache", "axiovarn", "ax-tests")))
        self.assertEqual(os.listdir(os.path.join(self.T, "home", ".cache", "axiovarn", "ax-tests")), [])

    def test_ax_tmpdir_is_used_and_cleaned(self):
        d = os.path.join(self.T, "scratch")
        os.makedirs(d)
        p = self.run_child({"AX_TMPDIR": d})
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(os.listdir(d), [])

    def test_missing_ax_tmpdir_is_an_error_not_a_fallback(self):
        p = self.run_child({"AX_TMPDIR": os.path.join(self.T, "nope")})
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("AX_TMPDIR", p.stderr)


if __name__ == "__main__":
    unittest.main()
