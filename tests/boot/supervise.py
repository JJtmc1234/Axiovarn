#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""supervise.py - run a command (normally QEMU) under a hard timeout.

Usage: supervise.py --timeout S --run-dir D [--grace S] [--ok-codes 0,33]
                    [--watch FILE [--until-count N] [--until-regex RE | --until-contains TEXT]]
                    [--diag-watch] [--diag PATH] -- <cmd...>

Diagnostics (W13's diag.py, next to this file unless --diag is given): on
timeout, BEFORE teardown, `diag.py dump --run-dir D` runs if the QMP socket exists (path in D/qmp.path, else D/qmp.sock)
(10s cap; any failure is logged and never changes the 124). With --diag-watch,
`diag.py watch --run-dir D` runs as a sidecar; if it exits 126 (reset loop,
triple fault, panic) while the command is still running, the command is torn
down and we exit 126 with result "crash". Other sidecar exits are ignored.

--watch: guests that pass usually idle in hlt after printing their last marker,
so waiting for process exit would always time out. With --watch the serial log
FILE is polled (~50ms); once RE (default '^AXV-TEST END ') has matched N
(default 1) complete lines, the group is torn down and we exit 0 with result
"done". --until-contains TEXT matches a plain substring anywhere in a complete
line instead (for banners preceded by terminal escapes). After the match the
command gets --done-grace seconds (default 2) to exit by itself: a guest that
prints its last marker and then fails via isa-debug-exit is judged by its real
exit code (not-accepted code -> 126), and only a command still running after the
grace is torn down and reported as "done". The file may not exist yet; a partial last line is never matched; CR
before LF is ignored. If the condition is never met the timeout (124) applies.
If the command exits first, it is classified by its exit code as usual.

Exit codes:
  0    command exited with an accepted code (default: 0), or the --watch
       condition was met (result "done")
  124  timeout: the command was still running after --timeout seconds
  125  harness error: bad arguments, run dir unusable, command cannot start
  126  guest crash: command exited with a non-accepted code (other than 125) or
       was killed by a signal that we did not send. A child exit of 125 is passed
       through as 125 (the runner's own error, not a guest failure).
  128+N  supervisor itself received signal N (SIGINT/SIGTERM); teardown done

The command runs in its own session/process group. On timeout, on a signal to
the supervisor, and after every normal exit, the whole group is torn down
(SIGTERM, then SIGKILL after --grace seconds) and reaped, so no QEMU or helper
process is left behind. If the supervisor is SIGKILLed, the kernel sends
SIGKILL to the direct child (PR_SET_PDEATHSIG), and QEMU takes its own helpers
with it. A summary is written to <run-dir>/supervise.json. The command's
stdout/stderr are inherited, so the caller decides where they go.
"""
import argparse
import ctypes
import json
import os
import re
import signal
import subprocess
import sys
import time

DEFAULT_REGEX = r"^AXV-TEST END "
EXIT_OK, EXIT_TIMEOUT, EXIT_HARNESS, EXIT_CRASH = 0, 124, 125, 126
PR_SET_PDEATHSIG = 1


def log(msg):
    print("supervise: " + msg, file=sys.stderr, flush=True)


def group_alive(pgid):
    """True if any process remains in the group (zombies count until reaped)."""
    try:
        os.killpg(pgid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


WATCHDOG_SRC = (
    "import os,select,signal,sys\n"
    "fd=int(sys.argv[1]); fuse=float(sys.argv[2]); home=int(sys.argv[3]); pg=os.getpgrp()\n"
    "for sg in (signal.SIGTERM,signal.SIGINT,signal.SIGHUP): signal.signal(sg,signal.SIG_IGN)\n"
    "def rd(t):\n"
    "    try:\n"
    "        if t is not None and not select.select([fd],[],[],t)[0]: return None\n"
    "        return os.read(fd,1)\n"
    "    except OSError:\n"
    "        return b''\n"
    "d=rd(None)\n"
    "if d==b'T':  # teardown started: move to the supervisor's group so the command's group can empty\n"
    "    os.setpgid(0,home)\n"
    "    d=rd(fuse)\n"
    "if d!=b'D':\n"
    "    try: os.killpg(pg,signal.SIGKILL)\n"
    "    except OSError: pass\n"
)


class Watchdog:
    """Process-group leader that exists BEFORE the command: the command and the diag sidecar
    join its group, so there is no moment when a started process is unprotected. If the
    supervisor dies (even by SIGKILL) the pipe's write end closes without the 'D' (done)
    byte and the watchdog SIGKILLs the whole group. 'T' (teardown begins) makes it leave the
    group but keep watching, with a fuse: it kills the group when no 'D' arrives in time."""

    def __init__(self, fuse):
        r, self.w = os.pipe()
        try:
            self.proc = subprocess.Popen(
                [sys.executable, "-I", "-c", WATCHDOG_SRC, str(r), str(fuse), str(os.getpgrp())],
                pass_fds=(r,), process_group=0, stdin=subprocess.DEVNULL)
        finally:
            os.close(r)
        self.pgid = self.proc.pid  # process_group=0: the watchdog leads its own group

    def leave_group(self):
        """Ask the watchdog to step out of the group; wait until it has."""
        try:
            os.write(self.w, b"T")
        except OSError:
            return
        end = time.monotonic() + 5
        while time.monotonic() < end:
            try:
                if os.getpgid(self.proc.pid) != self.pgid:
                    return
            except OSError:
                return
            time.sleep(0.005)

    def disarm(self):
        try:
            os.write(self.w, b"D")
        except OSError:
            pass
        try:
            os.close(self.w)
        except OSError:
            pass
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()


def stop(p, grace):
    """Terminate one process (not its group) and reap it."""
    if p.poll() is None:
        p.terminate()
        try:
            p.wait(timeout=grace)
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait()


def teardown(proc, grace, pgid):
    """Kill the whole process group pgid (the command's tree) and reap proc. True if clean."""
    if group_alive(pgid):
        try:
            os.killpg(pgid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        deadline = time.monotonic() + grace
        while time.monotonic() < deadline:
            if proc.poll() is None:
                pass
            if not group_alive(pgid):
                break
            time.sleep(0.02)
        if group_alive(pgid):
            try:
                os.killpg(pgid, signal.SIGKILL)
            except ProcessLookupError:
                pass
    try:
        proc.wait(timeout=5)  # reap the direct child
    except subprocess.TimeoutExpired:
        pass
    # Reparented grandchildren are reaped by init; give them a moment to vanish.
    deadline = time.monotonic() + 5
    while group_alive(pgid) and time.monotonic() < deadline:
        time.sleep(0.02)
    return not group_alive(pgid)


def _child_setup():
    try:
        ctypes.CDLL("libc.so.6", use_errno=True).prctl(
            PR_SET_PDEATHSIG, int(signal.SIGKILL), 0, 0, 0)
    except Exception:
        pass  # best effort


class Watcher:
    """Counts complete lines of a growing file that match a regex."""

    def __init__(self, path, regex, count, contains=None):
        self.path, self.need = path, count
        self.rx = re.compile(regex)
        self.contains = contains.encode() if contains is not None else None
        self.pos, self.buf, self.seen = 0, b"", 0

    def poll(self):
        try:
            with open(self.path, "rb") as f:
                size = os.fstat(f.fileno()).st_size
                if size < self.pos:  # truncated/replaced: start over
                    self.pos, self.buf, self.seen = 0, b"", 0
                f.seek(self.pos)
                data = f.read()
        except OSError:
            return False
        self.pos += len(data)
        self.buf += data
        *lines, self.buf = self.buf.split(b"\n")
        for ln in lines:
            if self.contains is not None:
                hit = self.contains in ln
            else:
                hit = bool(self.rx.search(ln.rstrip(b"\r").decode("utf-8", "replace")))
            if hit:
                self.seen += 1
        return self.seen >= self.need


def qmp_present(run_dir):
    """QMP socket exists: path named in D/qmp.path (short path, see run.sh),
    else D/qmp.sock."""
    try:
        with open(os.path.join(run_dir, "qmp.path")) as f:
            path = f.read().strip()
        if path:
            return os.path.exists(path)
    except OSError:
        pass
    return os.path.exists(os.path.join(run_dir, "qmp.sock"))


def diag_dump(diag, run_dir):
    """Best effort: never raises, never alters the caller's result."""
    if not qmp_present(run_dir):
        return "skipped (no QMP socket)"
    if not os.path.isfile(diag):
        return "skipped (no diag.py)"
    try:
        r = subprocess.run([sys.executable, diag, "dump", "--run-dir", run_dir],
                           stdin=subprocess.DEVNULL, timeout=10,
                           start_new_session=True)
        return "exit %d" % r.returncode
    except subprocess.TimeoutExpired:
        return "timed out"
    except Exception as e:  # noqa: BLE001
        return "failed: %s" % e


def parse_args(argv):
    p = argparse.ArgumentParser(prog="supervise.py", description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--timeout", type=float, required=True, help="seconds")
    p.add_argument("--run-dir", required=True)
    p.add_argument("--grace", type=float, default=3.0,
                   help="seconds between SIGTERM and SIGKILL (default 3)")
    p.add_argument("--ok-codes", default="0",
                   help="comma list of exit codes counted as success (default 0); "
                        "QEMU isa-debug-exit uses (v<<1)|1, e.g. 33")
    p.add_argument("--watch", metavar="FILE",
                   help="serial log to poll for the completion condition")
    p.add_argument("--until-count", type=int, default=1, metavar="N")
    p.add_argument("--until-regex", default=DEFAULT_REGEX, metavar="RE")
    p.add_argument("--diag-watch", action="store_true",
                   help="run diag.py watch as a sidecar (126 = guest crash)")
    p.add_argument("--diag", default=os.path.join(os.path.dirname(
        os.path.abspath(__file__)), "diag.py"), help=argparse.SUPPRESS)
    p.add_argument("--done-grace", type=float, default=2.0, metavar="S",
                   help="after the --watch condition is met, wait up to S seconds "
                        "(default 2) for the command to exit by itself so its real "
                        "status (e.g. isa-debug-exit 35) is used; then tear down")
    p.add_argument("--until-contains", metavar="TEXT",
                   help="plain substring anywhere in a complete line (instead of "
                        "--until-regex); terminal escapes before TEXT are fine")
    p.add_argument("cmd", nargs=argparse.REMAINDER)
    a = p.parse_args(argv)
    if a.cmd and a.cmd[0] == "--":
        a.cmd = a.cmd[1:]
    if not a.cmd:
        p.error("no command given (use: -- <cmd...>)")
    if a.timeout <= 0 or a.grace < 0:
        p.error("--timeout must be > 0 and --grace >= 0")
    if a.until_contains is not None and a.until_regex != DEFAULT_REGEX:
        p.error("--until-contains and --until-regex are mutually exclusive")
    if a.until_contains == "":
        p.error("--until-contains must not be empty")
    if a.done_grace < 0:
        p.error("--done-grace must be >= 0")
    if a.until_count < 1:
        p.error("--until-count must be >= 1")
    try:
        re.compile(a.until_regex)
    except re.error as e:
        p.error("bad --until-regex: %s" % e)
    try:
        a.ok = {int(x) for x in a.ok_codes.split(",") if x.strip() != ""}
    except ValueError:
        p.error("--ok-codes must be integers")
    return a


def write_summary(run_dir, data):
    try:
        with open(os.path.join(run_dir, "supervise.json"), "w") as f:
            json.dump(data, f, indent=2)
            f.write("\n")
    except OSError as e:
        log("cannot write summary: %s" % e)


def main(argv=None):
    try:
        a = parse_args(sys.argv[1:] if argv is None else argv)
    except SystemExit as e:
        return EXIT_HARNESS if e.code not in (0, None) else 0
    try:
        os.makedirs(a.run_dir, exist_ok=True)
    except OSError as e:
        log("cannot create run dir: %s" % e)
        return EXIT_HARNESS

    got = {}

    def on_signal(signum, _frame):
        got.setdefault("sig", signum)

    old = {s: signal.signal(s, on_signal)
           for s in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP)}

    t0 = time.monotonic()
    try:
        dog = Watchdog(a.grace + 6)
    except OSError as e:
        log("cannot start the watchdog: %s" % e)
        write_summary(a.run_dir, {"cmd": a.cmd, "result": "harness-error",
                                  "error": "watchdog: %s" % e, "exit": EXIT_HARNESS})
        return EXIT_HARNESS
    pgid = dog.pgid
    try:
        proc = subprocess.Popen(a.cmd, process_group=pgid, preexec_fn=_child_setup)
    except (OSError, ValueError) as e:
        dog.disarm()
        log("cannot start %r: %s" % (a.cmd[0], e))
        write_summary(a.run_dir, {"cmd": a.cmd, "result": "harness-error",
                                  "error": str(e), "exit": EXIT_HARNESS})
        return EXIT_HARNESS
    stall = float(os.environ.get("AXV_SUPERVISE_TEST_STALL", "0") or 0)  # test hook: widen the window after start
    if stall:
        time.sleep(stall)

    side = None
    if a.diag_watch:
        if os.path.isfile(a.diag):
            try:
                side = subprocess.Popen(
                    [sys.executable, a.diag, "watch", "--run-dir", a.run_dir],
                    process_group=pgid, stdin=subprocess.DEVNULL)
            except OSError as e:
                log("cannot start diag watch: %s" % e)
        else:
            log("--diag-watch: %s not found, continuing without" % a.diag)
    diag_note = None
    watcher = Watcher(a.watch, a.until_regex, a.until_count, a.until_contains) if a.watch else None
    status, rc = None, None
    deadline = t0 + a.timeout
    while True:
        rc = proc.poll()
        if rc is not None:
            break
        if "sig" in got:
            status = "interrupted"
            break
        if side is not None and side.poll() == EXIT_CRASH:
            status = "crash"
            diag_note = "diag watch reported guest crash"
            break
        if watcher and watcher.poll():
            status = "done"
            gdl = time.monotonic() + a.done_grace
            while time.monotonic() < gdl and proc.poll() is None \
                    and "sig" not in got:
                time.sleep(0.02)
            if proc.poll() is not None:
                status = None  # exited on its own: classify by real exit code
                rc = proc.returncode
            break
        if time.monotonic() >= deadline:
            status = "timeout"
            break
        time.sleep(0.02)

    if status is None and side is not None:
        # the command exited by itself: let the sidecar deliver a post-mortem
        # verdict (e.g. triple fault read from qemu.log) before we stop it
        try:
            side.wait(timeout=3)
        except subprocess.TimeoutExpired:
            pass
        if side.poll() == EXIT_CRASH:
            status, diag_note = "crash", "diag watch reported guest crash"
    if status == "timeout":
        if side is not None:  # QMP takes one client: free the socket for the dump
            stop(side, 1.0)
        diag_note = "dump: " + diag_dump(a.diag, a.run_dir)
        log("diag " + diag_note)
    if side is not None:
        stop(side, 1.0)
    dog.leave_group()
    clean = teardown(proc, a.grace, pgid)
    rc = proc.returncode if rc is None else rc
    elapsed = round(time.monotonic() - t0, 3)

    if status == "crash" and diag_note:
        code = EXIT_CRASH
    elif status == "interrupted":
        code = 128 + got["sig"]
    elif status == "timeout":
        code = EXIT_TIMEOUT
    elif status == "done":
        code = EXIT_OK
    elif rc in a.ok:
        status, code = "ok", EXIT_OK
    elif rc == EXIT_HARNESS:  # run.sh reports its own errors (bad image, guard) as 125
        status, code = "harness-error", EXIT_HARNESS
    else:
        status, code = "crash", EXIT_CRASH
    if not clean:
        log("WARNING: processes survived teardown in group %d" % pgid)
        if code == EXIT_OK:  # covers "ok" and "done"
            status, code = "harness-error", EXIT_HARNESS

    desc = ("signal %d" % -rc) if (rc is not None and rc < 0) else rc
    log("%s: child exit=%s elapsed=%.2fs -> exit %d" % (status, desc, elapsed, code))
    write_summary(a.run_dir, {"cmd": a.cmd, "result": status, "child_exit": rc,
                              "timeout_s": a.timeout, "elapsed_s": elapsed,
                              "teardown_clean": clean, "exit": code,
                              "diag": diag_note,
                              "watch_matches": watcher.seen if watcher else None})
    dog.disarm()
    for s, h in old.items():
        signal.signal(s, h)
    return code


if __name__ == "__main__":
    sys.exit(main())
