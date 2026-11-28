# SPDX-License-Identifier: MIT
"""TST-180..TST-192 run the independent C tests for tools/installer/wguard (wguard_indep.c).
Builds with cc (ASan+UBSan) in a scratch dir under ~/.cache/axiovarn/scratch, runs on image
files only. Host-tested. Set AXIOVARN_INSTALLER_TOOLS to test a sibling worktree."""
import os, re, shutil, subprocess, tempfile, unittest
import _paths

HERE = os.path.dirname(os.path.abspath(__file__))
WG = os.path.dirname(_paths.find("wguard/wguard.c"))


class WGuardC(unittest.TestCase):
    def test_180_to_191_wguard_independent_suite(self):
        """TST-180 INV-19 INV-20 INV-21 INV-22 INV-04 INV-05 INV-07 INV-40 (suite TST-180..TST-192)"""
        cc = shutil.which("cc") or shutil.which("gcc")
        self.assertTrue(cc, "no C compiler")
        self.assertTrue(os.path.exists(os.path.join(WG, "wguard.c")), f"no wguard.c in {WG}")
        base = os.path.expanduser(os.environ.get("AXIOVARN_SCRATCH", "~/.cache/axiovarn/scratch"))
        os.makedirs(base, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=base) as d:
            exe = os.path.join(d, "wg_indep")
            b = subprocess.run([cc, "-Wall", "-Wextra", "-Werror=implicit-function-declaration", "-Werror=incompatible-pointer-types",
                                "-Werror=int-conversion", "-O1", "-g", "-fsanitize=address,undefined", f"-I{WG}",
                                "-o", exe, os.path.join(WG, "wguard.c"), os.path.join(HERE, "wguard_indep.c"), os.path.join(HERE, "nodump.c")],
                               capture_output=True, text=True, timeout=120)
            self.assertEqual(b.returncode, 0, b.stderr)
            env = dict(os.environ, WG_TMP=d, ASAN_OPTIONS="disable_coredump=1:abort_on_error=0",
                       UBSAN_OPTIONS="abort_on_error=0")
            import resource, time
            since = time.strftime("%Y-%m-%d %H:%M:%S")
            nocore = lambda: resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
            r = subprocess.run([exe], capture_output=True, text=True, timeout=120, env=env, preexec_fn=nocore)
            # Core dump check: an entry whose exe is under our scratch dir is ours. Other sessions' dumps are ignored.
            if shutil.which("coredumpctl"):
                cd = subprocess.run(["coredumpctl", "list", "--no-pager", "--since", since], capture_output=True, text=True, timeout=60)
                ours = [l for l in cd.stdout.splitlines() if d in l]
                self.assertEqual(ours, [], "core dump of our test binary:\n" + "\n".join(ours))
            m = re.search(r"RESULT run=(\d+) failed=(\d+)", r.stdout)
            self.assertTrue(m, "no RESULT line:\n" + r.stdout + r.stderr)
            self.assertGreater(int(m.group(1)), 100)
            self.assertEqual((r.returncode, int(m.group(2))), (0, 0), r.stdout + r.stderr)


if __name__ == "__main__":
    unittest.main()
