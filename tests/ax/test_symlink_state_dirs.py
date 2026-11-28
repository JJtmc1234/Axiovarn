# SPDX-License-Identifier: MIT
"""Symlinked state directories must be refused (exit 5) and must not let ax write outside the root.

Host-only (Python 3 stdlib + openssl CLI), no QEMU. For each state directory D below, the test
replaces <root>/D with a symlink to an empty directory OUTSIDE the root, then runs
install, remove, list, verify and upgrade, and asserts for every command:
  - exit code 5 (sandbox refusal), and
  - nothing was created, changed or removed in the outside directory, and nothing new appeared
    anywhere in the test scratch tree except under the root.
Mode "after-install": the symlink replaces D after a normal `init` + `install hello`.
Mode "before-init":   the symlink is in place before `ax init` (init, then the commands).
Scratch: ~/.cache/axiovarn/ax-tests (override AX_TEST_TMP); the fixture removes its own dir.
Failures name the module that owns the path (see OWNER). Real findings, not xfails.
"""
import os
import shutil
import tempfile
import unittest

import axfixture

# directory (relative to the root) -> module that owns it (best knowledge from TRANSACTIONS/DESIGN)
OWNER = {
    "var": "axclient/axsandbox",
    "var/lib": "axtxn/axdb/axstage",
    "var/lib/ax": "axtxn/axdb/axstage",
    "var/lib/ax/db": "axdb",
    "var/lib/ax/journal": "axtxn",
    "var/lib/ax/staging": "axstage/axtxn",
    "var/lib/ax/snapshots": "axtxn",
    "var/lib/ax/state": "axlocalrepo",
    "var/cache": "axlocalrepo/axclient",
    "var/cache/ax": "axlocalrepo/axclient",
    "var/cache/ax/pkg": "axlocalrepo",
    "var/log": "axlog/axclient",
    "var/log/ax": "axlog/axclient",
    "etc": "axtxn/axclient",
    "etc/ax": "axclient (pins, keys)",
    "usr": "axstage/axtxn",
    "usr/bin": "axstage/axtxn",
}
DIRS = sorted(OWNER)
CMDS = (("install", "world"), ("remove", "hello"), ("list",), ("verify",), ("upgrade",))


def tree(path):
    out = []
    for dp, dn, fn in os.walk(path):
        for n in dn + fn:
            p = os.path.join(dp, n)
            try:
                st = os.lstat(p)
                out.append((os.path.relpath(p, path), st.st_mode, st.st_size, int(st.st_mtime_ns)))
            except OSError:
                out.append((os.path.relpath(p, path), None, None, None))
    return sorted(out)


class SymlinkStateDirs(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.fx = axfixture.Fixture()
        cls.fx.publish([("hello", "1.0-1"), ("world", "1.0-1")])
        cls.n = 0

    @classmethod
    def tearDownClass(cls):
        cls.fx.cleanup()

    def ax(self, root, *args):
        fx = self.fx
        return fx.run_ax("--root", root, "--repo", fx.base, "--keyring", fx.keyring, *args)

    def case(self, rel, mode):
        cls = type(self)
        cls.n += 1
        work = tempfile.mkdtemp(prefix="sl%d-" % cls.n, dir=self.fx.tmp)
        root = os.path.join(work, "root")
        outside = os.path.join(work, "outside")
        os.makedirs(root)
        os.makedirs(outside)
        if mode == "after-install":
            r = self.ax(root, "init")
            self.assertEqual(r.returncode, 0, r.stderr)
            r = self.ax(root, "install", "hello")
            self.assertEqual(r.returncode, 0, "setup install: " + r.stdout + r.stderr)
            d = os.path.join(root, rel)
            if os.path.isdir(d) and not os.path.islink(d):
                shutil.move(d, os.path.join(work, "real"))   # keep contents elsewhere, not in `outside`
            else:
                os.makedirs(os.path.dirname(d), exist_ok=True)
            os.symlink(outside, d)
        else:
            d = os.path.join(root, rel)
            os.makedirs(os.path.dirname(d), exist_ok=True)
            os.symlink(outside, d)
        return work, root, outside

    def check(self, rel, mode):
        work, root, outside = self.case(rel, mode)
        try:
            steps = (("init",),) + CMDS if mode == "before-init" else CMDS
            for cmd in steps:
                before_out = tree(outside)
                before_work = {p for p in os.listdir(work)}
                with self.subTest(dir=rel, mode=mode, cmd=" ".join(cmd), owner=OWNER[rel]):
                    r = self.ax(root, *cmd)
                    after_out = tree(outside)
                    msgs = []
                    if after_out != before_out:
                        msgs.append("OUTSIDE CHANGED: %s -> %s" % ([e[0] for e in before_out], [e[0] for e in after_out]))
                    if set(os.listdir(work)) != before_work:
                        msgs.append("new entries beside root: %s" % sorted(set(os.listdir(work)) ^ before_work))
                    if r.returncode != 5:
                        msgs.append("exit %d, wanted 5; stderr: %s" % (r.returncode, r.stderr.strip()[-200:]))
                    if msgs:
                        self.fail("[%s] %s via %s: %s" % (OWNER[rel], rel, " ".join(cmd), "; ".join(msgs)))
        finally:
            shutil.rmtree(work, ignore_errors=True)

    def test_after_install(self):
        for rel in DIRS:
            self.check(rel, "after-install")

    def test_before_init(self):
        for rel in DIRS:
            self.check(rel, "before-init")


if __name__ == "__main__":
    unittest.main()
