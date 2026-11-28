# SPDX-License-Identifier: MIT
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SUP = os.path.join(HERE, "supervise.py")

# Every directory these tests make lives in one private root under ~/.cache (never /tmp, which is
# RAM-backed). tearDownModule kills anything still running from it, restores tempfile and deletes
# the root, so other test modules in the same process are not affected.
ROOT = None
_OLD_TEMPDIR = None


def setUpModule():
    global ROOT, _OLD_TEMPDIR
    cache = os.path.expanduser("~/.cache/axiovarn")
    os.makedirs(cache, exist_ok=True)
    ROOT = tempfile.mkdtemp(prefix="supervise-tests.", dir=cache)
    _OLD_TEMPDIR = tempfile.tempdir
    tempfile.tempdir = ROOT


def tearDownModule():
    tempfile.tempdir = _OLD_TEMPDIR
    for pid in procs_with(ROOT):
        try:
            os.kill(pid, signal.SIGKILL)
        except OSError:
            pass
    shutil.rmtree(ROOT, ignore_errors=True)


def run(timeout, cmd, extra=(), **kw):
    d = tempfile.mkdtemp(prefix="supervise-test-")
    p = subprocess.run([sys.executable, SUP, "--timeout", str(timeout),
                        "--run-dir", d, "--grace", "0.5", *extra, "--", *cmd],
                       capture_output=True, text=True, timeout=120, **kw)
    try:
        with open(os.path.join(d, "supervise.json")) as f:
            summ = json.load(f)
    except OSError:
        summ = None
    return p, summ, d


def run_in(d, timeout, cmd, extra=()):
    p = subprocess.run([sys.executable, SUP, "--timeout", str(timeout),
                        "--run-dir", d, "--grace", "0.5", *extra, "--", *cmd],
                       capture_output=True, text=True, timeout=120)
    with open(os.path.join(d, "supervise.json")) as f:
        return p, json.load(f), d


def wait_dead(pid, limit=10.0):
    end = time.monotonic() + limit
    while time.monotonic() < end:
        if not alive(pid):
            return True
        time.sleep(0.05)
    return not alive(pid)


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
        # Never use a core-dumping signal here: systemd-coredump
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
        self.assertLess(time.monotonic() - t, 60)

    def test_timeout_kills_grandchildren_even_if_sigterm_ignored(self):
        d = tempfile.mkdtemp()
        pidf = os.path.join(d, "pids")
        script = ("trap '' TERM; (trap '' TERM; sleep 60 & echo $! >> %s; wait) & "
                  "sleep 60 & echo $! >> %s; wait" % (pidf, pidf))
        p, s, _ = run(4, ["sh", "-c", script])
        self.assertEqual(p.returncode, 124)
        self.assertTrue(s["teardown_clean"])
        with open(pidf) as f:
            pids = [int(x) for x in f.read().split()]
        self.assertTrue(pids)
        for pid in pids:
            self.assertTrue(wait_dead(pid), "pid %d survived" % pid)

    def test_leftover_background_child_killed_after_normal_exit(self):
        d = tempfile.mkdtemp()
        pidf = os.path.join(d, "pid")
        p, s, _ = run(5, ["sh", "-c", "sleep 60 & echo $! > %s" % pidf])
        self.assertEqual(p.returncode, 0)
        with open(pidf) as f:
            self.assertTrue(wait_dead(int(f.read())))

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
        for _ in range(600):
            if os.path.exists(os.path.join(d, "pid")):
                break
            time.sleep(0.05)
        sup.send_signal(signal.SIGTERM)
        self.assertEqual(sup.wait(timeout=10), 128 + signal.SIGTERM)
        with open(os.path.join(d, "pid")) as f:
            self.assertTrue(wait_dead(int(f.read())))


