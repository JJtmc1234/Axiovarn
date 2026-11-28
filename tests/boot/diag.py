#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Axiovarn boot-test failure diagnostics over a QEMU QMP socket (owner L08-W13).

  diag.py dump  --run-dir D [--tail N]
      One shot. Connect to D/qmp.sock, write D/regs.txt (info registers, all
      CPUs), D/status.txt (info status), D/serial-tail.txt (last N bytes of
      D/serial.log) and D/diag.json. Call it on timeout BEFORE killing QEMU.
  diag.py watch --run-dir D [--reset-threshold 3] [--window 5] [--kill]
      Sidecar. Logs every QMP event to D/events.jsonl, counts RESET events,
      and writes D/diag.json with a verdict when QEMU goes away (or on a
      detected reset loop, optionally quitting QEMU with --kill).

Verdicts: ok | reset-loop | triple-fault | guest-shutdown | panic | no-qmp
Exit codes: 0 nothing wrong, 126 guest crash (reset-loop/triple-fault/
shutdown/panic), 125 harness error (QMP unreachable).

QEMU must be started with (W01, run.sh):
  -qmp unix:$AXV_RUN_DIR/qmp.sock,server=on,wait=off
(if that path is >= 108 bytes QEMU refuses to start: put the socket at a short
path such as /tmp/axv-<sha1(run-dir)[:12]>.sock and write that path to
$AXV_RUN_DIR/qmp.path; diag.py reads qmp.path first)
  -no-reboot -d cpu_reset,guest_errors -D $AXV_RUN_DIR/qemu.log
