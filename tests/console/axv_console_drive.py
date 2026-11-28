#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Expect-style driver for the Axiovarn serial console (T007, L03-W11).

Talks to a guest serial port over a unix socket. Two targets:
  --target qemu  boots QEMU (-display none, KVM if usable, no disks) and connects.
  --target stub  runs tests/console/stub_console.py (host-only stand-in, NOT a kernel).

The transcript is the source of truth; every run writes it to --transcript.
A run that used the stub prints "HOST TESTED ONLY (stub)" so it cannot be
mistaken for a booted-kernel result.

Script language (one command per line, '#' comments, args are Python literals):
  timeout <seconds>        default for following expect commands
  expect "text"            wait for literal text in the stream
  expect_re r"regex"       wait for a regex match
  send "text"              send bytes ("\\r", "\\x7f", "\\x15" escapes work)
  sleep <seconds>
  absent "text"            fail if text has appeared anywhere so far
  case "name"              start a named case; a failure inside it marks only that case FAIL, the
                           driver sends Ctrl-C, resyncs and continues with the next case
  monitor "cmd"            send a QEMU monitor command (needs --monitor), e.g. "info status"
  keys "text"              type text on the emulated PS/2 keyboard via monitor sendkey (needs --monitor);
                           {name} sends that QEMU key, e.g. {up} {down} {ctrl-d};
                           "\n" is Enter, "\x08" Backspace. Plain ASCII letters/digits/space/punctuation.
  screendump "name"        save the guest screen as <evidence-dir>/name.png (needs --monitor and --vga)
