#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""serial_feed.py - send input lines to a guest's COM1 through QEMU's private chardev socket.

Started by run.sh (never by hand against a shared socket). It waits for the unix socket, connects
(early: output written before a client connects is dropped on the socket), reads the guest's output
from the socket itself until MARKER appears (ANSI and CR stripped; QEMU's chardev logfile= is buffered
and cannot be tailed), then writes the bytes of INPUT with
a pause between lines. It keeps draining the socket until QEMU closes it, so the guest's output never
blocks on a full socket buffer (the serial log judged later is written by QEMU: chardev logfile=).

Status file (JSON, rewritten atomically): {"state": ..., "sent_lines": N, "detail": "..."}
  waiting_socket | waiting_marker | sending | sent | error
A run that ends while the state is not "sent" means the input was never sent: the judge fails the
case ("input never sent: marker not seen"), it is never a pass or a skip.

usage: serial_feed.py --sock PATH --log PATH --after MARKER --input FILE --status FILE
                      [--delay-ms 200] [--per-key-ms 0] [--connect-timeout 30]
Exit: 0 sent, 3 error (socket never appeared / unreadable input), 143 killed while waiting.
"""
import argparse
import json
import os
import re
import select
import socket
import sys
import time

_ANSI = re.compile(r"\x1b\[[0-?]*[ -/]*[@-~]|\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)|\x1b[@-Z\\-_]")


def clean(b):
    return _ANSI.sub("", b.decode("utf-8", "replace")).replace("\r", "")


def write_status(path, state, sent=0, detail=""):
    tmp = path + ".tmp"
    with open(tmp, "w") as f:
        json.dump({"state": state, "sent_lines": sent, "detail": detail}, f)
    os.replace(tmp, path)


def split_lines(data):
    """Keep each line's own terminator; a final unterminated line gets a newline."""
    lines = data.splitlines(keepends=True)
    return [l if l.endswith((b"\n", b"\r")) else l + b"\n" for l in lines]


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--sock", required=True)
    ap.add_argument("--log", default=None, help="unused (kept for compatibility); the marker is read from the socket")
    ap.add_argument("--after", required=True)
    ap.add_argument("--input", required=True)
    ap.add_argument("--status", required=True)
    ap.add_argument("--delay-ms", type=int, default=200)
    ap.add_argument("--per-key-ms", type=int, default=0, help="0 (default): a line is one write; N>0: one byte per write, N ms apart")
    ap.add_argument("--connect-timeout", type=float, default=30.0)
    a = ap.parse_args(argv)
    if not a.after:
        write_status(a.status, "error", 0, "empty --after marker")
        return 3
    try:
        with open(a.input, "rb") as f:
            lines = split_lines(f.read())
    except OSError as e:
        write_status(a.status, "error", 0, "cannot read input: %s" % e)
        return 3
    write_status(a.status, "waiting_socket")
    deadline = time.monotonic() + a.connect_timeout
    s = None
    while time.monotonic() < deadline:
        try:
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.connect(a.sock)
            break
        except OSError:
            s.close()
            s = None
            time.sleep(0.05)
    if s is None:
        write_status(a.status, "error", 0, "serial socket never appeared: %s" % a.sock)
        return 3
    write_status(a.status, "waiting_marker")
    sent = 0
    seen = False
    buf = b""
    try:
        while True:
            r, _, _ = select.select([s], [], [], 0.05)
            if not r:
                continue
            chunk = s.recv(65536)
            if not chunk:
                break              # QEMU exited
            if seen:
                continue           # drain only
            buf += chunk
            if a.after in clean(buf):
                seen = True
                write_status(a.status, "sending")
                for i, l in enumerate(lines):
                    if a.per_key_ms > 0:
                        for b in range(len(l)):
                            s.sendall(l[b:b + 1])
                            time.sleep(a.per_key_ms / 1000.0)
                    else:
                        s.sendall(l)
                    sent = i + 1
                    write_status(a.status, "sending", sent)
                    end = time.monotonic() + a.delay_ms / 1000.0
                    while time.monotonic() < end:
                        rr, _, _ = select.select([s], [], [], 0.02)
                        if rr and not s.recv(65536):
                            raise BrokenPipeError("qemu closed the socket")
                write_status(a.status, "sent", sent)
    except (BrokenPipeError, ConnectionError, OSError) as e:
        if not seen or sent < len(lines):
            write_status(a.status, "error", sent, "socket closed before input was fully sent: %s" % e)
            return 3
    if seen and sent == len(lines):
        write_status(a.status, "sent", sent)
        return 0
    return 143 if not seen else 3


if __name__ == "__main__":
    sys.exit(main())
