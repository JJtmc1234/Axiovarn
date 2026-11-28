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


def run_in(d, timeout, cmd, extra=()):
    p = subprocess.run([sys.executable, SUP, "--timeout", str(timeout),
                        "--run-dir", d, "--grace", "0.5", *extra, "--", *cmd],
                       capture_output=True, text=True, timeout=60)
    with open(os.path.join(d, "supervise.json")) as f:
        return p, json.load(f), d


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
        # Never use a core-dumping signal (SEGV/ABRT/...) here: systemd-coredump
        # logs it and the desktop shows a crash notification. USR1 terminates
        # the child by signal without a core dump.
        p, s, _ = run(5, ["sh", "-c", "kill -USR1 $$"])
        self.assertEqual(p.returncode, 126)
        self.assertEqual(s["child_exit"], -signal.SIGUSR1)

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


class Watch(unittest.TestCase):
    def go(self, script, timeout=5, count=None, regex=None):
        d = tempfile.mkdtemp(prefix="supervise-watch-")
        log = os.path.join(d, "serial.log")
        extra = ["--watch", log]
        if count:
            extra += ["--until-count", str(count)]
        if regex:
            extra += ["--until-regex", regex]
        p, s, _ = run_in(d, timeout, ["sh", "-c", script.replace("%s", log)], extra)
        return p, s

    def test_done_when_end_printed_then_guest_idles(self):
        t = time.monotonic()
        p, s = self.go("echo 'AXV-TEST BEGIN a' > %s; echo 'AXV-TEST END a pass=1 fail=0 skip=0' >> %s; sleep 60".replace("%s;", "%s;"), timeout=30)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(s["result"], "done")
        self.assertTrue(s["teardown_clean"])
        self.assertLess(time.monotonic() - t, 10)

    def test_never_prints_is_timeout(self):
        p, s = self.go("sleep 60", timeout=1)
        self.assertEqual(p.returncode, 124)

    def test_count_two_with_one_end_is_timeout(self):
        p, s = self.go("echo 'AXV-TEST END a pass=1 fail=0 skip=0' > %s; sleep 60",
                       timeout=1, count=2)
        self.assertEqual(p.returncode, 124)
        self.assertEqual(s["watch_matches"], 1)

    def test_count_two_with_two_ends_is_done(self):
        p, s = self.go("(echo 'AXV-TEST END a pass=1 fail=0 skip=0'; echo noise; "
                       "echo 'AXV-TEST END b pass=1 fail=0 skip=0') > %s; sleep 60",
                       timeout=30, count=2)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(s["result"], "done")

    def test_partial_line_not_matched(self):
        p, s = self.go("printf 'AXV-TEST END a pass=1' > %s; sleep 60", timeout=1)
        self.assertEqual(p.returncode, 124)

    def test_crlf_and_late_created_file(self):
        p, s = self.go("sleep 0.5; printf 'AXV-TEST END a pass=1 fail=0 skip=0\\r\\n' > %s; sleep 60",
                       timeout=30)
        self.assertEqual(p.returncode, 0, p.stderr)

    def test_match_must_be_at_column_0(self):
        p, s = self.go("echo 'junk AXV-TEST END a pass=1 fail=0 skip=0' > %s; sleep 60",
                       timeout=1)
        self.assertEqual(p.returncode, 124)

    def test_child_exits_first_uses_exit_code(self):
        p, s = self.go("exit 3", timeout=5)
        self.assertEqual(p.returncode, 126)