The -d log lets us tell a triple fault ("Triple fault" line) from a clean
guest reset; without it a shutdown caused by guest-reset is reported as
guest-shutdown only. Serial log default: D/serial.log (override --serial).
Never touches any disk; it only talks to the socket and writes into D.
"""
import argparse, json, os, socket, sys, time

EXIT_CRASH, EXIT_HARNESS = 126, 125


class Qmp:
    def __init__(self, path, timeout=5.0):
        self.s = socket.socket(socket.AF_UNIX)
        self.s.settimeout(timeout)
        self.s.connect(path)
        self.f = self.s.makefile("rwb", buffering=0)
        self.events = []
        self.greeting = self._read()
        self.call("qmp_capabilities")

    def _read(self):
        line = self.f.readline()
        if not line:
            raise EOFError("QMP closed")
        return json.loads(line)

    def next_event(self):
        while True:
            m = self._read()
            if "event" in m:
                return m

    def call(self, cmd, **args):
        self.f.write(json.dumps({"execute": cmd, "arguments": args}).encode() + b"\n")
        while True:
            m = self._read()
            if "event" in m:
                self.events.append(m)
                continue
            if "error" in m:
                raise RuntimeError(m["error"].get("desc", str(m["error"])))
            return m.get("return")

    def hmp(self, line):
        return self.call("human-monitor-command", **{"command-line": line})


def connect(path, wait=10.0):
    end = time.time() + wait
    while True:
        try:
            return Qmp(path)
        except (FileNotFoundError, ConnectionRefusedError, socket.timeout):
            if time.time() > end:
                raise
            time.sleep(0.1)


def sock_path(run_dir, override=None):
    """QMP socket location: --socket, else the path stored in D/qmp.path
    (used when D is too deep for the 107-byte sun_path limit), else D/qmp.sock."""
    if override:
        return override
    try:
        with open(os.path.join(run_dir, "qmp.path")) as f:
            p = f.read().strip()
        if p:
            return p
    except OSError:
        pass
    return os.path.join(run_dir, "qmp.sock")


def serial_tail(run_dir, serial, n):
    p = serial or os.path.join(run_dir, "serial.log")
    try:
        with open(p, "rb") as f:
            f.seek(0, os.SEEK_END)
            f.seek(max(0, f.tell() - n))
            return f.read().decode("utf-8", "replace")
    except OSError:
        return ""


def log_has_triple_fault(run_dir):
    try:
        with open(os.path.join(run_dir, "qemu.log"), errors="replace") as f:
            return "Triple fault" in f.read()
    except OSError:
        return False


def write(run_dir, name, text):
    with open(os.path.join(run_dir, name), "w") as f:
        f.write(text)


def write_json(run_dir, obj):
    write(run_dir, "diag.json", json.dumps(obj, indent=2) + "\n")


def cmd_dump(a):
    d = a.run_dir
    tail = serial_tail(d, a.serial, a.tail)
    write(d, "serial-tail.txt", tail)
    info = {"cmd": "dump", "serial_tail_bytes": len(tail.encode())}
    try:
        q = connect(sock_path(d, a.socket), wait=a.wait)
    except (OSError, EOFError) as e:
        info.update(verdict="no-qmp", error=str(e))
        write_json(d, info)
        print(json.dumps(info))
        return EXIT_HARNESS
    try:
        info["status"] = q.call("query-status")
        write(d, "status.txt", q.hmp("info status"))
        regs = []
        for c in q.call("query-cpus-fast"):
            idx = c.get("cpu-index", 0)
            q.hmp("cpu %d" % idx)
            regs.append("=== cpu %d ===\n%s" % (idx, q.hmp("info registers")))
        write(d, "regs.txt", "\n".join(regs))
        info["cpus"] = len(regs)
    except (RuntimeError, OSError, EOFError) as e:
        info["error"] = str(e)
    info["verdict"] = "ok"
    write_json(d, info)
    print(json.dumps(info))
    return EXIT_HARNESS if "error" in info else 0


def cmd_watch(a):
    d = a.run_dir
    try:
        q = connect(sock_path(d, a.socket), wait=a.wait)
    except (OSError, EOFError) as e:
        info = {"cmd": "watch", "verdict": "no-qmp", "error": str(e)}
        if log_has_triple_fault(d):  # QEMU already exited: post-mortem from qemu.log
            info.update(verdict="triple-fault", source="qemu.log")
        write_json(d, info)
        print(json.dumps(info))
        return EXIT_CRASH if info["verdict"] == "triple-fault" else EXIT_HARNESS
    resets, verdict, reason = [], "ok", None
    ev = open(os.path.join(d, "events.jsonl"), "a")
    q.s.settimeout(None)
    try:
        while True:
            m = q.next_event()
            ev.write(json.dumps(m) + "\n")
            ev.flush()
            name, data = m["event"], m.get("data", {})
            if name == "RESET":
                now = time.time()
                resets = [t for t in resets if now - t <= a.window] + [now]
                if len(resets) >= a.reset_threshold:
                    verdict = "reset-loop"
                    if a.kill:
                        try:
                            q.call("quit")
                        except Exception:
                            pass
                    break
            elif name == "SHUTDOWN":
                reason = data.get("reason")
                if reason == "guest-panic":
                    verdict = "panic"
                elif log_has_triple_fault(d):
                    verdict = "triple-fault"
                elif data.get("guest") and reason in ("guest-reset", "guest-shutdown"):
                    verdict = "guest-shutdown"
            elif name == "GUEST_PANICKED":
                verdict = "panic"
    except (EOFError, OSError):
        pass  # QEMU exited
    if verdict == "ok" and log_has_triple_fault(d):
        verdict = "triple-fault"
    info = {"cmd": "watch", "verdict": verdict, "resets": len(resets),
            "shutdown_reason": reason}
    write_json(d, info)
    print(json.dumps(info))
    return 0 if verdict == "ok" else EXIT_CRASH


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = p.add_subparsers(dest="cmd", required=True)
    for n, fn in (("dump", cmd_dump), ("watch", cmd_watch)):
        s = sub.add_parser(n)
        s.add_argument("--run-dir", required=True)
        s.add_argument("--serial")
        s.add_argument("--socket", help="QMP socket (default: path in D/qmp.path, else D/qmp.sock)")
        s.add_argument("--wait", type=float, default=10.0, help="seconds to wait for qmp.sock")
        s.set_defaults(fn=fn)
        if n == "dump":
            s.add_argument("--tail", type=int, default=4096)
        else:
            s.add_argument("--reset-threshold", type=int, default=3)
            s.add_argument("--window", type=float, default=5.0)
            s.add_argument("--kill", action="store_true")
    a = p.parse_args(argv)
    return a.fn(a)


if __name__ == "__main__":
    sys.exit(main())
