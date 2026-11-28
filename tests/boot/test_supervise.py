import json
import os
import signal
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SUP = os.path.join(HERE, "supervise.py")


def run(timeout, cmd, extra=(), **kw):
    d = tempfile.mkdtemp(prefix="supervise-test-")
    p = subprocess.run([sys.executable, SUP, "--timeout", str(timeout),
                        "--run-dir", d, "--grace", "0.5", *extra, "--", *cmd],
                       capture_output=True, text=True, timeout=30, **kw)
    try:
        with open(os.path.join(d, "supervise.json")) as f:
            summ = json.load(f)
    except OSError:
        summ = None
    return p, summ, d


def alive(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    try:  # zombies are not "running"
        with open("/proc/%d/stat" % pid) as f:
            return f.read().rsplit(")", 1)[1].split()[0] != "Z"
    except OSError:
        return False


class Supervise(unittest.TestCase):
    def test_ok(self):
        p, s, _ = run(5, ["true"])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(s["result"], "ok")

    def test_nonzero_is_crash_126(self):
        p, s, _ = run(5, ["sh", "-c", "exit 3"])
        self.assertEqual(p.returncode, 126)
        self.assertEqual(s["child_exit"], 3)

    def test_ok_codes_accepts_debug_exit(self):
        p, _, _ = run(5, ["sh", "-c", "exit 33"], ["--ok-codes", "0,33"])
        self.assertEqual(p.returncode, 0)

    def test_child_125_passes_through(self):
        p, s, _ = run(5, ["sh", "-c", "exit 125"])
        self.assertEqual(p.returncode, 125)
        self.assertEqual(s["result"], "harness-error")

    def test_debug_exit_failure_35_is_126(self):
        p, _, _ = run(5, ["sh", "-c", "exit 35"], ["--ok-codes", "0,33"])
        self.assertEqual(p.returncode, 126)

    def test_signal_death_is_126(self):
        p, s, _ = run(5, ["sh", "-c", "kill -SEGV $$"])
        self.assertEqual(p.returncode, 126)
        self.assertEqual(s["child_exit"], -signal.SIGSEGV)

    def test_timeout_124_and_fast(self):
        t = time.monotonic()
        p, s, _ = run(1, ["sleep", "60"])
        self.assertEqual(p.returncode, 124)
        self.assertEqual(s["result"], "timeout")
        self.assertLess(time.monotonic() - t, 10)

    def test_timeout_kills_grandchildren_even_if_sigterm_ignored(self):
        d = tempfile.mkdtemp()
        pidf = os.path.join(d, "pids")
        script = ("trap '' TERM; (trap '' TERM; sleep 60 & echo $! >> %s; wait) & "
                  "sleep 60 & echo $! >> %s; wait" % (pidf, pidf))
        p, s, _ = run(1, ["sh", "-c", script])
        self.assertEqual(p.returncode, 124)
        self.assertTrue(s["teardown_clean"])
        time.sleep(0.2)
        with open(pidf) as f:
            pids = [int(x) for x in f.read().split()]
        self.assertTrue(pids)
        for pid in pids:
            self.assertFalse(alive(pid), "pid %d survived" % pid)

    def test_leftover_background_child_killed_after_normal_exit(self):
        d = tempfile.mkdtemp()
        pidf = os.path.join(d, "pid")
        p, s, _ = run(5, ["sh", "-c", "sleep 60 & echo $! > %s" % pidf])
        self.assertEqual(p.returncode, 0)
        time.sleep(0.2)
        with open(pidf) as f:
            self.assertFalse(alive(int(f.read())))

    def test_missing_command_125(self):
        p, _, _ = run(5, ["/nonexistent/qemu"])
        self.assertEqual(p.returncode, 125)

    def test_bad_args_125(self):
        p = subprocess.run([sys.executable, SUP, "--timeout", "1"],
                           capture_output=True, text=True)
        self.assertEqual(p.returncode, 125)
        p = subprocess.run([sys.executable, SUP, "--timeout", "0",
                            "--run-dir", "/tmp/x-sup", "--", "true"],
                           capture_output=True, text=True)
        self.assertEqual(p.returncode, 125)

    def test_run_dir_unusable_125(self):
        r = subprocess.run([sys.executable, SUP, "--timeout", "1", "--run-dir",
                            "/proc/nope/x", "--", "true"], capture_output=True)
        self.assertEqual(r.returncode, 125)

    def test_sigterm_to_supervisor_tears_down(self):
        d = tempfile.mkdtemp()
        sup = subprocess.Popen([sys.executable, SUP, "--timeout", "60",
                                "--run-dir", d, "--grace", "0.5", "--",
                                "sh", "-c", "sleep 60 & echo $! > %s/pid; wait" % d],
                               stderr=subprocess.DEVNULL)
        for _ in range(100):
            if os.path.exists(os.path.join(d, "pid")):
                break
            time.sleep(0.05)
        time.sleep(0.1)
        sup.send_signal(signal.SIGTERM)
        self.assertEqual(sup.wait(timeout=10), 128 + signal.SIGTERM)
        with open(os.path.join(d, "pid")) as f:
            self.assertFalse(alive(int(f.read())))


if __name__ == "__main__":
    unittest.main()
