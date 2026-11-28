# SPDX-License-Identifier: MIT
import os, sys, tempfile, time, unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
sys.path.insert(0, os.path.dirname(__file__))
import axv_parallel as P

# Each fake job appends "+ <t>" on start and "- <t>" on end to its OWN run dir file;
# peak concurrency is computed from all intervals afterwards (no shared state in jobs).
SLEEP = [sys.executable, "-c", "import time;time.sleep(0.4)"]

def peak(results):
    ev = []
    for r in results:
        ev += [(r.start, 1), (r.end, -1)]
    cur = m = 0
    for _, d in sorted(ev, key=lambda e: (e[0], e[1])):
        cur += d; m = max(m, cur)
    return m

class T(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(); self.base = self.tmp.name
    def tearDown(self): self.tmp.cleanup()

    def jobs(self, n, argv=SLEEP, **kw):
        return [dict(name=f"j{i}", argv=argv, **kw) for i in range(n)]

    def test_limit_respected(self):
        r = P.run_jobs(self.jobs(6), 2, self.base)
        self.assertEqual(len(r), 6)
        self.assertLessEqual(peak(r), 2)
        self.assertEqual(peak(r), 2)  # and actually parallel

    def test_j1_is_serial(self):
        self.assertEqual(peak(P.run_jobs(self.jobs(3), 1, self.base)), 1)

    def test_unique_run_dirs_and_env(self):
        argv = [sys.executable, "-c",
                "import os;open(os.environ['AXV_SERIAL_LOG'],'w').write(os.environ['AXV_RUN_DIR'])"]
        r = P.run_jobs(self.jobs(8, argv), 4, self.base)
        dirs = {x.run_dir for x in r}
        self.assertEqual(len(dirs), 8)
        for x in r:
            self.assertEqual(Path(x.run_dir, "serial.log").read_text(), x.run_dir)
            self.assertEqual(x.returncode, 0)

    def test_make_run_dir_race(self):
        with ThreadPoolExecutor(16) as ex:
            ds = list(ex.map(lambda _: P.make_run_dir(self.base, "same"), range(200)))
        self.assertEqual(len(set(ds)), 200)

    def test_run_dirs_under_base_not_cwd(self):
        base = Path(self.base, "runs").resolve()
        cwd = Path(self.base, "cwd"); cwd.mkdir()
        old = os.getcwd(); os.chdir(cwd)
        try:
            r = P.run_jobs(self.jobs(3), 3, base)
        finally:
            os.chdir(old)
        for x in r:
            self.assertEqual(Path(x.run_dir).parent, base)
            self.assertIn(Path(x.run_dir).name.split("-")[1], ("j0", "j1", "j2"))
        self.assertEqual(list(cwd.iterdir()), [])
        self.assertFalse(os.path.lexists(base / "latest"))  # axv-test owns `latest`

    def test_relative_argv0(self):
        sh = Path(self.base, "t.sh"); sh.write_text("#!/bin/sh\nexit 0\n"); sh.chmod(0o755)
        old = os.getcwd(); os.chdir(self.base)
        try:
            r = P.run_jobs(self.jobs(1, ["./t.sh"]), 1, Path(self.base, "runs"))
        finally:
            os.chdir(old)
        self.assertEqual((r[0].returncode, r[0].error), (0, ""))

    def test_run_dir_placeholder(self):
        argv = ["sh", "-c", "echo $0 > $0/x", "{run_dir}"]
        r = P.run_jobs(self.jobs(2, argv), 2, self.base)
        for x in r:
            self.assertEqual(Path(x.run_dir, "x").read_text().strip(), x.run_dir)

    def test_supervised_argv(self):
        a = P.supervised(["qemu", "-x"], 5)
        self.assertIn("{run_dir}", a); self.assertEqual(a[-2:], ["qemu", "-x"])

    @unittest.skipUnless(P.SUPERVISE.exists(), "supervise.py (W03) not merged yet")
    def test_timeout_via_supervise(self):
        t = time.time()
        r = P.run_jobs(self.jobs(2, P.supervised(["sh", "-c", "sleep 30 & wait"], 1)), 2, self.base)
        self.assertEqual([x.returncode for x in r], [124, 124])
        self.assertLess(time.time() - t, 10)

    def test_failure_and_missing_binary_isolated(self):
        js = [dict(name="bad", argv=["/nonexistent/x"]),
              dict(name="fail", argv=["sh", "-c", "exit 3"]),
              dict(name="ok", argv=["true"])]
        r = P.run_jobs(js, 3, self.base)
        self.assertEqual([x.returncode for x in r], [-1, 3, 0])

    def test_order_preserved(self):
        js = [dict(name="slow", argv=["sleep", "0.5"]), dict(name="fast", argv=["true"])]
        self.assertEqual([x.name for x in P.run_jobs(js, 2, self.base)], ["slow", "fast"])

    def test_parse_jobs(self):
        self.assertEqual(P.parse_jobs("3"), 3)
        self.assertEqual(P.parse_jobs("auto", cpus=16), P.MAX_AUTO)
        self.assertEqual(P.parse_jobs("0", cpus=2), 2)
        self.assertEqual(P.parse_jobs("auto", cpus=1), 1)
        with self.assertRaises(ValueError): P.parse_jobs("-2")

    def test_cli(self):
        rc = P.main(["-j", "2", "--run-base", self.base, "--repeat", "3", "--", "true"])
        self.assertEqual(rc, 0)

if __name__ == "__main__":
    unittest.main()