class Watch(unittest.TestCase):
    def go(self, script, timeout=5, count=None, regex=None, contains=None):
        d = tempfile.mkdtemp(prefix="supervise-watch-")
        log = os.path.join(d, "serial.log")
        extra = ["--watch", log]
        if count:
            extra += ["--until-count", str(count)]
        if regex:
            extra += ["--until-regex", regex]
        if contains:
            extra += ["--until-contains", contains]
        p, s, _ = run_in(d, timeout, ["sh", "-c", script.replace("%s", log)], extra)
        return p, s

    def test_done_when_end_printed_then_guest_idles(self):
        t = time.monotonic()
        p, s = self.go("echo 'AXV-TEST BEGIN a' > %s; echo 'AXV-TEST END a pass=1 fail=0 skip=0' >> %s; sleep 60".replace("%s;", "%s;"), timeout=30)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(s["result"], "done")
        self.assertTrue(s["teardown_clean"])
        self.assertLess(time.monotonic() - t, 60)

    def test_never_prints_is_timeout(self):
        p, s = self.go("sleep 60", timeout=1)
        self.assertEqual(p.returncode, 124)

    def test_count_two_with_one_end_is_timeout(self):
        p, s = self.go("echo 'AXV-TEST END a pass=1 fail=0 skip=0' > %s; sleep 60",
                       timeout=4, count=2)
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

    def test_contains_matches_after_escapes_and_midline(self):
        p, s = self.go("printf '\\033[2J\\033[1;1HAxiovarn kernel booted\\n' > %s; sleep 60",
                       timeout=30, contains="Axiovarn kernel")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(s["result"], "done")

    def test_contains_partial_line_not_matched(self):
        p, s = self.go("printf 'Axiovarn kernel booted' > %s; sleep 60",
                       timeout=2, contains="Axiovarn kernel")
        self.assertEqual(p.returncode, 124)

    def test_contains_is_not_a_regex(self):
        p, s = self.go("echo 'aXb' > %s; sleep 60", timeout=2, contains="a.b")
        self.assertEqual(p.returncode, 124)
        p, s = self.go("echo 'a.b' > %s; sleep 60", timeout=30, contains="a.b")
        self.assertEqual(p.returncode, 0, p.stderr)

    def test_contains_count(self):
        p, s = self.go("echo ban > %s; sleep 60", timeout=3, contains="ban", count=2)
        self.assertEqual(p.returncode, 124)
        p, s = self.go("(echo ban; echo x; echo 'a ban') > %s; sleep 60",
                       timeout=30, contains="ban", count=2)
        self.assertEqual(p.returncode, 0, p.stderr)

    def test_contains_and_regex_exclusive(self):
        d = tempfile.mkdtemp()
        r = subprocess.run([sys.executable, SUP, "--timeout", "1", "--run-dir", d,
                            "--watch", d + "/l", "--until-contains", "a",
                            "--until-regex", "b", "--", "true"], capture_output=True)
        self.assertEqual(r.returncode, 125)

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
        p, s, _ = run_in(d, 4, ["sh", "-c", "echo $$ > %s/guest.pid; sleep 60" % d],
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
        self.assertLess(time.monotonic() - t, 90)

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
        self.assertLess(time.monotonic() - t, 60)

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
        with open(os.path.join(d, "side.pid")) as f:
            self.assertTrue(wait_dead(int(f.read())))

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


def procs_with(needle):
    """pids (not us) whose /proc cmdline contains needle; zombies ignored."""
    out = []
    me = os.getpid()
    for d in os.listdir("/proc"):
        if not d.isdigit() or int(d) == me:
            continue
        try:
            with open("/proc/%s/cmdline" % d, "rb") as f:
                cl = f.read()
            if needle.encode() in cl and alive(int(d)):
                out.append(int(d))
        except OSError:
            pass
    return out


def wait_none(needle, limit=10.0):
    end = time.monotonic() + limit
    while time.monotonic() < end:
        if not procs_with(needle):
            return True
        time.sleep(0.05)
    return not procs_with(needle)


class NoLeftovers(unittest.TestCase):
    """Every exit path must leave no process behind (tag = unique run dir)."""

    def setup(self):
        d = tempfile.mkdtemp(prefix="supervise-leak-")
        return d, os.path.basename(d)

    def script(self, d, tail):
        # background sleepers carry the unique dir name via their argv[0] suffix
        tag = os.path.basename(d)
        return ("(trap '' TERM; exec -a 'sleepA-%s' sleep 63) & "
                "(exec -a 'sleepB-%s' sleep 64) & echo ready > %s/ready; %s"
                % (tag, tag, d, tail))

    def check(self, d):
        self.assertTrue(wait_none(os.path.basename(d)),
                        "leftover: %r" % procs_with(os.path.basename(d)))

    def test_timeout(self):
        d, _ = self.setup()
        p, s, _ = run_in(d, 3, ["sh", "-c", self.script(d, "sleep 60")])
        self.assertEqual(p.returncode, 124)
        self.check(d)

    def test_done(self):
        d, _ = self.setup()
        log = os.path.join(d, "serial.log")
        p, s, _ = run_in(d, 30, ["sh", "-c", self.script(
            d, "echo 'AXV-TEST END a pass=1 fail=0 skip=0' > %s; sleep 60" % log)],
            ["--watch", log, "--done-grace", "0.2"])
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(s["result"], "done")
        self.check(d)

    def test_crash(self):
        d, _ = self.setup()
        p, s, _ = run_in(d, 30, ["sh", "-c", self.script(d, "exit 3")])
        self.assertEqual(p.returncode, 126)
        self.check(d)

    def test_ok(self):
        d, _ = self.setup()
        p, s, _ = run_in(d, 30, ["sh", "-c", self.script(d, "exit 0")])
        self.assertEqual(p.returncode, 0)
        self.check(d)

    def _signal_case(self, sig):
        d, _ = self.setup()
        sup = subprocess.Popen([sys.executable, SUP, "--timeout", "60", "--run-dir", d,
                                "--grace", "0.5", "--", "sh", "-c",
                                self.script(d, "sleep 60")], stderr=subprocess.DEVNULL)
        end = time.monotonic() + 30
        while not os.path.exists(os.path.join(d, "ready")) and time.monotonic() < end:
            time.sleep(0.05)
        self.assertTrue(os.path.exists(os.path.join(d, "ready")))
        sup.send_signal(sig)
        rc = sup.wait(timeout=30)
        return d, rc

    def test_sigterm(self):
        d, rc = self._signal_case(signal.SIGTERM)
        self.assertEqual(rc, 128 + signal.SIGTERM)
        self.check(d)

    def test_sigint(self):
        d, rc = self._signal_case(signal.SIGINT)
        self.assertEqual(rc, 128 + signal.SIGINT)
        self.check(d)

    def test_sighup(self):
        d, rc = self._signal_case(signal.SIGHUP)
        self.assertEqual(rc, 128 + signal.SIGHUP)
        self.check(d)

    def test_supervisor_sigkill_kills_grandchildren(self):
        d, rc = self._signal_case(signal.SIGKILL)
        self.assertEqual(rc, -signal.SIGKILL)
        self.check(d)

    def test_supervisor_sigkill_kills_diag_sidecar_too(self):
        d, _ = self.setup()
        diag = os.path.join(d, "fakediag.py")
        with open(diag, "w") as f:
            f.write("import os,time\nopen(os.path.join(os.environ['D'],'side.pid'),'w')"
                    ".write(str(os.getpid()));time.sleep(63)\n")
        # axv-lint: allow the supervisor is SIGKILLed on purpose; its exit status is not the verdict, the survivors are
        sup = subprocess.Popen([sys.executable, SUP, "--timeout", "60", "--run-dir", d,
                                "--diag", diag, "--diag-watch", "--", "sleep", "61"],
                               env=dict(os.environ, D=d), stderr=subprocess.DEVNULL)
        end = time.monotonic() + 30
        while not os.path.exists(os.path.join(d, "side.pid")) and time.monotonic() < end:
            time.sleep(0.05)
        time.sleep(0.3)
        with open(os.path.join(d, "side.pid")) as f:
            side = int(f.read())
        sup.kill()
        sup.wait()
        self.assertTrue(wait_dead(side), "diag sidecar survived supervisor SIGKILL")

    def test_normal_exit_disarms_watchdog_quietly(self):
        d, _ = self.setup()
        p, s, _ = run_in(d, 30, ["true"])
        self.assertEqual(p.returncode, 0)
        self.assertEqual(p.stderr.count("WARNING"), 0)


class DoneGrace(unittest.TestCase):
    def go(self, tail, grace, ok=None, timeout=30):
        d = tempfile.mkdtemp(prefix="supervise-grace-")
        log = os.path.join(d, "serial.log")
        extra = ["--watch", log, "--done-grace", str(grace)]
        if ok:
            extra += ["--ok-codes", ok]
        end = "echo 'AXV-TEST END a pass=1 fail=0 skip=0' > %s; " % log
        t = time.monotonic()
        p, s, _ = run_in(d, timeout, ["sh", "-c", end + tail], extra)
        return p, s, time.monotonic() - t

    def test_end_then_debug_exit_fail_is_126_not_pass(self):
        p, s, _ = self.go("sleep 0.5; exit 35", 10, ok="0,33")
        self.assertEqual(p.returncode, 126, p.stderr)
        self.assertEqual(s["child_exit"], 35)
        self.assertNotEqual(s["result"], "done")

    def test_end_then_debug_exit_ok_is_0(self):
        p, s, _ = self.go("sleep 0.5; exit 33", 10, ok="0,33")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(s["child_exit"], 33)

    def test_end_then_hang_is_done_after_grace(self):
        p, s, el = self.go("sleep 60", 1)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(s["result"], "done")
        self.assertGreaterEqual(el, 0.9)

    def test_grace_zero_is_immediate(self):
        p, s, _ = self.go("sleep 60", 0)
        self.assertEqual(s["result"], "done")

    def test_default_grace_is_two_seconds(self):
        d = tempfile.mkdtemp()
        log = os.path.join(d, "serial.log")
        t = time.monotonic()
        p, s, _ = run_in(d, 30, ["sh", "-c",
                         "echo 'AXV-TEST END a pass=1 fail=0 skip=0' > %s; sleep 60" % log],
                         ["--watch", log])
        self.assertEqual(s["result"], "done")
        self.assertGreaterEqual(time.monotonic() - t, 1.9)


@unittest.skipUnless(shutil.which("qemu-system-x86_64"), "qemu not installed")
class RealQemu(unittest.TestCase):
    """A real QEMU (never touching any disk: readonly floppy image in the run dir)."""

    def image(self, d):
        # 512-byte boot sector: 'jmp $' with 0x55AA signature; no toolchain needed
        sec = bytearray(512)
        sec[0:2] = b"\xeb\xfe"
        sec[510:512] = b"\x55\xaa"
        path = os.path.join(d, "hang.img")
        with open(path, "wb") as f:
            f.write(sec)
        return path

    def cmd(self, d, wrapper):
        q = ("qemu-system-x86_64 -display none -nographic -nodefaults -no-reboot "
             "-machine accel=tcg -m 16 -drive format=raw,file=%s,readonly=on,if=floppy "
             "-serial file:%s/serial.log" % (self.image(d), d))
        return ["sh", "-c", ("%s & wait" if wrapper else "exec %s") % q]

    def test_timeout_leaves_no_qemu(self):
        d = tempfile.mkdtemp(prefix="supervise-qemu-")
        p, s, _ = run_in(d, 4, self.cmd(d, wrapper=True))
        self.assertEqual(p.returncode, 124, p.stderr)
        self.assertTrue(wait_none(d), "leftover: %r" % procs_with(d))

    def test_timeout_exec_form_leaves_no_qemu(self):
        d = tempfile.mkdtemp(prefix="supervise-qemu-")
        p, s, _ = run_in(d, 4, self.cmd(d, wrapper=False))
        self.assertEqual(p.returncode, 124, p.stderr)
        self.assertTrue(wait_none(d), "leftover: %r" % procs_with(d))

    def test_supervisor_sigkill_leaves_no_qemu(self):
        d = tempfile.mkdtemp(prefix="supervise-qemu-")
        # axv-lint: allow the supervisor is SIGKILLed on purpose; its exit status is not the verdict, the survivors are
        sup = subprocess.Popen([sys.executable, SUP, "--timeout", "60", "--run-dir", d,
                                "--", *self.cmd(d, wrapper=True)],
                               stderr=subprocess.DEVNULL)
        end = time.monotonic() + 30
        def qemu_up():
            for q in procs_with(d):
                with open("/proc/%d/cmdline" % q) as cf:
                    if "qemu-system" in cf.read():
                        return True
            return False
        while time.monotonic() < end and not qemu_up():
            time.sleep(0.05)
        self.assertTrue(procs_with(d), "qemu never started")
        sup.kill()
        sup.wait()
        self.assertTrue(wait_none(d), "leftover: %r" % procs_with(d))


class SigkillStagger(unittest.TestCase):
    """SIGKILL the supervisor at staggered delays from its very start: the command's whole tree
    must die every time, including when the kill lands before the watchdog could have been armed
    (the window that leaked a QEMU under load). A stand-in `sleep` carries a unique marker."""

    def one(self, delay):
        d = tempfile.mkdtemp(prefix="stagger-")
        self.addCleanup(shutil.rmtree, d, True)
        # the shell backgrounds a long sleeper (marked with the run dir) and waits: a child and a grandchild
        # axv-lint: allow the supervisor is SIGKILLed on purpose; the verdict is the survivors
        sup = subprocess.Popen([sys.executable, SUP, "--timeout", "120", "--run-dir", d, "--",
                                "sh", "-c", "python3 -c 'import time; time.sleep(300)' %s & wait" % d],
                               env=dict(os.environ, AXV_SUPERVISE_TEST_STALL="2"),  # hold the supervisor right after it starts the command
                               stderr=subprocess.DEVNULL)
        end = time.monotonic() + 30
        while time.monotonic() < end and not procs_with(d):  # the command tree has appeared
            time.sleep(0.0005)
        time.sleep(delay)
        sup.kill()
        sup.wait()
        ok = wait_none(d, 8.0)
        left = procs_with(d)
        for pid in left:
            os.kill(pid, signal.SIGKILL)
        self.assertTrue(ok, "leftover after SIGKILL at +%.4fs: %r" % (delay, left))

    def test_staggered_sigkill_leaves_nothing(self):
        # the supervisor is held for 2 s right after it starts the command (test hook), so the
        # kill lands exactly in the old "started but not yet protected" window; later delays
        # (past the hold) cover the armed steady state. 20 kills.
        for i in range(20):
            with self.subTest(delay=i * 0.15):
                self.one(i * 0.15)


if __name__ == "__main__":
    unittest.main()