class Diag(unittest.TestCase):
    def fake(self, d, body):
        path = os.path.join(d, "fakediag.py")
        with open(path, "w") as f:
            f.write("import sys,os,time\n" + body)
        return path

    def test_dump_runs_on_timeout_before_kill(self):
        d = tempfile.mkdtemp()
        open(os.path.join(d, "qmp.sock"), "w").close()
        # the dump records whether the guest is still alive when it runs
        diag = self.fake(d, "pid=int(open(os.path.join(sys.argv[3],'guest.pid')).read())\n"
                            "os.kill(pid,0)\n"
                            "open(os.path.join(sys.argv[3],'dump.ran'),'w').write('guest alive')\n")
        p, s, _ = run_in(d, 1, ["sh", "-c", "echo $$ > %s/guest.pid; sleep 60" % d],
                         ["--diag", diag])
        self.assertEqual(p.returncode, 124)
        self.assertTrue(os.path.exists(os.path.join(d, "dump.ran")))
        self.assertIn("exit 0", s["diag"])

    def test_dump_failure_never_changes_124(self):
        d = tempfile.mkdtemp()
        open(os.path.join(d, "qmp.sock"), "w").close()
        diag = self.fake(d, "sys.exit(7)\n")
        p, s, _ = run_in(d, 1, ["sleep", "60"], ["--diag", diag])
        self.assertEqual(p.returncode, 124)
        self.assertIn("exit 7", s["diag"])

    def test_dump_hang_is_capped_and_124(self):
        d = tempfile.mkdtemp()
        open(os.path.join(d, "qmp.sock"), "w").close()
        diag = self.fake(d, "time.sleep(60)\n")
        t = time.monotonic()
        p, s, _ = run_in(d, 1, ["sleep", "60"], ["--diag", diag])
        self.assertEqual(p.returncode, 124)
        self.assertLess(time.monotonic() - t, 20)

    def test_dump_skipped_without_qmp_sock(self):
        d = tempfile.mkdtemp()
        diag = self.fake(d, "open(os.path.join(sys.argv[3],'dump.ran'),'w')\n")
        p, s, _ = run_in(d, 1, ["sleep", "60"], ["--diag", diag])
        self.assertEqual(p.returncode, 124)
        self.assertFalse(os.path.exists(os.path.join(d, "dump.ran")))

    def test_watch_sidecar_126_kills_guest(self):
        d = tempfile.mkdtemp()
        diag = self.fake(d, "time.sleep(0.5); sys.exit(126)\n")
        t = time.monotonic()
        p, s, _ = run_in(d, 30, ["sleep", "60"], ["--diag", diag, "--diag-watch"])
        self.assertEqual(p.returncode, 126)
        self.assertEqual(s["result"], "crash")
        self.assertLess(time.monotonic() - t, 10)

    def test_watch_sidecar_other_exit_ignored(self):
        d = tempfile.mkdtemp()
        diag = self.fake(d, "sys.exit(0)\n")
        p, s, _ = run_in(d, 5, ["sh", "-c", "sleep 1"], ["--diag", diag, "--diag-watch"])
        self.assertEqual(p.returncode, 0)

    def test_sidecar_killed_at_end(self):
        d = tempfile.mkdtemp()
        diag = self.fake(d, "open(os.path.join(sys.argv[3],'side.pid'),'w').write(str(os.getpid()));time.sleep(60)\n")
        p, s, _ = run_in(d, 5, ["sleep", "1"], ["--diag", diag, "--diag-watch"])
        self.assertEqual(p.returncode, 0)
        time.sleep(0.2)
        with open(os.path.join(d, "side.pid")) as f:
            self.assertFalse(alive(int(f.read())))

    def test_missing_diag_with_watch_continues(self):
        d = tempfile.mkdtemp()
        p, s, _ = run_in(d, 5, ["true"], ["--diag", "/nonexistent/diag.py", "--diag-watch"])
        self.assertEqual(p.returncode, 0)


class QmpPath(unittest.TestCase):
    def test_qmp_path_file_used(self):
        d = tempfile.mkdtemp()
        sock = os.path.join(tempfile.mkdtemp(), "q")
        open(sock, "w").close()
        with open(os.path.join(d, "qmp.path"), "w") as f:
            f.write(sock + "\n")
        diag = os.path.join(d, "fakediag.py")
        with open(diag, "w") as f:
            f.write("import sys,os\nopen(os.path.join(sys.argv[3],'dump.ran'),'w')\n")
        p, s, _ = run_in(d, 1, ["sleep", "60"], ["--diag", diag])
        self.assertEqual(p.returncode, 124)
        self.assertTrue(os.path.exists(os.path.join(d, "dump.ran")))

    def test_qmp_path_pointing_nowhere_skips(self):
        d = tempfile.mkdtemp()
        with open(os.path.join(d, "qmp.path"), "w") as f:
            f.write("/nonexistent/q\n")
        p, s, _ = run_in(d, 1, ["sleep", "60"], [])
        self.assertEqual(p.returncode, 124)
        self.assertIn("skipped", s["diag"])


if __name__ == "__main__":
    unittest.main()