Exit codes: 0 pass, 1 expectation failed, 2 usage/harness error, 124 timeout.
"""
import argparse, ast, os, re, shlex, shutil, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))


class Fail(Exception):
    def __init__(self, msg, code=1):
        super().__init__(msg)
        self.code = code


def parse_script(text):
    cmds = []
    for n, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        op, _, arg = line.partition(" ")
        if op not in ("timeout", "expect", "expect_re", "send", "sleep", "absent", "monitor", "keys", "screendump", "case"):
            raise Fail(f"script line {n}: unknown command {op!r}", 2)
        try:
            val = ast.literal_eval(arg.strip())
        except Exception as e:
            raise Fail(f"script line {n}: bad argument: {e}", 2)
        if op in ("timeout", "sleep"):
            if not isinstance(val, (int, float)):
                raise Fail(f"script line {n}: number expected", 2)
        elif op == "send":
            if isinstance(val, str):
                val = val.encode("latin-1")
            if not isinstance(val, bytes):
                raise Fail(f"script line {n}: string expected", 2)
        elif op in ("monitor", "keys", "screendump", "case"):
            if not isinstance(val, str):
                raise Fail(f"script line {n}: string expected", 2)
        elif not isinstance(val, (str, bytes)):
            raise Fail(f"script line {n}: string expected", 2)
        if isinstance(val, str) and op in ("expect", "expect_re", "absent"):
            val = val.encode("utf-8")
        cmds.append((n, op, val))
    return cmds


KEYNAMES = {" ": "spc", "\n": "ret", "\x08": "backspace", "\t": "tab", "-": "minus", "=": "equal",
            ".": "dot", ",": "comma", "/": "slash", ";": "semicolon", "'": "apostrophe",
            "[": "bracket_left", "]": "bracket_right", "\\": "backslash", "`": "grave_accent"}
SHIFTED = {"!": "1", "@": "2", "#": "3", "$": "4", "%": "5", "^": "6", "&": "7", "*": "8", "(": "9", ")": "0",
           "_": "-", "+": "=", ":": ";", '"': "'", "<": ",", ">": ".", "?": "/"}


def keyname(ch):
    if ch in SHIFTED:
        return "shift-" + keyname(SHIFTED[ch])
    if ch.isupper():
        return "shift-" + ch.lower()
    if ch.isalnum() and ch.isascii():
        return ch
    if ch in KEYNAMES:
        return KEYNAMES[ch]
    raise Fail(f"no sendkey name for {ch!r}", 2)


def key_tokens(text):
    """Characters and {name} tokens (QEMU key names, e.g. {up} {down} {ctrl-d}) to sendkey arguments."""
    out, i = [], 0
    while i < len(text):
        if text[i] == "{" and "}" in text[i:]:
            j = text.index("}", i)
            out.append(text[i + 1:j])
            i = j + 1
        else:
            out.append(keyname(text[i]))
            i += 1
    return out


class Monitor:
    def __init__(self, path, deadline, proc):
        self.sock = connect(path, deadline, proc)
        self._read_until_prompt(10)

    def _read_until_prompt(self, secs):
        end, buf = time.monotonic() + secs, b""
        while time.monotonic() < end:
            self.sock.settimeout(max(0.05, end - time.monotonic()))
            try:
                d = self.sock.recv(4096)
            except socket.timeout:
                break
            if not d:
                break
            buf += d
            if buf.rstrip().endswith(b"(qemu)"):
                break
        return buf.decode("latin-1")

    def cmd(self, line, secs=10):
        self.sock.sendall(line.encode() + b"\n")
        return self._read_until_prompt(secs)


class Session:
    def __init__(self, sock, transcript, mon=None, evidence=None, run_dir=None):
        self.sock, self.log, self.buf, self.seen = sock, transcript, b"", b""
        self.mon, self.evidence, self.run_dir = mon, evidence, run_dir

    def _pump(self, deadline):
        left = deadline - time.monotonic()
        if left <= 0:
            return False
        self.sock.settimeout(left)
        try:
            data = self.sock.recv(4096)
        except socket.timeout:
            return False
        if not data:
            raise Fail("guest closed the serial connection (crash or exit)", 1)
        self.log.write(data)
        self.log.flush()
        self.buf += data
        self.seen += data
        return True

    def expect(self, pat, timeout, regex=False):
        deadline = time.monotonic() + timeout
        rx = re.compile(pat if regex else re.escape(pat))
        while True:
            m = rx.search(self.buf)
            if m:
                self.buf = self.buf[m.end():]
                return
            if not self._pump(deadline):
                tail = self.buf[-200:].decode("latin-1", "replace")
                raise Fail(f"timeout {timeout}s waiting for {pat!r}; last output: {tail!r}", 124)

    def send(self, data):
        self.sock.sendall(data)

    def drain(self, secs):
        deadline = time.monotonic() + secs
        while time.monotonic() < deadline:
            try:
                self._pump(deadline)
            except Fail:
                break


def run_script(sess, cmds):
    """Returns list of (case, ok, reason). Commands before any `case` form the case "main"."""
    to = 10.0
    results, cur, bad = [], "main", None
    skipping = False

    def close():
        if cur != "main" or bad:
            results.append((cur, bad is None, bad or ""))

    for n, op, val in cmds:
        if op == "case":
            close()
            cur, bad, skipping = val, None, False
            continue
        if skipping:
            continue
        try:
            _one(sess, n, op, val, to)
            if op == "timeout":
                to = float(val)
        except Fail as e:
            if e.code == 2 or not any(c[1] == "case" for c in cmds):
                raise
            bad, skipping = f"line {n}: {e}", True
            try:  # resync: abandon whatever is half typed
                sess.send(b"\x03")
                sess.drain(1.0)
                sess.buf = b""
            except Exception:
                pass
    close()
    return results


def _one(sess, n, op, val, to):
    if True:  # (keeps the diff small)
        if op in ("monitor", "keys", "screendump") and not sess.mon:
            raise Fail(f"script line {n}: {op} needs --monitor (qemu target)", 2)
        if op == "send":
            sess.send(val)
        elif op == "sleep":
            sess.drain(float(val))
        elif op == "expect":
            sess.expect(val, to)
        elif op == "expect_re":
            sess.expect(val, to, regex=True)
        elif op == "monitor":
            reply = sess.mon.cmd(val)
            sess.log.write(f"\n[monitor {val!r}] {reply!r}\n".encode()); sess.log.flush()
        elif op == "keys":
            for tok in key_tokens(val):
                sess.mon.cmd("sendkey " + tok, 5)
                sess.drain(0.05)
        elif op == "screendump":
            ppm = os.path.join(sess.run_dir, val + ".ppm")
            sess.mon.cmd(f"screendump {ppm}", 10)
            if not os.path.exists(ppm):
                raise Fail(f"script line {n}: screendump produced no file", 1)
            if not sess.evidence:
                raise Fail(f"script line {n}: screendump needs --evidence-dir", 2)
            os.makedirs(sess.evidence, exist_ok=True)
            png = os.path.join(sess.evidence, val + ".png")
            if shutil.which("magick"):
                subprocess.run(["magick", ppm, png], check=True)
            else:
                raise Fail("magick not found to convert the screendump", 2)
            os.unlink(ppm)
        elif op == "absent":
            if val in sess.seen:
                raise Fail(f"script line {n}: forbidden text {val!r} appeared", 1)


def kvm_ok():
    return os.access("/dev/kvm", os.R_OK | os.W_OK)


def find_ovmf(args, run_dir):
    """OVMF CODE + per-run writable VARS copy via L08's firmware.sh."""
    if not os.path.isfile(args.firmware):
        raise Fail(f"firmware.sh not found at {args.firmware}; pass --ovmf or --firmware", 2)
    r = subprocess.run(["bash", args.firmware, "--env"], env=dict(os.environ, AXV_RUN_DIR=run_dir),
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise Fail(f"firmware.sh failed: {r.stderr.strip()}", 2)
    env = dict(l.split("=", 1) for l in r.stdout.splitlines() if l.startswith("AXV_OVMF_"))
    code, vars_ = env.get("AXV_OVMF_CODE", "").strip("'\""), env.get("AXV_OVMF_VARS", "").strip("'\"")
    if not code or not vars_:
        raise Fail("firmware.sh did not print AXV_OVMF_CODE/AXV_OVMF_VARS", 2)
    return code, vars_


def run_guard(args, cmd, run_dir):
    if not os.path.isfile(args.guard):
        raise Fail(f"guard.py not found at {args.guard}; refusing to start QEMU without it", 2)
    r = subprocess.run([sys.executable, "-I", args.guard, "--rw-dir", run_dir, "--"] + cmd,
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise Fail(f"guard.py rejected the QEMU command line: {r.stderr.strip()}", 2)


def qemu_cmd(args, sock_path, run_dir):
    # Guard: no disks of any kind, no host device paths. Image is read-only media only.
    for p in (args.kernel, args.iso):
        if p and os.path.realpath(p).startswith("/dev/"):
            raise Fail("refusing a /dev path as boot media", 2)
    cmd = [args.qemu, "-machine", "q35", "-m", str(args.memory), "-display", "none",
           "-monitor", (f"unix:{os.path.join(run_dir, 'mon.sock')},server=on,wait=off" if args.monitor else "none"),
           "-no-reboot", "-nodefaults",
           "-chardev", f"socket,id=ser0,path={sock_path},server=on,wait=off",
           "-serial", "chardev:ser0"]
    if args.vga:
        cmd += ["-vga", "std"]
    cmd += ["-accel", "kvm", "-cpu", "host"] if kvm_ok() and args.accel != "tcg" else ["-accel", "tcg"]
    if args.kernel:
        cmd += ["-kernel", args.kernel]
    elif args.iso:
        cmd += ["-drive", f"file={args.iso},media=cdrom,readonly=on,if=ide"]
        if args.ovmf:
            cmd += ["-drive", f"if=pflash,format=raw,readonly=on,file={args.ovmf}"]
        else:
            code, vars_ = find_ovmf(args, run_dir)
            cmd += ["-drive", f"if=pflash,format=raw,readonly=on,file={code}",
                    "-drive", f"if=pflash,format=raw,file={vars_}"]
    else:
        raise Fail("--target qemu needs --kernel or --iso", 2)
    return cmd


def connect(path, deadline, proc):
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            raise Fail(f"guest process exited early with status {proc.returncode}", 1)
        s = socket.socket(socket.AF_UNIX)
        try:
            s.connect(path)
            return s
        except OSError:
            s.close()
            time.sleep(0.05)
    raise Fail("could not connect to serial socket", 124)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--target", choices=("qemu", "stub"), required=True)
    ap.add_argument("--script", required=True)
    ap.add_argument("--transcript", default=None)
    ap.add_argument("--kernel"); ap.add_argument("--iso"); ap.add_argument("--ovmf")
    ap.add_argument("--qemu", default="qemu-system-x86_64")
    ap.add_argument("--guard", default=os.environ.get("AXV_GUARD", os.path.join(HERE, "..", "boot", "guard.py")),
                    help="L08 guard.py; QEMU is never started unless it accepts the command line")
    ap.add_argument("--firmware", default=os.environ.get("AXV_FIRMWARE", os.path.join(HERE, "..", "boot", "firmware.sh")),
                    help="L08 firmware.sh, used for OVMF when --iso is given without --ovmf")
    ap.add_argument("--accel", choices=("auto", "tcg"), default="auto")
    ap.add_argument("--memory", type=int, default=256)
    ap.add_argument("--monitor", action="store_true", help="QEMU monitor on a unix socket in the run dir")
    ap.add_argument("--vga", action="store_true", help="add a VGA device (framebuffer for Limine)")
    ap.add_argument("--evidence-dir", default=None, help="where screendump PNGs go (keep small)")
    ap.add_argument("--connect-timeout", type=float, default=30)
    args = ap.parse_args()

    # Never /tmp (RAM-backed): run dir lives under ~/.cache/axiovarn/<id>/ (override: AXV_SCRATCH).
    base = os.environ.get("AXV_SCRATCH") or os.path.expanduser("~/.cache/axiovarn/console-tests")
    os.makedirs(base, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="axv-console-", dir=base)
    keep = False
    sock_path = os.path.join(tmp, "serial.sock")
    tpath = args.transcript or os.path.join(tmp, "transcript.log")
    proc = None
    try:
        cmds = parse_script(open(args.script).read())
        if args.target == "stub":
            cmd = [sys.executable, "-I", os.path.join(HERE, "stub_console.py"), sock_path]
        else:
            if not shutil.which(args.qemu):
                raise Fail(f"{args.qemu} not found", 2)
            cmd = qemu_cmd(args, sock_path, tmp)
            run_guard(args, cmd, tmp)
        proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                                start_new_session=True)
        with open(tpath, "wb") as log:
            sock = connect(sock_path, time.monotonic() + args.connect_timeout, proc)
            mon = Monitor(os.path.join(tmp, "mon.sock"), time.monotonic() + args.connect_timeout, proc) if args.monitor else None
            results = run_script(Session(sock, log, mon, args.evidence_dir, tmp), cmds)
        label = "HOST TESTED ONLY (stub, no kernel booted)" if args.target == "stub" else "booted-kernel run"
        failed = [r for r in results if not r[1]]
        for name, ok, why in results:
            print(f"AXV-CONSOLE CASE {'PASS' if ok else 'FAIL'} {name} {why}".rstrip())
        if failed:
            raise Fail(f"{len(failed)} of {len(results)} cases failed", 1)
        print(f"AXV-CONSOLE PASS {os.path.basename(args.script)} [{label}]" + (f" transcript={tpath}" if args.transcript else ""))
        return 0
    except Fail as e:
        keep = not args.transcript
        label = "stub" if args.target == "stub" else "qemu"
        print(f"AXV-CONSOLE FAIL {os.path.basename(args.script)} [{label}] {e}" + (f" transcript={tpath}" if args.transcript else ""))
        return e.code
    finally:
        if proc and proc.poll() is None:
            try:
                os.killpg(proc.pid, 9)
            except ProcessLookupError:
                pass
            proc.wait()
        if keep:
            print(f"(failed run kept in {tmp}; delete it when done)", file=sys.stderr)
        else:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
